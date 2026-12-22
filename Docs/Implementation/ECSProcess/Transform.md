# Transformの実装仕様
---
現行コードから確認した、必須Componentの初期値と寿命、World行列の更新順、DLL公開Facadeの動作を示す。
宣言は説明に必要な部分を抜粋し、各型のリンク先を実装の確認元とする。

[Transformの設計](../../Design/Transform.md) ・ [実装仕様書の索引](../README.md)

## TransformProcess
---
**役割**

ECSSystemの単一Worldで、借用したComponent列またはHandleから解決したComponentを使い、dirty伝播とWorld行列の計算を行う。

```cpp
namespace Hestia
{
    class TransformProcess
    {
    public:
        static void Run(size_t count, const Entity* entities, Transform* transforms,
            TransformCache* caches, const TransformHierarchy* hierarchies);

        static bool SetLocalTRS(Transform& transform, const TransformHierarchy& hierarchy,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);
    };
}
```

[宣言](../../../Engine/Include/ECSProcess/Transform/TransformProcess.h) ・ [実装](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [Transform](#transform) ・ [TransformCache](#transformcache) ・ [TransformHierarchy](#transformhierarchy)

`ECSSystem::RegisterECS` はName／Tag／LayerとTransform系3型を登録し、`TransformProcess::Run` を `PreRender` に登録する。通常フレームの実行条件を満たす場合、`Engine::FrameExecute` は `LateUpdate` の後、既存の描画提出より前にこのphaseを呼ぶ。 [ECSSystem.cpp](../../../Engine/Source/ECS/ECSSystem.cpp) ・ [Engine.cpp](../../../Engine/Source/Engine.cpp)

### dirtyの伝播と確定
---

1. Local Setterと内部の `SetLocalTRS` は、TRS一式の有限性を確認し、Quaternionを正規化してからLocal値を保存する。ゼロQuaternionはIdentityになる。自身の `localDirty` を立て、`MarkWorldDirty` で自身と子孫を無効化する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [Quaternion.h](../../../Utility/Include/Math/Quaternion.h)
2. `MarkWorldDirty` は既にWorld dirtyの枝で再帰を打ち切る。新たにdirtyにした場合は子Handleを解決し、取得できない子や破棄予約済みの子を除いて伝播する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp)
3. `Run` は`Without<StaticTag>`でDynamicの行だけを、Chunk単位で並列に走査する（`REGISTER_PARALLEL_GAME_PROCESS`、`PARALLEL_GRAIN`）。Entityのactiveは判定に使わず、`IsDestroy()` がtrueの行だけを除外する。親がCleanで自分がDirtyな行を起点に、`UpdateSubtree`で子孫まで下って更新し、子→親の順にCleanにする。手順とメモリオーダーは[Transformの並列更新](../../Design/Transform.md#並列更新)に従う。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp)
4. Staticの行は、Local TRSや親を変えた操作、`ApplyStaticChanges`でStaticにした直後、保存データの展開の後に`SettleStatic`で確定し、Staticの子孫まで下って通知する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [EntitySnapshot.cpp](../../../Engine/Source/Serialize/EntitySnapshot.cpp)
5. World Getterは `EnsureWorld` を経由し、直列の `UpdateWorld` を使う。WorldがCleanなら親を辿らずに戻る。Dirtyなら親を先に確定し、自身のLocalがdirtyの場合だけLocal行列を作り直す。Worldを書き込んでから `state` を `Clean` にし、Staticなら通知する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [TransformFacade.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp)

### Transform
---
**役割**

Local TRSの正本とLocal行列を格納し、LocalとWorldの更新要否を別々に記録する。

```cpp
struct Transform
{
    Vector3 localPosition = Vector3::Zero();
    Quaternion localRotation = Quaternion::Identity();
    Vector3 localScale = Vector3::One();
    Matrix4x4_SIMD localMatrix = Matrix4x4_SIMD::Identity();
    bool localDirty = false;
    TransformState state = TransformState::Clean;   // Clean・Dirty・Updating
};
```

[TransformData.h](../../../Engine/Include/ECSComponents/Transform/TransformData.h) ・ [TransformProcess](#transformprocess)

**合成順**

行ベクトル規約で `Local = S × R × T`、`World = Local × ParentWorld` とする。親なしのWorldはLocalと同じ。World位置はWorld行列の第4行の先頭3成分から取得する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [TransformFacade.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp)

**構造変更**

生成時に必須ID一覧から3型を既定構築する。同じ一覧が `RemoveProcess` の保護にも使われる。Archetype移行では共通列としてMoveされるため、保持したFacadeはHandleから移行後の行を解決する。Engine内で `SetLocalTRS` に渡す参照は同一Entityの列を借用し、構造変更をまたいで保持しない。 [ECSWorld.cpp](../../../Engine/Source/ECS/ECSWorld.cpp) ・ [TransformProcess.h](../../../Engine/Include/ECSProcess/Transform/TransformProcess.h)

### TransformCache
---
**役割**

計算済みWorld行列を独立したSoA列に格納する。

```cpp
struct TransformCache
{
    Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
};
```

[TransformData.h](../../../Engine/Include/ECSComponents/Transform/TransformData.h) ・ [Transform](#transform)

生成時はIdentityで、LocalとWorldのdirtyはどちらもfalse。生の列を読むだけでは遅延更新を行わないため、後続Processが最新値を必要とするときは、Transformの `PreRender` 更新が終わった後に読む。現行の描画提出は `Engine::FrameExecute` 内で作ったデバッグ用のWorld行列を使う。Cache列を要求するProcessの読み取りはテストに実例がある。 [Engine.cpp](../../../Engine/Source/Engine.cpp) ・ [TransformTests.cpp](../../../Test/Hestia_Tests/Source/TransformTests.cpp)

### TransformHierarchy
---
**役割**

親Handleと直下の子Handleを保持し、World更新時の親参照と子孫への通知・破棄予約に使う。

```cpp
struct TransformHierarchy
{
    EntityHandle parent;
    std::vector<EntityHandle> children;
};
```

[TransformData.h](../../../Engine/Include/ECSComponents/Transform/TransformData.h) ・ [EntityHandle](../../../Engine/Include/ECS/Entity.h) ・ [HestiaGame::Transform](#hestiagametransform)

**破棄予約**

`DestroyEntity` は生存中の対象から未予約の子孫を集め、破棄キューの容量を確保してから全件に予約bitを立てる。予約直後から対象と子孫はFacadeの操作対象外になり、`Entity::IsActive()` はfalseを返す。内部ECSの `GetEntity` と `GetComponent` は、構造変更の適用中を除き、予約済みでも実体の解放までは取得できる。生成待ちのHandleに対する破棄は生成取消として扱う。 [ECSWorld.cpp](../../../Engine/Source/ECS/ECSWorld.cpp) ・ [ECSWorld.h](../../../Engine/Include/ECS/ECSWorld.h) ・ [Entity.h](../../../Engine/Include/ECS/Entity.h) ・ [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp)

**破棄の確定**

`EndFrame` の `FlushDestroy` は、破棄予定の行を解放する前に親の子一覧からHandleを外す。その後にComponentとEntityを破棄し、Swap RemoveとSlot返却を行う。先に参照を外すことで、破棄順や行移動に左右されない。 [ECSWorld.cpp](../../../Engine/Source/ECS/ECSWorld.cpp)

### HestiaGame::Transform
---
**役割**

EntityHandleを値で保持し、呼び出しのたびに操作対象を解決する。取得結果は値として返す。

```cpp
namespace HestiaGame
{
    class Transform
    {
    public:
        Transform() = default;
        explicit Transform(Hestia::EntityHandle entity) noexcept;
        HESTIA_ENGINE_API bool IsValid() const noexcept;
        HESTIA_ENGINE_API Matrix4x4 GetWorldMatrix() const;
        HESTIA_ENGINE_API bool SetWorldMatrix(const Matrix4x4& matrix);
        HESTIA_ENGINE_API Transform GetParent() const;
        HESTIA_ENGINE_API bool SetParent(const Transform& parent,
            Hestia::ParentMode mode = Hestia::ParentMode::KeepWorld);

    private:
        Hestia::EntityHandle m_entity;
    };
}
```

[公開ヘッダー](../../../GameCore/Include/ECSFacade/Transform.h) ・ [Facadeの実装](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp) ・ [TransformHierarchy](#transformhierarchy) ・ [ParentMode](#parentmode)

Game.dll は `World::GetProcess<Transform>(entity)` で、Engine の操作テーブルを借用する Facade を取得する。Handle からの直接構築は Engine 内と静的リンクのテストで使う。Facade の取得時は Entity の生存を検査せず、操作時に Handle を解決する。Facade は生成元 ECS の寿命内で使う。 [Transform.h](../../../GameCore/Include/ECSFacade/Transform.h) ・ [World.h](../../../GameCore/Include/Runtime/World.h)

| 操作 | 読み書きする値と挙動 |
| --- | --- |
| `GetLocalPosition`／`SetLocalPosition` | `Vector3`。Local位置を読み書きし、回転と拡縮は保持する |
| `GetLocalRotation`／`SetLocalRotation` | `Quaternion`。Setterは正規化してから保存する |
| `GetLocalScale`／`SetLocalScale` | `Vector3`。有限な負値と0も受け付ける |
| `GetWorldPosition`／`SetWorldPosition` | `Vector3`。Getter は最新の World 行列から読み、Setter は Local 位置を全成分まとめて確定する。親の変換を逆算できない場合は Warning と `false` を返し、元の Local 位置を保持する |
| `GetWorldRotation`／`SetWorldRotation` | `Quaternion`。子から親の順にLocal回転を合成し、Setterでは親の合成回転の逆を適用してLocal回転を求める |
| `GetWorldScale`／`SetWorldScale` | `Vector3`。基底長に基づく符号付き近似。Setterは同じ倍率で逆算する |
| `GetWorldMatrix`／`SetWorldMatrix` | Scriptの面は`Matrix4x4`、DLLのテーブルの中は`Matrix4x4_SIMD`（Facadeで`Load`／`Store`する）。Getter は更新済みの World を返し、Setter は入力行列を World TRS に近似して Local TRS を全成分まとめて設定する。逆算できない場合は Warning と `false` を返す |
| `GetParent`／`SetParent` | `Transform`。親なしは空のFacade。Setterは親変更時に保持する座標系を指定できる |

**対象の有効性と失敗時**

`IsValid()` は、ECSが初期化済みで、Handleが生成済みのEntityへ解決でき、破棄予約されていない場合だけtrueを返す。activeは条件に含めず、ログやassertも行わない。無効なGetterはログを記録してassertし、assert無効時には位置0、回転Identity、拡縮1、行列Identityまたは空の親を返す。Setterの検証失敗はログとfalseで通知する。`SetParent` の子一覧の確保例外は呼び出し側へ伝播し得る。 [TransformFacade.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp) ・ [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp)

#### WorldからLocalへの変換
---

- World 位置は親なしなら直接使い、親ありなら親の World 行列の線形部を逆算する。`SetWorldPosition`、`Translate`、`SetWorldMatrix`、`SetParent(KeepWorld)` はこの変換を使い、必要な値を逆算できた場合にだけ Local TRS を確定する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp)
- World回転は行列の分解値とは独立したQuaternion合成値。World回転のSetterは `要求World回転 × 親World回転の逆` を求め、Localに正規化して保存する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [TransformFacade.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp) ・ [Quaternionの積](../../../Utility/Include/Math/Quaternion.h)
- World拡縮は、Local回転の各基底に親Worldの線形部を適用した基底長から求める。対応するWorld回転の基底との内積が負なら倍率も負にする。Getterはこの倍率にLocal拡縮を掛け、Setterは要求値を倍率で割る。倍率がちょうど0の軸はLocal拡縮を維持する。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [TransformFacade.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp)
- World 行列の Setter は、全16要素が有限で、最終列が `(0, 0, 0, 1)` から各成分 `1e-6` 以内の入力を扱う。基底を直交化して回転を求め、入力の潰れた基底は現在の World 回転などから補う。符号付き基底長と平行移動を合わせて World TRS に近似し、親に対する Local TRS に変換する。親を逆算できない場合は Warning と `false` を返し、Local TRS を保持する。Cache は確定した Local TRS から作るため、せん断を含む入力行列と取得行列は一致しないことがある。 [TransformProcess.cpp](../../../Engine/Source/ECSProcess/Transform/TransformProcess.cpp) ・ [TransformAPI.cpp](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp)

#### ParentMode
---
**役割**

親変更時に保持する座標系を指定する。

```cpp
namespace Hestia
{
    enum class ParentMode { KeepWorld, KeepLocal };
}
```

[ParentModeの宣言](../../../GameCore/Include/ECSFacade/Transform.h) ・ [SetParentの実装](../../../Engine/Source/API/ECSProcess/TransformAPI.cpp)

1. 対象と新しい親の生存状態、modeを確認する。空のFacadeは親解除として受理する。新しい親から祖先を辿って自身が現れる場合は循環として拒否する。同じ親への有効な指定はtrueを返して終了する。
2. `KeepWorld` の場合は旧階層で World 位置、合成 Quaternion、近似拡縮を取得する。新しい親の子一覧の容量を先に確保し、新しい親を基準に全成分を逆算して Local TRS を書き込んでから親子リンクを更新する。ゼロ拡縮などで逆算できない場合は Warning と `false` で通知し、元の親と Local TRS を維持する。
3. `KeepLocal` はLocal TRSを維持する。どちらのmodeでも旧親の子一覧から自身を外し、新親の子一覧と自身の親Handleを更新して配下のWorldを無効化する。 `KeepWorld` が保持するのは上記のWorld TRSで、せん断を含むWorld行列全体の一致は保証しない。

### 検証記録
---

2026-11-05の導入時は、Transform関連の追加23件が成功した。全体は103件中98件成功で、既存のEngine初期化経路4件とLogの行数期待値1件が失敗した。Debug_Editor／Release_EditorのEngineビルドと外部consumerのDLLリンク・実行は成功し、Debugの無効GetによるassertとReleaseの既定値復帰を確認した。この記録は導入時のもので、本資料の追記時点の実機描画、GPU、Game.dllからの有効Entity操作の確認は含まない。 [Transformテスト](../../../Test/Hestia_Tests/Source/TransformTests.cpp) ・ [DLL consumer](../../../Test/Smoke/TransformFacadeConsumer.cpp)
