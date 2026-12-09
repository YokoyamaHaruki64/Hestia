# Directional Light と Shadow Map

初期実装は平行光1灯を対象とし、描画するビューごとに1枚の Shadow Map を記録する。描画データの提出と解決は [RenderPass](RenderPass.md) の流れを使う。

## ライトの提出とビューの定数

`DirectionalLight` は色、強度、影の描画距離を持つ。Editor の Hierarchy で `Create Directional Light` を選び、Transform の回転で向きを設定する。PreRender の Process は Transform 更新後の World Rotation からローカル +Z の向きを取り、光が進む方向として Graphics へ提出する。1フレームに最初に提出された有効なライトを全ビューで使い、提出は Render ごとに消費する。ライトの提出がない場合は、従来の確認用照明で描画し、影を無効にする。

ビューのカメラ位置・回転と投影パラメータを使う。影の遠端を `min(Far, ShadowDistance)` とし、透視投影は縦 FOV と Aspect、正射影は投影幅・高さからカメラローカルの8頂点を作る。カメラの位置と回転から拡縮を含まない World 行列を組み立て、原点から光の進行方向を向く LightView との積で8頂点をライト空間へ移す。

ライト空間の AABB を `OrthographicOffCenterLH` に渡す。光源側の深度に固定の50ワールド単位を加え、負の Near もそのまま使う。描画距離の初期値は50、0で影を無効にする。Shadow Map は 2048 × 2048 とする。

`LightConstants` は光の進行方向、色、強度、ライトの ViewProjection と有効なカスケード数を持つ。毎フレーム、ビューごとに Upload 領域に書き、`FrameView` が GPU アドレスを保持する。`b4` を ShadowCaster と Forward で共用し、カメラの `b3` はメインビューの定数を指す。

## GPU 資源

`DX12ViewTarget` はビュー固有の `ShadowMap` を所有する。解像度は Color の描画寸法と独立とし、初回に確保して以後のフレームで再利用する。同じ Direct Queue で順番に読み書きする。資源の解放は GPU の使用完了後に行う。

Shadow Map は初期状態で1スライスの `Texture2DArray` とし、書き込み用 DSV と配列全体の読み取り用 SRV を作る。フレームの shader-visible heap にビューごとの SRV 枠を確保し、Forward 用に `t0, space4` へ設定する。

## Shader と記録順

1. `ResolveSubmissions` が Shader に記述された `RenderType = ShadowCaster` の Pass を影用 Command 列へ振り分ける。`ShadowCaster` は VS を必須とし、アルファカットなどで使う PS は任意とする。PSO は Pass のポインタでキャッシュし、`RenderType` から出力フォーマットを決める。
2. 各ビューの冒頭で `ShadowPass` がそのビューの DSV を設定し、深度をクリアして Command 列を描画する。記録後に Shadow Map をピクセルシェーダーから読める状態へ遷移させる。
3. Backend がメインの Color、Depth、Viewport を設定し、Forward と UI を記録する。`DefaultPBR` は `Shadow.hlsl` の共通関数でワールド座標を変換し、深度比較を直接光へ掛ける。影無効時や Shadow Map の外側では直接光を通す。

CSM を追加する場合は、ビュー内で視錐台を分割し、ライトの ViewProjection と DSV を各スライスに用意する。
