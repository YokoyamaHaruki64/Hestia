# SkyDome

Game と Editor の Scene ビューで同じ空の Material を使う。全天球テクスチャは System Texture として、水面などの MaterialShader からも参照できる。 [RenderPass](RenderPass.md) ・ [MaterialShader](MaterialShader.md)

## Scene と Camera の設定

Scene ごとの Sky Material と Sky Texture の GUID は `SceneSettings` が保持する。Editor では `SettingsWindow` の `Scene Settings` タブで両方を指定できる。Material を省略した Scene には既存の `Sky.matsh` を使う組み込みの `Default_Sky.material` を設定する。Sky Texture は任意の共通入力とする。Scene の復元や設定変更時に `SceneSystem` が Asset をロードし、Sky Pass と Backend は `SceneSystem::GetSettings()` の GUID でロード済みの Asset を取得する。 [Scene の保存スキーマ](Serialize/SceneSerialization.md#scene-settings) ・ [SettingsWindow](Editor.md#settingswindow)

| 設定 | 初期値 | 動作 |
| --- | --- | --- |
| `CameraClearMode::ClearColor` | 既定のモード | ビューをクリアした色を背景にする。 |
| `CameraClearMode::Sky` | 選択可能 | 現在の Scene の Sky Material で背景を描く。 |

Camera の Inspector では表示モードを編集する。Scene／Prefab に保存する値は `ClearColor` が 0、`Sky` が 1。旧 `SkyTexture` の保存値 1 は `Sky` として読み込む。モードの保存値がない Camera は `ClearColor` で復元する。 [Component のシリアライズ](Serialize/ComponentSerialization.md)

`CameraProcess` は、選択した Game Camera のクリアモードを Graphics に渡す。初版は Game のクリアモードを Scene ビューにも使い、空の方向はそれぞれの View と Projection から計算する。Game ビューが非表示の場合も、Scene ビューに同じ空を表示できる。Game 用 Camera がない場合のクリアモードは `ClearColor` とする。

`Sky` モードで有効な Sky Material があれば、Sky Texture の有無にかかわらず描画する。Sky Texture が未設定、または GPU で解決できない場合も既存の System SRV をバインドし、見た目は使用する Shader に委ねる。水面などは Camera のクリアモードにかかわらず、現在の Scene の Sky Texture を参照できる。

## テクスチャと方向

既定の Sky Material は、経度・緯度を横長 2:1 の画像に対応させた正距円筒図法の 2D テクスチャを使う。既存の Texture Asset と同じ経路で読み込む。

Sky Pass は全画面三角形を1枚記録する。ピクセルごとの画面座標と逆 Projection から View 空間の視線方向を求め、View の逆回転で World 空間へ移す。これにより、カメラの回転と画角が空の見える方向に反映される。座標変換に使う Camera の姿勢は回転成分とする。

共通 HLSL のサンプリング関数は、正規化した World 方向から経度・緯度の UV を求め、`SkyTexture` のサンプル色を返す。画像の中心は World の +Z、上端は +Y とする。U は `0.5 + atan2(x, z) / (2π)` で横方向に周回し、V は `acos(clamp(y, -1, 1)) / π` で上から下へ進む。Sky は視線方向、水面は反射方向を渡す。

差し替えた MaterialShader は `SkyTexture` を使わずに空を計算できる。レイマーチ雲を導入するときは、密度・高度・風速をまず HLSL の定数で扱う。水面も対応する Material に差し替え、視線方向と反射方向から同じ空を評価できるようにする。

## System Texture のバインド

| 項目 | 割り当て |
| --- | --- |
| HLSL から見えるテクスチャ | `Texture2D SkyTexture : register(t0, space0)` |
| Root Parameter | `PerSystemSRV` |
| Sampler | `s4` の線形サンプラー。U は Wrap、V は Clamp。 |
| 更新単位 | フレームごと。Game と Scene で同じテクスチャを使い、有効な参照がない場合は黒を返す既定の SRV を使う。 |

`DX12Backend::BeginDraw()` が、描画するビューがあるフレームの開始時に `SceneSettings` の Sky Texture を取得し、System Texture のテーブルをバインドする。`RecordView()` はビューごとの Camera 定数をバインドする。Sky Pass は選択した Material の定数と SRV を `BindMaterial()` で設定してから描画する。 [DX12Backend.cpp](../../Engine/Source/Graphics/DX12Backend.cpp) ・ [DX12Frames.cpp](../../Engine/Source/Graphics/DX12Frames.cpp)

同一フレームの Game と Scene は、フレーム資源に確保した同じ System Texture テーブルを参照する。記録済み Draw が参照する Descriptor は Fence の完了まで保持する。System、Material、UI の各テーブルは同じ shader-visible SRV heap の別領域を使う。

## 描画順と深度

Game と Scene の記録順は **クリア → Opaque / Masked → Sky → Transparent** とし、Game はその後に UI を記録する。ビューの Color と Depth は開始時にクリアする。Backend は Forward と UI を順に登録する。Forward は `Build` と `Sort` をフレームごとに一度行い、各ビューの `Record` 内で Opaque と Masked の後に `SkyRenderPass::Record` を呼び、その後に Transparent を記録する。 [RenderPass](RenderPass.md) ・ [UI の描画](UI/README.md#描画)

Sky Pass は MaterialShader の先頭 Pass を使う。頂点入力とインスタンシングを必要としない三角形の Pipeline を使い、`SV_VertexID` で全画面三角形を組み立てる。差し替える Shader も次の深度設定に従う。

| Sky Pass の深度設定 | 値 |
| --- | --- |
| 頂点のクリップ空間 Z | `clip.z = clip.w`。深度は最遠の `1.0`。 |
| 深度比較 | `LESS_EQUAL` |
| 深度書き込み | `OFF` |
| ピクセルシェーダー | `[earlydepthstencil]` を指定する。 |

深度を `1.0` でクリアしておくことで、不透明・マスク描画が手前の深度を書いたピクセルでは、空のテクスチャを読む前に深度検査で落とせる。透明物は Sky の後に記録し、空を含む Color にブレンドする。 [深度のクリア](../../Engine/Source/Graphics/DX12Presentation.cpp) ・ [HLSL の earlydepthstencil](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sm5-attributes-earlydepthstencil)

## 初版の確認項目

- Game と Scene で同じ空が、それぞれの視点で見える。Game が非表示でも Scene に空が描かれる。
- Camera を切り替えると、新しい Camera のモードが両ビューに反映される。水面などは同じ Scene の空を参照する。
- `SettingsWindow` で Material を差し替えると背景の描画が切り替わる。Scene 再読み込み後も両方の Asset 参照と Camera のモードが復元される。
- テクスチャを使わない Sky Material は、Sky Texture 未設定でも描画できる。
- カメラを回すと向けた方向の空が見え、カメラを平行移動したときの背景の向きは維持される。
- 不透明物とマスク付きの物体が空を遮り、透明物は空の上で合成される。UI はその後で重なる。
- テスト用 MaterialShader から `SkyTexture` を読める。`ClearColor` モードでも、Scene の有効なテクスチャを参照できる。
