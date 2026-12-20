# SkyDome

空はCameraの**背景Material**として描く。背景Materialは普通のMaterialで、Graphicsは空専用の状態を持たず、「背景Materialを全画面に描く」汎用の処理だけを持つ。「Sky」の語は、組み込みのシェーダー（`Sky.matsh`）とMaterial（`Default_Sky.material`）の名前にだけ残る。 [RenderPass](RenderPass.md) ・ [MaterialShader](MaterialShader.md)

## Camera の背景 Material

Componentの`Camera`は、クリアモードと背景Materialを持つ。背景Materialの既定値は、`Sky.matsh`を使う組み込みの`Default_Sky.material`とする。全天球テクスチャは`Sky.matsh`のTextureプロパティ`_SkyTexture`としてMaterialに設定する。Sceneごとの空の設定（`SceneSettings`）、Sceneファイルの`settings`の節、Editorの設定パネル（`SettingsWindow`）は持たない。既存の`.scene`は書き換え、読み込み側に旧形式の互換処理は入れない。 [Scene の保存スキーマ](Serialize/SceneSerialization.md)

| 設定 | 初期値 | 動作 |
| --- | --- | --- |
| `CameraClearMode::ClearColor` | 既定のモード | ビューをクリアした色を背景にする。 |
| `CameraClearMode::Material` | 選択可能 | Cameraの背景Materialで背景を描く。 |

Camera の Inspector では表示モードと背景Materialを編集する。Scene／Prefab に保存するモードの値は `ClearColor` が 0、`Material` が 1（改名前の`Sky`と同じ値）。モードの保存値がない Camera は `ClearColor` で復元する。 [Component のシリアライズ](Serialize/ComponentSerialization.md)

`CameraProcess`は、ゲームカメラのクリアモードと背景Materialを`CameraSubmission`で毎フレームGraphicsへ渡す。レンダー側は背景Materialを他のMaterialと同じく`DXMaterial`へ解決する。Material自体の変更は既存のdirty同期（`SyncMaterialCommand`）に乗るため、背景専用の通知は持たない。Graphicsは背景を解決するために`SceneSystem`と`AssetSystem`を読まない。 [レンダースレッドのリソース同期](Graphics/RenderThread.md#リソース同期)

EditorのSceneビューは、ゲームカメラの`CameraSubmission`からクリアモードと背景Materialを借り、空の方向はそれぞれの View と Projection から計算する。Game ビューが非表示の場合も、Scene ビューに同じ背景を表示できる。Sceneビュー独自の背景設定が必要になったら追加し、その既定値をゲームカメラの設定にして挙動を変えない。Game 用 Camera がない場合のクリアモードは `ClearColor` とする。

`Material`モードで有効な背景Materialがあれば、Textureの有無にかかわらず描画する。`Sky.matsh`は`_SkyTexture ("Sky Texture", Texture2D) = "black"`と既定値を黒で宣言し、未設定のときは黒い背景になる。GPUで解決できない場合も、通常のMaterial Textureと同じくPropertyの既定値のTextureを使う。他の背景Materialの見た目は、使用するShaderの既定値に委ねる。水面などで同じTextureを読みたい場合は、利用者が各Materialに同じTextureを設定する。全体で共有するTextureが必要になったら、名前付きのグローバルなTextureを後で追加する。

## テクスチャと方向

既定の Sky Material は、経度・緯度を横長 2:1 の画像に対応させた正距円筒図法の 2D テクスチャを使う。既存の Texture Asset と同じ経路で読み込む。

背景の描画は全画面三角形を1枚記録する。ピクセルごとの画面座標と逆 Projection から View 空間の視線方向を求め、View の逆回転で World 空間へ移す。これにより、カメラの回転と画角が空の見える方向に反映される。座標変換に使う Camera の姿勢は回転成分とする。

`Sky.matsh`のサンプリング関数`SampleSky`は、正規化した World 方向から経度・緯度の UV を求め、`_SkyTexture`のサンプル色を返す。画像の中心は World の +Z、上端は +Y とする。U は `0.5 + atan2(x, z) / (2π)` で横方向に周回し、V は `acos(clamp(y, -1, 1)) / π` で上から下へ進む。Skyは視線方向を渡す。`SampleSky`と`_SkyTexture`は`Sky.matsh`に置き、共通HLSLと`PerFrameConstants`は空のTextureを持たない。

差し替えた MaterialShader は Texture を使わずに空を計算できる。レイマーチ雲を導入するときは、密度・高度・風速をまず HLSL の定数で扱う。水面も対応する Material に差し替え、視線方向と反射方向から同じ空を評価できるようにする。

## 背景 Material のバインド

| 項目 | 割り当て |
| --- | --- |
| HLSL から見えるテクスチャ | `Sky.matsh`のTextureプロパティ`_SkyTexture`。SRVインデックスは`PerMaterial`（`b3`）に入る |
| Sampler | `s4` の線形サンプラー。U は Wrap、V は Clamp。 |
| 更新単位 | Materialごと。背景Materialの変更は他のMaterialと同じくdirty同期で反映する |

フレームは`DX12Backend::RenderFrame`→`BeginFrameInternal`→ビューごとの`RecordView`→`EndFrameInternal`の順に記録する。`RecordView()`はビューごとの Camera 定数をバインドし、Forwardの`Record`がビューの`CameraSubmission`の背景Materialの定数とSRVインデックスを`BindMaterial()`で設定してから描画する。 [DX12Backend.cpp](../../Engine/Source/Graphics/DX12Backend.cpp) ・ [DX12Frames.cpp](../../Engine/Source/Graphics/DX12Frames.cpp)

同一フレームの Game と Scene は、同じ背景Materialの`DXMaterial`を参照する。記録済み Draw が参照する定数は Fence の完了まで保持する。Textureは単一Shader-Visible Descriptor HeapのSRVインデックスで参照する（[Bindless移行の設計](Graphics/Bindless.md)）。

## 描画順と深度

Game と Scene は **Shadow Map → メイン描画先のクリア → Opaque / Masked → 背景 → Transparent** の順に記録し、Game はその後に UI を記録する。Forward は `Build` と `Sort` をフレームごとに一度行い、各ビューの `Record` 内で Opaque と Masked の後に背景を記録する。背景の記録は`ForwardRenderPass`内の関数とし、独立したPassのクラスは持たない。ProfilerのGPU区間名は「Background」とする。 [RenderPass](RenderPass.md) ・ [UI の描画](UI/README.md#描画)

背景の描画は MaterialShader の先頭 Pass を使う。頂点入力とインスタンシングを必要としない三角形の Pipeline を使い、`SV_VertexID` で全画面三角形を組み立てる。差し替える Shader も次の深度設定に従う。

| 背景の深度設定 | 値 |
| --- | --- |
| 頂点のクリップ空間 Z | `clip.z = clip.w`。深度は最遠の `1.0`。 |
| 深度比較 | `LESS_EQUAL` |
| 深度書き込み | `OFF` |
| ピクセルシェーダー | `[earlydepthstencil]` を指定する。 |

深度を `1.0` でクリアしておくことで、不透明・マスク描画が手前の深度を書いたピクセルでは、空のテクスチャを読む前に深度検査で落とせる。透明物は背景の後に記録し、空を含む Color にブレンドする。 [深度のクリア](../../Engine/Source/Graphics/DX12Presentation.cpp) ・ [HLSL の earlydepthstencil](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sm5-attributes-earlydepthstencil)

## 初版の確認項目

- Game と Scene で同じ空が、それぞれの視点で見える。Game が非表示でも Scene に空が描かれる。
- Camera を切り替えると、新しい Camera のモードと背景Materialが両ビューに反映される。
- Camera の Inspector で背景Materialを差し替えると背景の描画が切り替わる。Scene 再読み込み後も背景Materialの参照と Camera のモードが復元される。
- テクスチャを使わない背景Materialは、`_SkyTexture`未設定でも描画できる。
- カメラを回すと向けた方向の空が見え、カメラを平行移動したときの背景の向きは維持される。
- 不透明物とマスク付きの物体が空を遮り、透明物は空の上で合成される。UI はその後で重なる。
- 背景Materialの`_SkyTexture`を変更すると、dirty同期で次のフレームから反映される。
