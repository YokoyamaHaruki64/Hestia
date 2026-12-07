# SkyDome

Game と Editor の Scene ビューで同じ空を表示する。全天球テクスチャは System Texture として、水面などの MaterialShader からも参照できるようにする。 [RenderPass](RenderPass.md) ・ [MaterialShader](MaterialShader.md)

## Scene と Camera の設定

Scene ごとの空のテクスチャは `SceneSettings` が保持する。Editor では `SettingsWindow` の `Scene Settings` タブで Texture Asset を指定する。Scene の復元と設定変更が確定したときに、`SceneSystem` が保存用 GUID を `AssetHandle<Texture>` に解決し、`GraphicsSystem::SetSkyTexture(handle)` に渡す。Graphics はフレームごとにその Handle を取り込み、Game と Scene ビューで共用する。 [Scene の保存スキーマ](Serialize/SceneSerialization.md#scene-settings) ・ [SettingsWindow](Editor.md#settingswindow)

| 設定 | 初期値 | 動作 |
| --- | --- | --- |
| `CameraClearMode::ClearColor` | 既定のモード | ビューをクリアした色を背景にする。 |
| `CameraClearMode::SkyTexture` | 選択可能 | 現在の Scene が指定した全天球テクスチャを背景に描く。 |

Camera の Inspector では表示モードを編集する。Scene／Prefab 内の Camera Component にはモードを保存する。モードの保存値がない Camera は `ClearColor` で復元する。 [Component のシリアライズ](Serialize/ComponentSerialization.md)

`CameraProcess` は、選択した Game Camera のクリアモードを Graphics に渡す。初版は Game のクリアモードを Scene ビューにも使い、空の方向はそれぞれの View と Projection から計算する。Game ビューが非表示の場合も、Scene ビューに同じ空を表示できる。Game 用 Camera がない場合のクリアモードは `ClearColor` とする。

テクスチャが未設定、または GPU で解決できない場合は、クリア色を背景に使う。水面などが参照する System Texture は、Camera のクリアモードにかかわらず現在の Scene の空を使う。

## テクスチャと方向

初版は、経度・緯度を横長 2:1 の画像に対応させた、正距円筒図法の 2D テクスチャを使う。既存の Texture Asset と同じ経路で読み込む。

Sky Pass は全画面三角形を1枚記録する。ピクセルごとの画面座標と逆 Projection から View 空間の視線方向を求め、View の逆回転で World 空間へ移す。これにより、カメラの回転と画角が空の見える方向に反映される。座標変換に使う Camera の姿勢は回転成分とする。

共通 HLSL のサンプリング関数は、正規化した World 方向から経度・緯度の UV を求め、`SkyTexture` のサンプル色を返す。画像の中心は World の +Z、上端は +Y とする。U は `0.5 + atan2(x, z) / (2π)` で横方向に周回し、V は `acos(clamp(y, -1, 1)) / π` で上から下へ進む。Sky は視線方向、水面は反射方向を渡す。

## System Texture のバインド

| 項目 | 割り当て |
| --- | --- |
| HLSL から見えるテクスチャ | `Texture2D SkyTexture : register(t0, space0)` |
| Root Parameter | `PerSystemSRV` |
| Sampler | `s4` の線形サンプラー。U は Wrap、V は Clamp。 |
| 更新単位 | フレームごと。Game と Scene で同じテクスチャを使い、有効な参照がない場合は黒を返す既定の SRV を使う。 |

`DX12Backend::RecordView()` が描画先を準備し、Camera の定数と System Texture のテーブルを、対象ビューの Pass を記録する前にバインドする。`BindMaterial()` は Material 用の定数と SRV を設定する。導入前の `BindMaterial()` は `PerSystemSRV` にも Material のテーブルを設定しているため、System Texture の設定はビューの開始時へ移す。 [DX12Backend.cpp](../../Engine/Source/Graphics/DX12Backend.cpp) ・ [DX12Frames.cpp](../../Engine/Source/Graphics/DX12Frames.cpp)

同一フレームの Game と Scene は、フレーム資源に確保した同じ System Texture テーブルを参照する。記録済み Draw が参照する Descriptor は Fence の完了まで保持する。System、Material、UI の各テーブルは同じ shader-visible SRV heap の別領域を使う。

## 描画順と深度

Game と Scene の記録順は **クリア → Opaque / Masked → Sky → Transparent** とし、Game はその後に UI を記録する。ビューの Color と Depth は開始時にクリアする。Backend の Pass 一覧は、Forward の不透明系、Sky、Forward の透明、UI の順に登録する。Forward の `Build` と `Sort` はフレームごとに一度行い、透明の Pass は同じ結果を使って `Record` する。 [RenderPass](RenderPass.md) ・ [UI の描画](UI/README.md#描画)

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
- `SettingsWindow` で画像を差し替えると、背景と水面の参照に反映される。Scene 再読み込み後も設定と Camera のモードが復元される。
- テクスチャ未設定や解決失敗時は、クリア色で描画される。
- カメラを回すと向けた方向の空が見え、カメラを平行移動したときの背景の向きは維持される。
- 不透明物とマスク付きの物体が空を遮り、透明物は空の上で合成される。UI はその後で重なる。
- テスト用 MaterialShader から `SkyTexture` を読める。`ClearColor` モードでも、Scene の有効なテクスチャを参照できる。
