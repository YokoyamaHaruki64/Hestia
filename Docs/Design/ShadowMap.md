# Directional Light と Shadow Map

初期実装は平行光1灯を対象とし、描画するビューごとに最大4スライスの Shadow Map を記録する。描画データの提出と解決は [RenderPass](RenderPass.md) の流れを使う。

GBufferを入れた後は、LightingのCompute Shaderも同じShadow Mapと`SampleDirectionalShadow`を使う。カスケードの分割と定数は変わらない。 [Hybrid Rendering PipelineのLighting](Graphics/HybridPipeline.md#lighting)

## ライトの提出とビューの定数

`DirectionalLight` は色と強度を持つ。Editor の Hierarchy で `Create Directional Light` を選び、Transform の回転で向きを設定する。PreRender の Process は Transform 更新後の World Rotation からローカル +Z の向きを取り、光が進む方向として Graphics へ提出する。1フレームに最初に提出された有効なライトを全ビューで使い、提出は Render ごとに消費する。ライトの提出がない場合は、従来の確認用照明で描画し、影を無効にする。

影の描画距離、カスケード数、各カスケードの比率はビューごとの設定としてComponentの`Camera`に持たせる。影の遠端を `min(Far, ShadowDistance)` とし、0の場合はそのビューの影を無効にする。カスケード数は1から4で、`CascadeSplits` の先頭から有効数分を区間長の比率として使う。描画時に正規化し、保存値は変更しない。透視投影は縦 FOV と Aspect、正射影は投影幅・高さからカメラローカルの8頂点を作る。各区間の8頂点をライト空間へ移し、区間ごとの範囲を求める。

ライト空間の AABB を `OrthographicOffCenterLH` に渡す。光源側の深度に固定の50ワールド単位を加え、負の Near もそのまま使う。影の描画距離の初期値は50ワールド単位とする。Shadow Map は 2048 × 2048 とする。

`LightConstants` は光の進行方向、色、強度、カスケードごとの ViewProjection、遠端、ブレンド開始深度、描画中のカスケード番号を持つ。隣接カスケード間は各区間の終端10%で可視度を線形補間し、最後の区間は同じ範囲で影なしへ補間する。毎フレーム、ビューごとに Upload 領域へ書き、ShadowCaster用アドレスとForward用アドレスを保持する。`b4` をShadowCasterとForwardで共用し、カメラの `b3` はメインビューの定数を指す。

カスケードの分割と`LightConstants`の計算は`ShadowPass::BuildLightConstants(const ViewCamera&, const DirectionalLightData&) -> LightConstants`が行う。影が無効なビューでは`cascadeCount = 0`の定数を返す。CPUだけで完結する計算で、ライト空間への行列の当てはめ（`FitViewProjection`）と同じく`ShadowPass`に置き、GPUなしで単体テストできるようにする。`DX12Backend`は調整役として、ビューの確定、描画先とShadow Mapの確保、定数のUpload、Passへの接続を受け持つ。

## GPU 資源

`DX12ViewTarget` はビュー固有の `ShadowMap` を所有する。解像度は Color の描画寸法と独立とし、初回に確保して以後のフレームで再利用する。同じ Direct Queue で順番に読み書きする。資源の解放は GPU の使用完了後に行う。

Shadow Map は4スライスの `Texture2DArray` とし、スライス別の書き込み用 DSV と配列全体の読み取り用 SRV を作る。フレームの shader-visible heap にビューごとの SRV 枠を確保し、Forward 用に `t0, space4` へ設定する。

## Shader と記録順

1. `ShadowPass` が、カスケードごとに光源の視錐台で、Shader に記述された `RenderType = ShadowCaster` の Pass を影用 Command 列へ集める。`ShadowCaster` は VS を必須とし、アルファカットなどで使う PS は任意とする。PSO は Shader の Handle の `index` と Pass の番号でキャッシュし、`RenderType` から出力フォーマットを決める。
2. 各ビューの冒頭で `ShadowPass` がカスケードごとの DSV を設定して深度をクリアし、同じ Command 列を描画する。記録後に Shadow Map をピクセルシェーダーから読める状態へ遷移させる。
3. Backend がメインの Color、Depth、Viewport を設定し、Forward と UI を記録する。`DefaultPBR` は `Shadow.hlsl` の共通関数でワールド座標を変換し、深度比較を直接光へ掛ける。影無効時や Shadow Map の外側では直接光を通す。

