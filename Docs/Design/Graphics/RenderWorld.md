# `RenderWorld`とカリングの設計（Phase 3）

## 目的とスコープ

Phase 1（[レンダースレッド分離](RenderThread.md)）・Phase 2（[Bindless移行](Bindless.md)）および完了済みの[ECSクエリ改修・`StaticTag`](../ECS.md)を前提とする**Phase 3**の契約を定める。UI提出経路を3D描画から分離したうえで、レンダースレッド専有の`RenderWorld`（Hot / Cold分離、StaticはSparseSetで永続管理、Dynamicは受け渡し枠の配列をそのまま読む）とSSE4.2による6平面フラスタムカリング、およびStaticエンティティのDirty差分同期を導入する。

### 後続フェーズへの引き継ぎ（Phase 3スコープ外）

- **自由定義`[InstancedStruct]`と通常描画の統合**：シェーダーごとの任意インスタンス構造体（`worldMatrix`先頭自動挿入・`FETCH_INSTANCE_DATA`・`InstancePropertyBlock`）および通常描画（`PerObjectBuffer`）との統合整理は[自由定義InstancedStructと自動インスタンシングの設計](InstancedStruct.md)で定める。`RenderWorld`には将来カスタムバイト列を保持できる拡張余地を残す。
- **Static側Material配列のコンパクション化**：Phase 3では`std::vector<std::vector<const DXMaterial*>>`で実装し、将来メモリ効率や断片化を詰める段階になったら`RenderWorld`内部を共有フラット配列＋コンパクションへ差し替える（公開契約は変更不要）。
- **Copy Queue導入**：Phase 4として`DX12Resources`内部で完結させる形で検討する。

## UI提出経路の分離と3パスの具象保持

2D矩形UIを3D描画パイプラインから切り離し、`RenderData`・`RendererKind`・型消去`void* context`・`UIRenderContext`・`RenderObjectData`を撤去する。3Dのオブジェクト定数は既存の`InstanceConstants`（80バイト：`worldMatrix`＋`color`）へ統一する。

- **UI専用提出経路**：`RenderFramePacket::uiItems`（`std::vector<UIDrawItem>`）と`GraphicsSystem::SubmitUI`を設け、`UIImageProcess`は3D経由せず`UIDrawItem`を直接提出する。
- **3パスの具象保持**：UI分離とShadowのカスケード別カリングにより3パスの段階が異なるため、仮想配列`IRenderPass`（`m_passes`・`PassIndex`）を廃止し、`DX12Backend`が`ShadowPass`・`ForwardRenderPass`・`UIRenderPass`を具象メンバとして直接保持する。
- **`UIRenderPass`**：`Prepare(std::span<const UIDrawItem>, const DX12Resources&, const Material*)`でフレーム1回だけ`priority`による安定ソートとGPUリソース解決を行い、`renderUI == true`のビューのみ`Record(const RenderPassRecordContext&)`を実行する。
- **`ShadowPass`**：カスケードごとにカリング範囲が異なるため、ビュー共通の遷移・Viewport設定を行う`BeginView` / `EndView`と、カスケード単位の`Sort` / `RecordCascade(std::size_t cascade, ...)`へ分離する。

## コマンド実行前のカテゴリ優先度ソート

Static同期コマンドとResourceアップロード・Material同期コマンドの発行順依存を断つため、`IRenderCommand`に優先度`RenderCommandOrder`を設ける。

| 優先度 | `RenderCommandOrder`値 | 主なコマンド |
| --- | --- | --- |
| `0` | `ResourceUpload` | `UploadMeshCommand`・`UploadTextureCommand` |
| `1` | `MaterialSync` | `SyncMaterialCommand` |
| `2` | `WorldMutation` | `SyncStaticRenderablesCommand` |
| `3` | `Presentation` | `ResizeBackBufferCommand`・`ResizeRenderTargetCommand`・`SetPresentTargetCommand` |

- `GraphicsSystem::RenderThreadMain`はフレーム先頭のコマンド消化前に`std::ranges::stable_sort`を実行し、カテゴリ間を優先度順に並べ替えたうえで同一カテゴリ内の発行順を保持する。
- コマンドは種類ごとのクラスとして保ち、種類と実行順の対応をコードから読めるようにする。コマンドは変化時だけ積まれるため、個別のヒープ確保は問題にしない。

## `RenderWorld`（レンダースレッド専有・Hot / Cold分離）

### Hot / Cold分離とDX12解決済みポインタ保持

カリングで毎フレーム全件走査するAABBと、カリング通過後にのみ参照する描画データを分離する。

- **Hot（SoA）**：`BoundsSoA`は16バイトアライン`float`配列6本（`m_centerX`・`m_centerY`・`m_centerZ`・`m_extentX`・`m_extentY`・`m_extentZ`）を持ち、確保長を4の倍数に切り上げてSSE4.2の4体同時判定を行う。末尾ブロックの端数1〜3体はビットマスク`mask &= (1u << remain) - 1u`で除外し、誤通過を防ぐ。
- **Cold（Static）**：`DXMesh*`は[GPUResourceStorage](../../../Engine/Include/Graphics/GPUResourceStorage.h)、`DXMaterial*`は[DX12Resources](../../../Engine/Include/Graphics/DX12Resources.h)内の`std::unique_ptr`管理により`Finalize()`までアドレスが不変である。Static列は登録・更新時（`UpsertStatic`）に1回だけ`DXMesh*`・`DXMaterial*`へ解決して保持する。
- **Cold（Dynamic）**：配列にはHandleを入れ、カリングを通った行だけ`GPUResourceStorage`を`index`で引いて解決する。見えない行の解決と、描画側へのコピーをなくすため。
- **Pass振り分けの非キャッシュ**：`DXMaterial::shader`はEditor操作で差し替わり得るため、Pass振り分け結果までは永続キャッシュせず、`CullFrustum`時に解決済み`DXMaterial::shader`から振り分ける。
- **D3D12 APIを呼ばない**：`RenderWorld`は`const DXMesh*`・`const DXMaterial*`と、Dynamicの解決に使う`const DX12Resources*`を借用するだけで、D3D12 APIを呼ばない。`BoundsSoA`・`FrustumPlanes`・Static列はGPUデバイスなしで単体テストできる。Dynamicの展開のテストは、WARPのDeviceでMeshを登録して行う。

### Static列（SparseSet・`With<StaticTag>`）

`EntityHandle::index`（下位30ビット）を索引とするSparseSetでStaticオブジェクトを永続管理する。

- `m_staticSparse`（`[entity.index] -> denseIndex`、未登録は`UINT32_MAX`）と`m_staticEntities`（世代照合およびswap-and-pop時の逆引き用）により、検索・更新・削除をすべて$O(1)$配列アクセスで行う。
- 同じ`denseIndex`で`m_staticBounds`（`BoundsSoA`）・`m_staticMeshes`（`const DXMesh*`）・`m_staticMaterials`（`std::vector<std::vector<const DXMaterial*>>`、SubMesh順に解決済み）・`m_staticWorldMatrices`（`Matrix4x4_SIMD`）を並列保持し、削除時はswap-and-popで密配列を維持する。

### Dynamic列（行に残し、変わった分だけ書く）

ECSは描画用の配列へ直接書き、レンダースレッドは同じ配列をそのまま読む。提出用の列への組み立てと、`RenderWorld`への展開は行わない。

- **`RenderObjects`**：添字を`renderId`とする配列の組（ワールドAABB、World行列、MeshのHandle、MaterialのHandleの列、上書き値）。受け渡し枠（`RenderFramePacket`）ごとに1つ持ち、行の値はフレームをまたいで残す。
- **`RenderDirty`**：`MeshRenderer`と一緒に着脱するComponent。行の番号（`renderId`）と、残りの書き込み回数を持つ。
- `MeshRendererProcess`は`Without<StaticTag>`でDynamicの行だけを並列に走査し、変わった物体だけを自分の行へ書く。物体ごとに行が違うので、ジョブどうしの同期も結合も要らない。

**残りの書き込み回数**

受け渡し枠は2つあり、1回の変更は両方の枠へ書く必要がある。変更したときに回数を枠の数（2）へ戻し、書くたびに1減らす。0の物体は、ほかの列を読まずに飛ばす。

| 値 | 対象 | 戻す場所 |
| --- | --- | --- |
| `transformDirty` | AABB、World行列 | `WorldBoundsProcess`が世代かMeshの違いを見つけたとき（`MarkTransform`） |
| `assetDirty` | Mesh、Material、上書き値 | `MeshRenderer`のSetter、表示の切り替え（`MarkAll`。`transformDirty`も戻す） |

EntityのActiveの切り替えと破棄の予約は、`Run`が前に見た値（`wasActive`）との違いで気づく。ECSは描画の都合を知らない。

**行の番号**

- `RenderId`が番号を所有し、破棄で返す。移動で引き継ぎ、コピーは空になる。1つの行を2つの物体が書かないようにし、Editorの退避と復元では新しい番号を取り直させるため。
- 番号は、描ける状態で初めて`Run`に出会ったときに取る。非表示の間は持ち続け、行を空にする。Staticにした物体は`StaticRenderSync`が返す。
- `RenderIdAllocator`は、スレッドごとに64個ずつ取り置いて配る。1個ずつ配ると、隣り合う行を別々のスレッドが書くことになり、その後の書き込みが遅くなるため。返却はMainで、ジョブの外から行う。
- ジョブの中では配列を伸ばせない。`GraphicsSystem::BeginRenderObjects`が、`MeshRenderer`を持つ全員が新しく番号を取っても足りる行数まで先に伸ばす。

**空の行**

- 空の行は、必ずカリングで落ちるAABB（`BoundsSoA::SetEmpty`）だけで表す。ほかの列は前の値のまま残し、読まない。
- 返却された行は、枠ごとに覚えておき、その枠を次に書く`BeginRenderObjects`で空にする。引き渡した枠は描画中のことがあるため、返却の時点では触らない。
- 表示の切り替えと破棄は、変更したフレームから反映される。例外として、Staticに切り替えたフレームだけは、Dynamicの行とStaticの登録が両方描かれる。`StaticRenderSync`が番号を返すのは`MeshRendererProcess`の後で、行が空になるのが次のフレームになるため。同じ位置に同じ物が重なるだけなので許容する。
- モーションベクターを入れるときに、前フレームのWorld行列の配列を`RenderWorld`に足し、返却された番号の再利用を1フレーム遅らせる。配列は、全ビューの記録が終わった後に`RenderWorld`が枠からコピーする。まだ実装していない。 [前フレームのWorld行列](HybridPipeline.md#前フレームのworld行列とモーションベクター)

### 可視分パック展開（案1・`RenderObjectRef`なし）

- `RenderWorld::CullFrustum(view, out)`（`const`）はStatic列・Dynamic列をカリングし、可視かつ対象の`RenderType`のPassを持つオブジェクトのみを、呼び出し側の`VisibleSet`（作業配列`indices`、`items`（`RenderItem`）、不透明と影の`commands`、透明の`transparentCommands`）へ詰める。`CullView`は視錐台、`RenderType`、カメラの奥行きを求める係数を持つ。戻り値は候補と可視の件数（`CullingCounters`）。
- World行列はコピーせず、`RenderItem::world`が受け渡し枠かStatic列の行列を指す。どちらも全ビューの記録が終わるまで変わらない。
- `DrawCommand`の並べ替えのキーも、ここで一緒に作る。 [Sort](ParallelRender.md#sort)
- `CullFrustum`は`RenderWorld`を書き換えず、`out`にだけ書く。別の`VisibleSet`なら複数のパス・ビューから同時に呼べる。`VisibleSet`はパスのビューごとの作業データとして持ち、別の読み取り用の型は作らない。
- 件数が多いときは、登録をSIMDのブロック（4件）単位の範囲（`CullRange`）に分けて範囲ごとに集め、範囲の順に結合する。 [共通ユーティリティ](ParallelRender.md#共通ユーティリティ)
- `RenderWorld`を書き換えるのはFrame Setupだけとする。MaterialのShaderの差し替えを`DX12Backend::SyncMaterial`で検出したフレームだけ、Frame Setupで`RefreshStaticInstances`を呼んでStaticのインスタンスデータを詰め直す。差し替えのないフレームは何もしない。
- Passの`Sort`対象は`DrawCommand`のまま維持し、Pass側へ`RenderObjectRef`を持ち込まない。

## Static Dirty集約と依存方向（コールバック配線）

ECSとGraphicsの相互依存を防ぐため、既存の`m_entityActiveChanged`と同じ汎用コールバック機構で通知を一方向に保つ。

```text
ECSWorld / ECSSystem ──(汎用コールバック通知)──▶ Engineで配線 ──▶ StaticRenderSync
TransformProcess     ──(Staticの確定時)────────┘                        │
MeshRenderer         ──(Setterから直接)─────────────────────────────────┘
                                                                        ▼
                                                          PreRender末尾でECSから読み取り
                                                          SyncStaticRenderablesCommandを1つ投入
```

- **`ECSWorld` / `ECSSystem`**：`MeshRenderer`・`GraphicsSystem`へ依存せず、汎用コールバック`SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle))`を持つ。`SetStatic`・`SetActive`・`DestroyEntity`・Component着脱で対象がStatic（またはStatic解除直後）の時に発火する。
- **`TransformProcess`**：StaticのWorld行列は、変更したその場（`SettleStatic`）か遅延取得（`EnsureWorld`）で確定し、そのときに同コールバックを発火する。PreRenderの`Run`はDynamicの行だけを走査し、通知しない。 [Transformの並列更新](../Transform.md#並列更新)
- **`MeshRenderer`**：`SetMeshReference`・`SetMaterialReferences`・色・Active等の変更入口から`StaticRenderSync::MarkDirty(entity)`を呼ぶ。
- **`Engine`**：初期化時にECSコールバックを`StaticRenderSync::MarkDirty`へ配線し、Scene切替・クリア時に`StaticRenderSync::MarkWorldReset()`を呼ぶ。
- **`StaticRenderSync`**：Dirtyな`EntityHandle`を重複除去して保持し、`PreRender`（`TransformProcess`直後・`GraphicsSystem::Render()`前）に1回だけDirtyな集合をループして`ECSWorld`から最新状態を読み取る。そこで追加・更新（`std::vector<StaticRenderableData>`）、削除（`std::vector<EntityHandle>`）、Clearの有無を集め、`GraphicsSystem`経由で1フレーム1つの`SyncStaticRenderablesCommand`として送る（`GraphicsSystem`もECS非依存）。変化がないフレームはコマンドを積まない。
- **`SyncStaticRenderablesCommand`の適用順**：レンダー側はClearを先に適用し、その後に削除と追加・更新を適用する。Dirtyな集合の中でEntityは重複しないため、削除と追加・更新の順序は結果に影響しない。Scene構築時に数千件の変化があってもコマンドの確保は1回になる。

## ECS側`WorldBounds`と`WorldBoundsProcess`

ワールドAABBの算出責務はメインスレッド側（ECS）へ置き、`RenderWorld`は計算済みのワールドAABBを受け取ってSoA格納とSSE4.2カリングに専念する。

- **ファイル配置とデータ構造**：Componentは`Engine/Include/ECSComponents/Rendering/WorldBounds.h`、Processは`Engine/Include/ECSProcess/Rendering/WorldBoundsProcess.h` / `Engine/Source/ECSProcess/Rendering/WorldBoundsProcess.cpp`に置く。
  ```cpp
  struct WorldBounds
  {
      Vector3 center{};
      Vector3 extents{};
      uint32_t transformVersion = 0;      // TransformVersion::valueの初期値1と必ず不一致になり初回計算される
      const Mesh* sourceMesh = nullptr;
  };
  ```
- **自動着脱**：`MeshRendererProcess`の所属構成を`using Components = ComponentList<MeshRenderer, WorldBounds, RenderDirty>;`とし、`AddProcess` / `RemoveProcess`で自動着脱する。
- **`WorldBoundsProcess`（`PreRender`・Static / Dynamic両方対象）**：`ECSSystem`が`TransformProcess`の直後に[所属を持たない内部Process](../ECS.md#entity-と配置)として登録し（所属を持つと`MeshRendererProcess`の削除時に`MeshRenderer`が共有扱いになり外せなくなるため）、`Read<TransformCache>`・`Read<TransformVersion>`・`Read<MeshRenderer>`・`Write<WorldBounds>`・`Write<RenderDirty>`を走査する。`TransformProcess`と同じくinactiveな行も対象とし、破棄予約済みの行だけを除く（再Active化したStaticが古いAABBを読まないため）。`bounds.transformVersion != version.value || bounds.sourceMesh != renderer.mesh`の時のみスカラーArvo法で再計算して世代と`sourceMesh`を更新し（`mesh == nullptr`時はゼロ化）、`RenderDirty::MarkTransform`で描画へ伝える。Meshの変更は`assetDirty`も立てるので、`assetDirty`が0なら`MeshRenderer`を読まず、世代の比較だけで終える。
- **Arvo法の置き場所**：ワールドAABBへの変換はECS側だけが行うため、`BoundsSoA::TransformBounds`を廃止して`WorldBoundsProcess`へ移す。
- **`sourceMesh`の前提**：Meshの差し替えはポインタ比較で検出する。同じ`Mesh`の頂点だけを書き換える再読込は現状存在しないため考慮しない。
- **オンデマンド確定**：`TransformProcess::EnsureWorld`と同等に`WorldBoundsProcess::EnsureWorldBounds(EntityHandle)`を用意し、ピッキングなど`PreRender`前に最新AABBが必要な処理から確定できるようにする。
- **Static / Dynamicの提出**：`MeshRendererProcess::Run`（Dynamic）と`StaticRenderSync::PreRender`（Static）が`WorldBounds`の`center`・`extents`を描画用の配列・提出データへコピーする。`StaticRenderSync::PreRender`はECSの`PreRender`実行後に呼ばれるため、同じフレームで再計算済みの値を読む。
- **既存`.scene`移行**：ランタイムで自動補完も検出もしない。移行時に一時パッチスクリプトで`TransformVersion`・`WorldBounds`・`RenderDirty`を付与し、スクリプト自体は削除する。付与漏れのMeshRendererは描画されない。

## MeshローカルAABBとSSE4.2 6平面フラスタムカリング

- **ローカルAABB**：`Mesh::ComputeBounds()`でロード・登録時に`positions`から`boundsCenter`・`boundsExtents`を1回算出し、`Mesh`のみに保持する（`DXMesh`には持たせない）。
- **ワールドAABB（Arvo法）**：ECS側の`WorldBoundsProcess`が`worldMatrix`で中心を変換し、`worldMatrix`上位3×3要素の絶対値で半サイズを変換して`WorldBounds`へ格納する（`RenderWorld`内では`TransformBounds`を呼ばない）。
- **共通6平面抽出とSSE4.2カリング**：`FrustumPlanes::FromViewProjection`が左手系深度`[0, 1]`の任意の`view * projection`行列からGribb-Hartmann法で正規化ワールド空間6平面（Left / Right / Bottom / Top / Near / Far）を抽出し、`BoundsSoA::IntersectFrustum`で4体同時判定する。
- **全ビュー・全カスケード共用**：Gameカメラ・Sceneカメラ・ShadowMap各カスケード（`FrameView::shadowViewProjections[cascade]`、`ShadowPass::FitViewProjection`が生成する光源側余白込みの行列）のすべてで同じカリング関数を呼び、可視オブジェクトのみを描画する。

## 主要ヘッダ契約

### [AssetData.h](../../../Engine/Include/Asset/AssetData.h)

```cpp
struct Mesh
{
    // 既存メンバに加えてローカルAABBを保持
    Vector3 boundsCenter{};
    Vector3 boundsExtents{};
    void ComputeBounds();
};
```

### `DX12Types.h`（GPUの型）と`RenderSubmission.h`（スレッドをまたぐ型）

GPUの型は`DX12Types.h`、メインスレッドからレンダースレッドへ渡す型はd3d12を含まない`RenderSubmission.h`に置く（[型の置き場所](RenderThread.md#スレッド境界ライフサイクル公開制限)）。

```cpp
// DX12Types.h
struct DXMesh
{
    // ローカルAABBはCPU側Meshのみに保持し、DXMeshへは複製しない
    std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> streams;
    ComPtr<ID3D12Resource> indexBuffer;
    D3D12_INDEX_BUFFER_VIEW indexView{};
    std::vector<SubMesh> subMeshes;
    uint32_t handleIndex = 0;               // 並べ替えのキーに使う
};

// RenderSubmission.h
struct StaticRenderableData
{
    EntityHandle entity;
    Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
    Vector3 boundsCenter{};                 // ワールドAABB
    Vector3 boundsExtents{};
    AssetHandle<Mesh> mesh;
    std::vector<const Material*> materials;
    std::vector<InstancePropertyOverride> overrides;
};

struct UIDrawItem
{
    Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
    Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
    Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
    AssetHandle<Mesh> mesh;
    const Material* material = nullptr;
    AssetHandle<Texture> mainImage;
    std::int32_t priority = 0;
};

struct RenderFramePacket
{
    std::uint64_t frameNumber = 0;
    float totalTime = 0.0f;
    std::vector<CameraSubmission> cameras;  // 各カメラが背景Materialを持つ
    std::optional<DirectionalLightData> light;
    RenderObjects objects;                  // Dynamicの描画対象。Clearでも行の値を残す
    std::vector<UIDrawItem> uiItems;

    void Clear();
};
```

### [RenderObjects.h](../../../Engine/Include/Graphics/RenderObjects.h)と[RenderDirty.h](../../../Engine/Include/ECSComponents/Rendering/RenderDirty.h)

```cpp
// RenderObjects.h。添字はすべてrenderId
struct RenderObjects
{
    BoundsSoA bounds;
    std::vector<Matrix4x4_SIMD> matrices;
    std::vector<AssetHandle<Mesh>> meshes;
    std::vector<MaterialList> materials;    // Slot順のHandle。5個までは確保しない。上書き値の有無も持つ
    std::vector<std::vector<InstancePropertyOverride>> properties;
    std::uint32_t count = 0;                // カリングの対象にする行数。引き渡すときに決まる

    void Grow(std::size_t size);
};

// RenderDirty.h
struct RenderDirty
{
    static constexpr std::uint8_t WRITE_COUNT = 2;  // 受け渡し枠の数

    RenderId renderId;
    std::uint8_t transformDirty = WRITE_COUNT;
    std::uint8_t assetDirty = WRITE_COUNT;  // 立てるときは必ずtransformDirtyも立てる
    bool wasActive = false;

    void MarkTransform();
    void MarkAll();
};
```

### `BoundsSoA.h`と`RenderWorld.h`

```cpp
// BoundsSoA.h
struct FrustumPlanes
{
    std::array<float, 6> nx{};
    std::array<float, 6> ny{};
    std::array<float, 6> nz{};
    std::array<float, 6> d{};

    static FrustumPlanes FromViewProjection(const Matrix4x4_SIMD& viewProjection);
};

class BoundsSoA
{
public:
    void Clear();
    void Reserve(std::size_t capacity);
    void PushBack(const Vector3& center, const Vector3& extents);
    void Set(std::size_t index, const Vector3& center, const Vector3& extents);
    void Resize(std::size_t size);          // 増えた行は空の行になる
    void SetEmpty(std::size_t index);       // カリングで必ず落ちるAABBにする
    Vector3 GetCenter(std::size_t index) const;
    void SwapAndPop(std::size_t index);
    std::size_t Size() const { return m_size; }

    void IntersectFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const;

private:
    std::size_t m_size = 0; // 16Bアライン配列6本（確保長は4の倍数）
};

// RenderWorld.h
struct CullView
{
    FrustumPlanes frustum;
    RenderType renderType{};
    Vector4 depthPlane{};                   // ワールド位置からカメラの奥行きを求める係数。透明の並べ替えに使う
};

class RenderWorld
{
public:
    // ワールドAABBは計算済みの値を受け取り、そのままBoundsSoAへ格納する
    void UpsertStatic(EntityHandle entity, const DXMesh* mesh,
        std::vector<const DXMaterial*> subMeshMaterials, const Matrix4x4_SIMD& worldMatrix,
        const Vector3& boundsCenter, const Vector3& boundsExtents,
        std::span<const InstancePropertyOverride> overrides = {});
    void RemoveStatic(EntityHandle entity);
    void ClearStatic();

    // 枠の配列を借用する。値は写さず、可視の行だけを描くときに読む
    void BeginDynamicFrame(const RenderObjects& objects, const DX12Resources& resources,
        const DXMaterial* missingMaterial);
    void ClearDynamic();

    void RefreshStaticInstances();      // Frame Setupで、Shaderの差し替えがあったフレームだけ呼ぶ

    CullingCounters CullFrustum(const CullView& view, VisibleSet& out) const;
    CullingCounters CullFrustum(const CullView& view, const CullRange& range, VisibleSet& out) const;

    std::size_t StaticCount() const { return m_staticBounds.Size(); }
    std::size_t DynamicCount() const { return m_objects ? m_objects->count : 0; }
    void Clear();
};
```

### [RenderCommand.h](../../../Engine/Include/Graphics/RenderCommand.h)

```cpp
enum class RenderCommandOrder : std::uint8_t
{
    ResourceUpload = 0,
    MaterialSync   = 1,
    WorldMutation  = 2,
    Presentation   = 3,
};

class IRenderCommand
{
public:
    virtual ~IRenderCommand() = default;
    virtual RenderCommandOrder GetOrder() const = 0;
    virtual void Execute(DX12Backend& backend) = 0;
};
// WorldMutationコマンド: SyncStaticRenderablesCommand（1フレーム1つ。Clearの有無・削除列・追加更新列を運ぶ）
```

### 3パス（`ShadowPass`・`ForwardRenderPass`・`UIRenderPass`）と[GraphicsSystem.h](../../../Engine/Include/Graphics/GraphicsSystem.h)

- 3パスは`IRenderPass::Execute`の契約で、ビューごとに`CullFrustum`から記録までを行う。段階の分け方は各パスに任せる。 [IRenderPass](../RenderPass.md#irenderpass)
- `GraphicsSystem`は`Submit(RenderData)`を廃止し、以下を公開する。Staticの同期は、追加・更新列、削除列、Clearの有無を1フレーム分まとめて受け取る入口1つとし、Entityごとの登録・削除・Clearの個別の入口は持たない。

```cpp
// 今フレームの描画対象の配列を、返却された行を空にして借りる。異なる行へは別々のスレッドから書いてよい
static RenderObjects* BeginRenderObjects(std::size_t rendererCount);
static std::uint32_t AcquireRenderId();         // 複数のジョブから同時に呼べる
static void ReleaseRenderId(std::uint32_t id);  // Mainで呼ぶ
static bool SubmitUI(const UIDrawItem& item);
```

## 検証と成立条件

- `BuildSolution.cmd`による全3構成（Editor / Development / Shipping x64）のビルドが通ること。
- 自動テスト（`ECSTests`・`TransformTests`、`AssetGraphicsTests`、`DX12BackendIntegration`、およびコマンド優先度ソート・UI分離・MeshローカルAABB・Arvo法・6平面抽出・SSE4.2カリング・Static SparseSet差分同期テスト）が全件通過すること。
- Editor・Game両構成で3D（Static / Dynamic混在・PBR / Unlit / Instancing / Shadow / Sky）・UI・ImGuiマルチビューポートが正常に描画され、視野外オブジェクトが適切にカリングされること、およびD3D12 Debug Layerのエラー・警告が発生しないこと。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [ECSの設計](../ECS.md)
- [レンダースレッド分離の設計](RenderThread.md)
- [Bindless移行の設計](Bindless.md)
- [自由定義InstancedStructと自動インスタンシングの設計](InstancedStruct.md)
- [RenderPass](../RenderPass.md)
- [ShadowMap](../ShadowMap.md)
- [UIシステム](../UI/README.md)
- [AssetData](../../../Engine/Include/Asset/AssetData.h)
- [RenderObjects](../../../Engine/Include/Graphics/RenderObjects.h)
- [RenderSubmission](../../../Engine/Include/Graphics/RenderSubmission.h)
- [DX12Types](../../../Engine/Include/Graphics/DX12Types.h)
- [RenderCommand](../../../Engine/Include/Graphics/RenderCommand.h)
- [GraphicsSystem](../../../Engine/Include/Graphics/GraphicsSystem.h)
- [MeshRenderer](../../../Engine/Source/ECSProcess/Rendering/MeshRendererProcess.cpp)
- [UIProcess](../../../Engine/Source/ECSProcess/UI/UIProcess.cpp)
- [ShadowPass](../../../Engine/Source/Graphics/ShadowPass.cpp)
