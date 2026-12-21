# `RenderWorld`とカリングの設計（Phase 3）

## 目的とスコープ

Phase 1（[レンダースレッド分離](RenderThread.md)）・Phase 2（[Bindless移行](Bindless.md)）および完了済みの[ECSクエリ改修・`StaticTag`](../ECS.md)を前提とする**Phase 3**の契約を定める。UI提出経路を3D描画から分離したうえで、レンダースレッド専有の`RenderWorld`（Hot / Cold分離、Static SparseSet＋Dynamicフラット列）とSSE4.2による6平面フラスタムカリング、およびStaticエンティティのDirty差分同期を導入する。

### 後続フェーズへの引き継ぎ（Phase 3スコープ外）

- **自由定義`[InstancedStruct]`と通常描画の統合**：シェーダーごとの任意インスタンス構造体（`worldMatrix`先頭自動挿入・`FETCH_INSTANCE_DATA`・`InstancePropertyBlock`）および通常描画（`PerObjectBuffer`）との統合整理は[自由定義InstancedStructと自動インスタンシングの設計](InstancedStruct.md)で定める。`RenderWorld`には将来カスタムバイト列を保持できる拡張余地を残す。
- **Dynamic列の差分同期化**：Phase 3では毎フレームフラット提出とし、さらなる削減が必要になった段階の最適化余地として残す。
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
- **Cold（AoS＋DX12解決済みポインタ）**：`DXMesh*`は[GPUResourceStorage](../../../Engine/Include/Graphics/GPUResourceStorage.h)、`DXMaterial*`は[DX12Resources](../../../Engine/Include/Graphics/DX12Resources.h)内の`std::unique_ptr`管理により`Finalize()`までアドレスが不変である。Static列は登録・更新時（`UpsertStatic`）に1回だけ、Dynamic列はフレーム開始時の展開時に1回だけ`DXMesh*`・`DXMaterial*`へ解決して保持し、ビュー・カスケードごとの`std::unordered_map`検索をゼロにする。
- **Pass振り分けの非キャッシュ**：`DXMaterial::shader`はEditor操作で差し替わり得るため、Pass振り分け結果までは永続キャッシュせず、`CollectVisible`時に解決済み`DXMaterial::shader`から振り分ける。
- **GPUなしテスト容易性**：`RenderWorld`が保持するのは前方宣言可能な`const DXMesh*`・`const DXMaterial*`のみとし、D3D12 APIを一切呼ばない。`BoundsSoA`・`FrustumPlanes`・`RenderWorld`はGPUデバイスなしで単体テストできる構造を保つ。

### Static列（SparseSet・`With<StaticTag>`）

`EntityHandle::index`（下位30ビット）を索引とするSparseSetでStaticオブジェクトを永続管理する。

- `m_staticSparse`（`[entity.index] -> denseIndex`、未登録は`UINT32_MAX`）と`m_staticEntities`（世代照合およびswap-and-pop時の逆引き用）により、検索・更新・削除をすべて$O(1)$配列アクセスで行う。
- 同じ`denseIndex`で`m_staticBounds`（`BoundsSoA`）・`m_staticMeshes`（`const DXMesh*`）・`m_staticMaterials`（`std::vector<std::vector<const DXMaterial*>>`、SubMesh順に解決済み）・`m_staticTransforms`（`InstanceConstants` 80バイト）を並列保持し、削除時はswap-and-popで密配列を維持する。

### Dynamic列（毎フレーム全入替・フラット提出）

- `MeshRendererProcess`に`using Components = ComponentList<MeshRenderer, WorldBounds>;`と`Without<StaticTag>`を適用し、DynamicのChunkのみを走査する。
- メイン側は1オブジェクトごとの`std::vector<const Material*>`確保を廃止し、`RenderFramePacket::dynamic`の区画（`DynamicSubmissionBuffer`）の`submissions`（`DynamicRenderSubmission`）と区画内の共有フラット配列`materials`（`materialOffset`・`materialCount`）へ`WorldBounds`の値とともに書き込む。区画は`GraphicsSystem::BeginDynamic`で借り、並列の`MeshRendererProcess`はジョブごとに1区画へ書く。 [ジョブごとの出力](../ECS.md#ジョブごとの出力)
- レンダースレッド側はフレーム開始時に`BeginDynamicFrame`→`PushDynamic`を呼び、受け取ったワールドAABB・`DynamicEntry`・共有フラット`m_dynamicMaterials`・`m_dynamicTransforms`へ展開する。

### 可視分パック展開（案1・`RenderObjectRef`なし）

- `RenderWorld::CollectVisible(frustum, targetRenderType, out)`（`const`）はStatic列・Dynamic列をカリングし、可視かつ`targetRenderType`のPassを持つオブジェクトのみを、呼び出し側の`VisibleSet`（作業配列`indices`、行列`worldMatrices`、`items`（`RenderItem`）、`commands`（`DrawCommand`））へ詰める。戻り値は候補と可視の件数（`CullingCounters`）。
- `CollectVisible`は`RenderWorld`を書き換えず、`out`にだけ書く。別の`VisibleSet`なら複数のパス・ビューから同時に呼べる。`VisibleSet`はパスのビューごとの作業データとして持ち、別の読み取り用の型は作らない。
- 件数が多いときは、登録をSIMDのブロック（4件）単位の範囲（`CollectRange`）に分けて範囲ごとに集め、範囲の順に結合する。 [共通ユーティリティ](ParallelRender.md#共通ユーティリティ)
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
- **自動着脱**：`MeshRendererProcess`の所属構成を`using Components = ComponentList<MeshRenderer, WorldBounds>;`とし、`AddProcess` / `RemoveProcess`で自動着脱する。
- **`WorldBoundsProcess`（`PreRender`・Static / Dynamic両方対象）**：`ECSSystem`が`TransformProcess`の直後に[所属を持たない内部Process](../ECS.md#entity-と配置)として登録し（所属を持つと`MeshRendererProcess`の削除時に`MeshRenderer`が共有扱いになり外せなくなるため）、`Read<TransformCache>`・`Read<TransformVersion>`・`Read<MeshRenderer>`・`Write<WorldBounds>`を走査する。`TransformProcess`と同じくinactiveな行も対象とし、破棄予約済みの行だけを除く（再Active化したStaticが古いAABBを読まないため）。`bounds.transformVersion != version.value || bounds.sourceMesh != renderer.mesh`の時のみスカラーArvo法で再計算して世代と`sourceMesh`を更新する（`mesh == nullptr`時はゼロ化）。
- **Arvo法の置き場所**：ワールドAABBへの変換はECS側だけが行うため、`BoundsSoA::TransformBounds`を廃止して`WorldBoundsProcess`へ移す。
- **`sourceMesh`の前提**：Meshの差し替えはポインタ比較で検出する。同じ`Mesh`の頂点だけを書き換える再読込は現状存在しないため考慮しない。
- **オンデマンド確定**：`TransformProcess::EnsureWorld`と同等に`WorldBoundsProcess::EnsureWorldBounds(EntityHandle)`を用意し、ピッキングなど`PreRender`前に最新AABBが必要な処理から確定できるようにする。
- **Static / Dynamicの提出**：`MeshRendererProcess::Run`（Dynamic）と`StaticRenderSync::PreRender`（Static）が`WorldBounds`の`center`・`extents`を提出データへコピーする。`StaticRenderSync::PreRender`はECSの`PreRender`実行後に呼ばれるため、同じフレームで再計算済みの値を読む。
- **既存`.scene`移行**：ランタイムで自動補完も検出もしない。移行時に一時パッチスクリプトで`TransformVersion`・`WorldBounds`を付与し、スクリプト自体は削除する。付与漏れのMeshRendererは描画されない。

## MeshローカルAABBとSSE4.2 6平面フラスタムカリング

- **ローカルAABB**：`Mesh::ComputeBounds()`でロード・登録時に`positions`から`boundsCenter`・`boundsExtents`を1回算出し、`Mesh`のみに保持する（`DXMesh`には持たせない）。
- **ワールドAABB（Arvo法）**：ECS側の`WorldBoundsProcess`が`worldMatrix`で中心を変換し、`worldMatrix`上位3×3要素の絶対値で半サイズを変換して`WorldBounds`へ格納する（`RenderWorld`内では`TransformBounds`を呼ばない）。
- **共通6平面抽出とSSE4.2カリング**：`FrustumPlanes::FromViewProjection`が左手系深度`[0, 1]`の任意の`view * projection`行列からGribb-Hartmann法で正規化ワールド空間6平面（Left / Right / Bottom / Top / Near / Far）を抽出し、`BoundsSoA::CullFrustum`で4体同時判定する。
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
};

// RenderSubmission.h
struct DynamicRenderSubmission
{
    Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
    Vector3 boundsCenter{};                 // ワールドAABB
    Vector3 boundsExtents{};
    AssetHandle<Mesh> mesh;
    uint32_t materialOffset = 0;
    uint32_t materialCount = 0;
    uint32_t overrideOffset = 0;
    uint32_t overrideCount = 0;
};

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
    std::vector<DynamicSubmissionBuffer> dynamic;  // 区画の順に描画へ渡す。各区画は提出・Material・上書き値の列を持つ
    std::vector<UIDrawItem> uiItems;

    void Clear();
};
```

### `RenderWorld.h`（新規）

```cpp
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
    void SwapAndPop(std::size_t index);
    std::size_t Size() const { return m_size; }

    void CullFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const;

private:
    std::size_t m_size = 0; // 16Bアライン配列6本（確保長は4の倍数）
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

    void BeginDynamicFrame(std::size_t estimatedCount, std::size_t estimatedMaterialCount);
    void PushDynamic(const DXMesh* mesh, std::span<const DXMaterial* const> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, const Vector3& boundsCenter, const Vector3& boundsExtents,
        std::span<const InstancePropertyOverride> overrides = {});
    void ClearDynamic();

    void RefreshStaticInstances();      // Frame Setupで、Shaderの差し替えがあったフレームだけ呼ぶ

    CullingCounters CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType, VisibleSet& out) const;
    CullingCounters CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType,
        const CollectRange& range, VisibleSet& out) const;

    std::size_t StaticCount() const { return m_staticBounds.Size(); }
    std::size_t DynamicCount() const { return m_dynamicBounds.Size(); }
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

- 3パスは`IRenderPass::Execute`の契約で、ビューごとに`CollectVisible`から記録までを行う。段階の分け方は各パスに任せる。 [IRenderPass](../RenderPass.md#irenderpass)
- `GraphicsSystem`は`Submit(RenderData)`を廃止し、以下を公開する。Staticの同期は、追加・更新列、削除列、Clearの有無を1フレーム分まとめて受け取る入口1つとし、Entityごとの登録・削除・Clearの個別の入口は持たない。

```cpp
// 今フレームのDynamicの提出区画をcount個以上にして借りる。異なる区画へは別々のスレッドから書いてよい
static std::span<DynamicSubmissionBuffer> BeginDynamic(std::size_t count);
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
- [RenderSubmission](../../../Engine/Include/Graphics/RenderSubmission.h)
- [DX12Types](../../../Engine/Include/Graphics/DX12Types.h)
- [RenderCommand](../../../Engine/Include/Graphics/RenderCommand.h)
- [GraphicsSystem](../../../Engine/Include/Graphics/GraphicsSystem.h)
- [MeshRenderer](../../../Engine/Source/ECSProcess/Rendering/MeshRendererProcess.cpp)
- [UIProcess](../../../Engine/Source/ECSProcess/UI/UIProcess.cpp)
- [ShadowPass](../../../Engine/Source/Graphics/ShadowPass.cpp)
