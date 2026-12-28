# Directional Light と Shadow Map

初期実装は平行光1灯を対象とし、描画するビューごとに最大4スライスの Shadow Map を記録する。描画データの提出と解決は [RenderPass](RenderPass.md) の流れを使う。

影は、LightingのCompute ShaderとForwardのピクセルシェーダーが、同じShadow Mapと`SampleDirectionalShadow`で読む。 [Hybrid Rendering PipelineのLighting](Graphics/HybridPipeline.md#lighting)

## ライトの提出とビューの定数

`DirectionalLight` は色と強度を持つ。Editor の Hierarchy で `Create Directional Light` を選び、Transform の回転で向きを設定する。PreRender の Process は Transform 更新後の World Rotation からローカル +Z の向きを取り、光が進む方向として Graphics へ提出する。1フレームに最初に提出された有効なライトを全ビューで使い、提出は Render ごとに消費する。ライトの提出がない場合は、従来の確認用照明で描画し、影を無効にする。

影の描画距離、カスケード数、各カスケードの比率はビューごとの設定としてComponentの`Camera`に持たせる。影の遠端を `min(Far, ShadowDistance)` とし、0の場合はそのビューの影を無効にする。カスケード数は1から4で、`CascadeSplits` の先頭から有効数分を区間長の比率として使う。描画時に正規化し、保存値は変更しない。透視投影は縦 FOV と Aspect、正射影は投影幅・高さからカメラローカルの8頂点を作る。各区間の8頂点をライト空間へ移し、区間ごとの範囲を求める。

ライト空間の AABB を `OrthographicOffCenterLH` に渡す。光源側の深度に固定の50ワールド単位を加え、負の Near もそのまま使う。影の描画距離の初期値は50ワールド単位とする。Shadow Map は 2048 × 2048 とする。

`LightConstants` は光の進行方向、色、強度、カスケードごとの ViewProjection、遠端、ブレンド開始深度、1テクセルのワールド幅、カスケード数を持つ。隣接カスケード間は各区間の終端10%で可視度を線形補間し、最後の区間は同じ範囲で影なしへ補間する。毎フレーム、ビューごとに Upload 領域へ書き、全パスが `b2` で読む。ShadowCaster を描くときは、カスケードごとに ViewProjection だけを光源側へ替えたカメラ定数を `b1` に設定する。シェーダーは影の描画かどうかを意識しない。

カスケードの分割と`LightConstants`の計算は`ShadowPass::BuildLightConstants(const CameraConstants&, const DirectionalLightData&) -> LightConstants`が行う。影が無効なビューでは`cascadeCount = 0`の定数を返す。CPUだけで完結する計算で、ライト空間への行列の当てはめ（`FitViewProjection`）と同じく`ShadowPass`に置き、GPUなしで単体テストできるようにする。`DX12Backend`は調整役として、ビューの確定と定数のUploadを受け持つ。

## GPU 資源

Shadow Map は、ビューごとの画面用のテクスチャの1つ（名前は `ShadowMap`）として `ViewTextures` が持つ。解像度は画面の大きさと独立に固定する。影が無効なビューでは `ShadowPass` を並べず、Shadow Map も作らない。 [ビューのテクスチャの表](Graphics/RenderGraph.md#ビューのテクスチャの表)

4スライスの `Texture2DArray` とし、スライス別の書き込み用 DSV と配列全体の読み取り用 SRV を作る。シェーダーは、ほかの画面用のテクスチャと同じく `ShadowMap` の名前で読む。

## Shader と記録順

1. `ShadowPass` が、カスケードごとに光源の視錐台で、Shader に記述された `RenderType = ShadowCaster` の Pass を集め、カスケードごとの DSV を設定して並列に記録する。`ShadowCaster` は VS を必須とし、アルファカットなどで使う PS は任意とする。PSO は Shader の Handle の `index` と Pass の番号でキャッシュし、`RenderType` から出力フォーマットを決める。
2. 深度のクリアと、読む前の状態遷移は、パスの宣言から `RenderGraph` が記録する。
3. Lighting と Forward は `Shadow.hlsl` の `SampleDirectionalShadow` でワールド座標を変換し、深度を比較した可視度を `LightData::shadow` として光の計算へ渡す。影無効時や Shadow Map の外側では1を返す。

