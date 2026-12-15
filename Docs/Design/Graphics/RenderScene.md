# `RenderScene`とカリングの設計（Phase 3）

## 目的とスコープ

Phase 1（[レンダースレッド分離](RenderThread.md)）・Phase 2（[Bindless移行](Bindless.md)）に続く**Phase 3**の契約を定める。[ECSの設計](../ECS.md)のクエリ改修（`Read<T>`・`Write<T>`・`With<T>`・`Without<T>`・0バイトTag・`StaticTag`）を前提に、UI提出経路の分離、レンダースレッド専有の`RenderScene`（SoA・Static / Dynamic 2列）、およびSSE4.2による6平面フラスタムカリングを導入する。

### 後続フェーズへの引き継ぎ（Phase 3スコープ外）

- **自由定義`[InstancedStruct]`と通常描画の統合**：シェーダーごとの任意インスタンス構造体（`worldMatrix`先頭自動挿入・`FETCH_INSTANCE_DATA`・`MeshRenderer`の疎な`PropertyID`オーバーライド表）および通常描画（`PerObjectBuffer`）との統合整理は独立トピックとして後続で設計する。`RenderScene`には将来カスタムバイト列を保持できる拡張余地を残す。
- **Dynamic列の差分同期化**：Phase 3では毎フレームフラット提出とし、さらなる削減が必要になった段階の最適化余地として残す。
- **Copy Queue導入**：Phase 4として`DX12Resources`内部で完結させる形で検討する。

## UI提出経路の分離

- 2D矩形UIを3Dの`RenderScene`や`RenderData`から切り離し、`RenderFramePacket`へ専用列`std::vector<UIDrawItem> m_uiItems`を設けて毎フレームピンポン提出する。
- `UIDrawItem`は`drawWorld`、`projection`、`color`、`material`（`const Material*`）、`mainImage`（`AssetHandle<Texture>`）、`priority`を持つ。
- `RenderData`・`RendererKind`・型消去`void* context`・`std::deque<UIRenderContext>`を廃止する。

## `RenderScene`（レンダースレッド専有・SoA・Static / Dynamic 2列）

### 共通SoAコンテナ構造

Static列とDynamic列で同じSoAレイアウトを持ち、キャッシュ効率とSIMDカリング判定を揃える。

| 要素 | 格納形式 | 用途 |
| --- | --- | --- |
| ワールドAABB | 16バイトアライン`float`配列6本（`boundsCenterX` / `Y` / `Z`、`boundsExtentX` / `Y` / `Z`） | SSE4.2（4体同時）の6平面交差判定 |
| 変換・色 | `worldMatrices`（`Matrix4x4_SIMD`）、`instanceColors`（`Vector4`） | Draw用データ |
| Mesh・Material | `meshes`（`const DXMesh*`）、`materialOffsets` / `materialCounts`、共有フラット列`materials`（`const DXMaterial*`） | `RenderItem`生成 |

### Static列（`With<StaticTag>`・永続＋差分同期）

- レンダースレッド専有のStatic SoA列と、`EntityHandle`→配列添字の索引を保持し、削除時はswap-and-popで密配列を維持する。
- メイン側は`Material::MarkDirty()`と同じDirty集約パターン（`MarkStaticDirty(EntityHandle)`）で変更を集約し、`StaticTag`切替・`Active`切替・破棄・Static EntityのTransform / Mesh / Material変更時だけ`PreRender`で`UpsertStaticRenderable`または`RemoveStaticRenderable`コマンドを投入する（Scene切替・クリア時は`ClearStaticRenderables`後に`With<StaticTag>`を一括登録する）。
- 通常フレームではStatic側のメイン走査・データコピー・ワールドAABB再計算をすべてゼロに抑える。

### Dynamic列（`Without<StaticTag>`・毎フレーム・フラット提出）

- `MeshRendererProcess`に`Without<StaticTag>`を指定し、DynamicのChunkのみを走査する。
- 1オブジェクトごとの`std::vector<const Material*>`確保を廃止し、`RenderFramePacket`のDynamic項目列と共有フラット`m_materialRefs`配列（`materialOffset`・`materialCount`）へ予約容量を再利用して書き込む。
- レンダースレッド側でフレーム開始時にDynamic SoA列へ展開する。

## MeshローカルAABBとSSE4.2 6平面フラスタムカリング

### ローカルAABBとワールドAABB算出

- `Mesh`（ロード・登録時に`m_positions`から1回算出）および`DXMesh`にローカルAABB（`m_boundsCenter`・`m_boundsExtents`）を持たせる。
- ワールドAABBはArvo法（中心を`worldMatrix`で変換し、半サイズを`worldMatrix`の上位3×3各要素の絶対値で変換）で算出し、Static列は登録・更新時のみ、Dynamic列はフレーム開始時にSoA 6本へ格納する。

### 共通6平面抽出とSSE4.2カリング

- 左手系深度`[0, 1]`の任意の`view * projection`行列からGribb-Hartmann法でワールド空間6平面（Left / Right / Bottom / Top / Near / Far）を正規化抽出する。
- Gameカメラ・Sceneカメラ・ShadowMap各カスケード（`ShadowPass::FitViewProjection`が生成する光源側余白込みの`shadowViewProjection`）のすべてに対し、**共通のSSE4.2 4体同時カリング関数1本**でStatic列＋Dynamic列を判定する。
- ビューごと・カスケードごとに可視オブジェクト添字を確定し、通過分だけ`Build`・`Sort`・`Record`へ渡す（ShadowMapも可視範囲外のオブジェクトを除外する）。

## 検証と成立条件

- `BuildSolution.cmd`による全3構成（Editor / Development / Shipping x64）のビルドが通ること。
- 自動テスト（更新後の`ECSTests`・`TransformTests`、`AssetGraphicsFixture`、`DX12BackendIntegration`、およびStatic差分同期・UI分離・AABB / SSE4.2カリング検証テスト）が全件通過すること。
- Editor・Game両構成で3D（Static / Dynamic混在・PBR / Unlit / Instancing / Shadow / Sky）・UI・ImGuiマルチビューポートが正常に描画され、視野外オブジェクトが適切にカリングされること、およびD3D12 Debug Layerのエラー・警告が発生しないこと。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [ECSの設計](../ECS.md)
- [レンダースレッド分離の設計](RenderThread.md)
- [Bindless移行の設計](Bindless.md)
- [RenderPass](../RenderPass.md)
- [ShadowMap](../ShadowMap.md)
- [UIシステム](../UI/README.md)
- [AssetData](../../../Engine/Include/Asset/AssetData.h)
- [MeshRenderer](../../../Engine/Source/Graphics/MeshRenderer.cpp)
- [UIProcess](../../../Engine/Source/UI/UIProcess.cpp)
- [ShadowPass](../../../Engine/Source/Graphics/ShadowPass.cpp)
