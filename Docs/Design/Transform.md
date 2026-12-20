# Transform
---
EntityのLocal TRS、計算済みWorld行列、親子関係を分けて保持する設計を定義する。
Engine内部の更新は `TransformProcess`、Game向け操作は `HestiaGame::Transform` が担う。以下の宣言は設計の骨格を示す。

[現行の実装仕様](../Implementation/ECSProcess/Transform.md)

UI 導入時に共用する親子リンクと 3D／UI の座標更新の分担は [UI システム](UI/README.md#階層と更新) に定める。

## TransformProcess
---
**役割**

Local TRSと親のWorld行列からWorld行列を計算し、更新が必要なEntityのCacheと`TransformVersion`を確定する（`cache.worldMatrix`更新直後に`++version.value;`し、後続キャッシュ側へ逆依存しない）。
Engine内のProcessとGame向けFacadeで、座標変換・dirty伝播・Cache更新の処理を共有する。

```cpp
namespace Hestia
{
    class TransformProcess
    {
    public:
        static void Run(size_t count, const Entity* entities, Write<Transform> transforms,
            Write<TransformCache> caches, Write<TransformVersion> versions,
            Read<TransformHierarchy> hierarchies);

        static bool SetLocalTRS(Transform& transform, const TransformHierarchy& hierarchy,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);

        // Handle指定の操作。TransformAPI・SERIALIZE_FIELDS・Editorが同じ関数を使う
        static Vector3 GetLocalPosition(EntityHandle entity);
        static bool SetLocalPosition(EntityHandle entity, const Vector3& position);
        // ……ほかのLocal・World・差分操作も同じ形で並ぶ

        // 3D空間の親子とStaticの変更
        static bool SetParent(EntityHandle entity, EntityHandle parent, ParentMode mode);
        // 変更したEntityの一覧を返す。構造変更中や無効なEntityでは拒否して空
        static std::optional<std::vector<EntityHandle>> SetStatic(EntityHandle entity, bool isStatic);
    };
}
```

[Transform](#transform) ・ [TransformCache](#transformcache) ・ [TransformHierarchy](#transformhierarchy)
[ECS の Process 実行](../Implementation/ECS/Process.md) ・ [Entity の受け渡し](GameRuntime/World.md#entity-の受け渡し)

**所有・参照**

Engine が所有する `ECSSystem` の単一 World で実行し、Chunk 内の Component 列をその実行中だけ借用する。 [ECS の所有と初期化](../Implementation/ECS/README.md#所有と初期化)

`TransformProcess`はECSの公開操作だけを使い、`ECSSystem`・`ECSWorld`への`friend`を持たない。 [ECSの公開操作](ECS.md#公開操作)

**更新順**

Local変更時に自身のLocal行列と、自身・子孫のWorld行列を無効化する。親だけを変えた場合、Local TRSが同じならLocal行列を再利用する。World取得と `PreRender` は共通の更新経路を使い、親のWorldを確定してから子を計算する。Entityのactiveは行列の有効性に影響させず、破棄予約済みのEntityは更新対象から外す。

**更新の入口**

Game側はFacadeを経由し、Engine内で列を借用しているProcessは `SetLocalTRS` を使う。Local TRSの変更と子孫へのdirty通知を一つの操作にして、Cacheの更新漏れを防ぐ。

Handle指定の操作の本体は、呼び出し元にかかわらず常に`TransformProcess`の公開static関数に置く。`TransformAPI`の実装（`TransformAPI.cpp`）は関数ポインタをこれらの関数へ対応付けるだけで、別の実装クラスや`friend`は持たない。`Transform`の`SERIALIZE_FIELDS`とEditorのInspector・コマンドも同じ関数を使う。 [公開 Process の設計](GameRuntime/APIArchitecture.md)

### Transform
---
**役割**

親に対する位置・回転・拡縮の正本と、Local行列および再計算の状態を保持する。

```cpp
namespace Hestia
{
    struct Transform
    {
        Vector3 localPosition = Vector3::Zero();
        Quaternion localRotation = Quaternion::Identity();
        Vector3 localScale = Vector3::One();
        Matrix4x4_SIMD localMatrix = Matrix4x4_SIMD::Identity();
        bool localDirty = false;
        bool worldDirty = false;
    };
}
```

[TransformProcess](#transformprocess) ・ [数学型の演算規約](../Implementation/Utility/README.md)

**座標系**

行ベクトルを使い、Local行列を `S × R × T`、World行列を `Local × ParentWorld` とする。親なしの場合はLocalがWorldになる。行列は公開APIを含めて `Matrix4x4_SIMD` を使う。World操作も最終的にLocal TRSを更新する。

**保存フィールドと置き場所**

`Transform`のデータと`SERIALIZE_FIELDS`は`ECSComponents/Transform/`、`TransformProcess`と`EntityHierarchy`は`ECSProcess/Transform/`に置く。Componentのデータは原則としてProcessを参照しないが、`Transform`は例外として、`SERIALIZE_FIELDS`のアクセサーに`TransformProcess`の関数（`GetLocalPosition`／`SetLocalPosition`など）を指定してよい。Local TRSの設定には子孫のWorld行列の無効化が必要で、値の設定に他のEntityとの関係が欠かせないためである。 [保存フィールドの宣言](Serialize/ComponentSerialization.md#保存フィールドの宣言)

### Inspector の編集

標準の Transform Inspector は親基準の Local TRS を表示・編集する。編集と Undo／Redo は同じ Local Setter を使い、子孫を含む行列の無効化を通常の更新経路に任せる。Scale の XYZ 連動は Inspector の Custom 描画が自身のコンテキストに保持する。 [Transform の Inspector 定義](Editor/Inspector.md#transform-の-local-trs-と-scale-link)

### TransformCache
---
**役割**

計算済みWorld行列を、描画収集側がChunk内で連続して読める独立した列にする。

```cpp
namespace Hestia
{
    struct TransformCache
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
    };
}
```

[Transform](#transform) ・ [TransformProcess](#transformprocess)

World 行列だけを格納する。`PreRender` は Transform を先に実行し、MeshRenderer は描画提出にこの列を読む。 [RenderPass の設計](RenderPass.md)

### TransformVersion
---
**役割**

`TransformCache`の更新世代を4バイト連続列として保持し、`TransformCache`（64バイト固定）のサイズ・レイアウトを変えずに後続キャッシュ（`WorldBounds`等）へ変更を伝える。

```cpp
namespace Hestia
{
    struct TransformVersion
    {
        uint32_t value = 1; // WorldBounds初期値0と必ず不一致になり初回計算される
    };
}
```

`TransformProcess`は`cache.worldMatrix`を書き換えた直後に`++version.value;`のみを行い、後続キャッシュ側の型やComponentを参照しない。非更新フレームでは後続の`WorldBoundsProcess`がこの4バイト配列を走査してスキップ判定を行う。 [RenderWorldとカリングの設計](Graphics/RenderWorld.md)

### TransformHierarchy
---
**役割**

親への参照と直下の子一覧を保持し、親から子へのdirty伝播と破棄予約に使う。

```cpp
namespace Hestia
{
    struct TransformHierarchy
    {
        EntityHandle parent;
        std::vector<EntityHandle> children;
    };
}
```

[Entity の受け渡し](GameRuntime/World.md#entity-の受け渡し) ・ [HestiaGame::Transform](#hestiagametransform)

**所有・参照**

ChunkはComponentを所有し、親子は互いのEntityをHandleで非所有参照する。親と子の関係は `SetParent` で一緒に更新する。空の親はrootを表し、自身や子孫を親にする指定は拒否する。

`Transform::GetChildren()` は、生存中の直属の子を階層順に Handle の配列で返す。破棄予約済みの子は除外する。親が無効、未接続、または子がない場合は空の配列を返す。Prefab の展開後は、この操作で子の MeshRenderer などを取得できる。

**親子関係の入口**

親子の構造は3DとUIの共通の土台で、付け替え時の座標の保ち方（3Dの`KeepWorld`、UIの矩形）とStaticの不変条件は空間ごとに違う。そのため入口を次のように分ける。

| 操作 | 入口 |
| --- | --- |
| 読み取り | `EntityHierarchy`だけを使う（`GetParent`・`GetChildren`・`GetAllHierarchy`・`CollectRoots`）。`TransformProcess`は読み取りの転送を持たない |
| 3Dの変更 | `TransformProcess::SetParent`／`SetStatic` |
| UIの変更 | `UITransformProcess::SetParent` [UIの階層と更新](UI/README.md#階層と更新) |

`EntityHierarchy`の構造だけの付け替えは、座標の保持とStaticの不変条件を飛ばすため、上の2つのProcessからだけ使い、外から直接呼ばない。`EntityHierarchy`はECSの公開操作だけで書き、`ECSWorld`を受け取らない。モード付きの`SetParent`や`SetStatic`を`EntityHierarchy`に持たせる形は、共通の土台が3DとUIの両方に依存する逆向きの依存になるため採らない。

`EntityHierarchy::GetParent` は直属の親を返す。`GetChildren` は直下の子リンクを借用する。借用は親子関係や ECS の構造が変わるまで有効で、破棄予約からリンク解除までは予約済みの子も列に残る。`CollectRoots` は Chunk を走査して生存中のルートを集める。

`GetAllHierarchy(root)` は、有効なルート自身と生存中の子孫の Handle を子の登録順で幅優先に返す。非 Active の Entity も含め、生成待ちと破棄予約済みの Entity は除外する。無効なルートでは空になる。Prefab の Redo はこの順で対応する旧 Handle と新 Handle を結び付ける。

**寿命**

Entity には `Transform`、`TransformCache`、`TransformHierarchy`、`TransformVersion` を必須として付与する（3D Entityの必須構成）。親の破棄要求では `EntityHierarchy::GetAllHierarchy` で得た対象を `ECSWorld` に渡す。EndFrame では行を解放する前に `EntityHierarchy` が親の子一覧から参照を外す。 [ECS の破棄順序](ECS.md#破棄と-game-との受け渡し)

### Staticの親子不変条件
---
Staticは「ワールド変換が変わらない」というTransformの性質で、親のワールド行列が子へ伝わるため、**Staticな親の下にだけStaticな子を置ける**（Dynamicな親の下にStaticな子を置かない）。この不変条件を守る`SetStatic`と`SetParent`を、同じ`TransformProcess`にまとめる。ECSが持つのは`StaticTag`の型と付け外しの通知だけである。 [ECSのStaticTag](ECS.md#entity-と配置)

- `TransformProcess::SetStatic(entity, true)`は対象・ルートまでの全祖先・対象の全子孫へ`StaticTag`を付与する。
- `TransformProcess::SetStatic(entity, false)`は対象とその全子孫から`StaticTag`を剥奪する。Staticな親は維持するため、Staticな親の下にDynamicな子を置ける。
- どちらも実際に変更したEntityの一覧を返す。Editorの一括Undo / Redoはこの一覧を使う。
- `TransformProcess::SetParent`でDynamicな親の下へ移す場合は、移す部分木から`StaticTag`を剥奪して不変条件を保つ。

`AddComponent<StaticTag>`を直接使ってよいのは、不変条件を満たすと保証できる経路（保存データの展開とUndoの復元）だけとする。ECSの`AddComponent`に波及を挟む形は、ECSが親子関係に依存すること、型ID経由の経路が漏れること、展開中は親子が未接続であることから採らない。

### HestiaGame::Transform
---
**役割**

GameからEntityのLocal・Worldの位置、回転、拡縮とWorld行列、親を操作する非所有Facade。
Game は `World::GetProcess<HestiaGame::Transform>(entity)` で値を取得する。Facade は EntityHandle と Engine が所有する `TransformAPI` への非所有ポインタを保持し、操作時に対象 Entity を解決する。

```cpp
namespace Hestia
{
    enum class ParentMode { KeepWorld, KeepLocal };
    enum class Space { World, Self };
}

namespace HestiaGame
{
    class Transform
    {
    public:
        Transform() = default;
        using API = Hestia::TransformAPI;
        bool IsValid() const noexcept;

        Vector3 GetLocalPosition() const;
        Quaternion GetLocalRotation() const;
        Vector3 GetLocalScale() const;
        bool SetLocalPosition(const Vector3& position);
        bool SetLocalRotation(const Quaternion& rotation);
        bool SetLocalScale(const Vector3& scale);

        Vector3 GetWorldPosition() const;
        Quaternion GetWorldRotation() const;
        Vector3 Forward() const;
        Vector3 Up() const;
        Vector3 Right() const;
        Vector3 GetWorldScale() const;
        Matrix4x4 GetWorldMatrix() const;
        bool SetWorldPosition(const Vector3& position);
        bool SetWorldRotation(const Quaternion& rotation);
        bool SetWorldScale(const Vector3& scale);
        bool SetWorldMatrix(const Matrix4x4& matrix);

        bool Translate(const Vector3& delta, Hestia::Space space = Hestia::Space::World);
        bool Rotate(const Quaternion& delta, Hestia::Space space = Hestia::Space::World);
        bool Scale(const Vector3& factor);

        Transform GetParent() const;
        std::vector<Hestia::EntityHandle> GetChildren() const;
        bool SetParent(const Transform& parent,
            Hestia::ParentMode mode = Hestia::ParentMode::KeepWorld);

    private:
        Hestia::EntityHandle m_entity;
        const API* m_api = nullptr;
    };
}
```

[TransformProcess](#transformprocess) ・ [TransformHierarchy](#transformhierarchy) ・ [公開 Process の設計](GameRuntime/APIArchitecture.md#processapifacade-の登録)

**DLL境界**

Facade の inline 操作は `TransformAPI` の関数ポインタを呼ぶ。テーブルの各関数は`TransformProcess`の公開関数へ対応付け、`GetParent`／`GetChildren`だけは`EntityHierarchy`の読み取りへ対応付ける。Getter は値を返し、親 Facade にも同じテーブルを渡す。Archetype 移行後も同じ Handle を解決し、破棄予約後の操作は無効になる。 [Engine と Game の API 構成](GameRuntime/APIArchitecture.md)

**World の方向**

`Forward()`、`Up()`、`Right()` は World 空間の単位ベクトルを返す。Engine の `GetWorldForward`、`GetWorldUp`、`GetWorldRight` が親子の合成回転を取得し、Quaternion でそれぞれ +Z、+Y、+X を回す。拡縮やせん断は方向に反映しない。assert 無効時の無効な Getter は対応する既定の軸を返す。

**差分操作**

- `Translate(delta, space)` は現在の World 位置に移動量を加え、移動先を `SetWorldPosition` に渡す。既定の `World` ではワールド軸、`Self` では自身の World 回転で向けた軸に沿ってワールド単位で移動する。
- `Rotate(delta, space)` は Quaternion の差分を合成する。既定の `World` はワールド軸、`Self` は自身の軸を基準とする。ゼロ Quaternion は単位回転として扱う。
- `Scale(factor)` は現在の Local 拡縮に倍率を成分ごとに掛ける。倍率 1 は変化なし、0 はその軸を潰し、負値は軸を反転する。

各操作は Engine API を一度呼び、更新した Local TRS から子孫までの World Cache を無効にする。無効な対象や非有限の入力・結果、未知の `Space` では `false` を返す。

**親の変更**

`KeepLocal` は Local TRS を維持する。既定の `KeepWorld` は付け替え前の World 位置、親子 Quaternion の合成回転、基底長による近似拡縮を、新しい親の下で Local TRS に変換して維持する。ゼロ拡縮などで必要な値を逆算できない場合は Warning と `false` で通知し、元の親と Local TRS を維持する。せん断を含む World 行列全体の一致は保証しない。

**失敗時の契約**

`IsValid()` で操作対象の生存状態を確認できる。Setterは対象や入力が無効ならログと `false` を返す。無効なGetterはログを出し、assert有効時は契約違反として停止する。assert無効時はIdentity相当の値または空の親を返す。

`SetWorldPosition` と `Translate` は Local 位置を全成分まとめて確定する。`SetWorldMatrix` は入力の World 行列を TRS に近似し、Local TRS をまとめて確定する。いずれも親がなければ World の値を直接使い、親があれば親の World 変換を逆算する。ゼロ拡縮などで逆算できない場合は Warning と `false` で通知し、元の Local TRS を保持する。
