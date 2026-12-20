# SceneWindow の設計

`SceneWindow` は現在の `ECSWorld` を Editor 専用カメラから表示する `EditorWindow`。`Editor` が一つ所有し、ImGui のドック、フロート、別ウィンドウへの切り離しに対応する。Edit／Play／Pause で、その時点の World を表示する。GameWindow はゲームカメラの映像を担当する。 [Editor の UI](../Editor.md) ・ [Edit／Play](../EditorPlayMode.md)

## 表示と描画の流れ

1. `SceneWindow::Draw()` は `ImGui::GetContentRegionAvail()` から、内容領域の幅と高さを正の整数ピクセルで求める。有効な表示領域で `UpdateCamera()` を先に呼び、描画サイズ、表示先の ImGui Viewport ID、更新後のカメラ定数を次フレーム用に保持する。前段の描画で得た SRV があれば `ImGui::Image` を内容領域いっぱいに表示する。
2. 次フレームの描画開始時に、Backend は Editor 経由で前フレームの要求を取得し、Viewport ID から現在の表示先を確認する。タブの非表示や折り畳みで `Draw()` に有効な表示領域がなければ要求を解除する。表示先の HWND が最小化されているときは Scene の描画を省く。別ウィンドウの Scene が表示中なら、メインウィンドウが最小化されていても描画する。
3. Scene 用の描画先を要求サイズに合わせ、Game と共通の `RenderData` と Forward Pass で記録する。Game と Scene の両方が表示されているときは、各ビューのカメラ定数と描画先をバインドして `Record` を個別に呼ぶ。Scene の Color を ImGui から参照できる状態にし、SRV を `SceneWindow` へ戻す。サイズとカメラ操作はこの描画から映像に反映する。 [描画サイクル](../Editor.md#描画サイクル) ・ [描画提出とビューごとの記録](../RenderPass.md#描画提出とビューごとの記録)

## 描画先とリサイズ

`DX12Presentation` は Scene 用の `DX12ViewTarget` を持つ。その Color に直接描画し、`PIXEL_SHADER_RESOURCE` に遷移させて、Editor の shader-visible SRV ヒープにある Scene 専用スロットから参照する。次回の Scene 描画前に `RENDER_TARGET` に戻す。`GraphicsSystem::GetScreenSize()` と `ResizeScreen()` はゲーム描画サイズを扱う。 [ビューの描画先](../RenderPass.md#ビューの描画先) ・ [ゲームの描画サイズと投影](../Editor.md#ゲームの描画サイズと投影)

最初の有効な要求で描画先を作る。寸法が変わったときだけ、メインと切り離し先の UI が旧資源を使い終わるまで Direct Queue を待ち、Scene 用の Color と Depth を作り直す。既存の Scene 用 SRV スロットを更新する。新しい寸法の準備に失敗した場合は、要求した投影と古い描画先の組み合わせを避けるため、そのフレームの Scene 描画を見送る。 [Editor の描画サイクル](../Editor.md#描画サイクル)

## カメラと入力

カメラ姿勢は `SceneWindow` が Editor セッション中に保持する位置と Quaternion の回転で表す。`UpdateCamera()` が現在の姿勢を更新し、View を作る。Projection は固定の縦 FOV・Near・Far を持つ透視投影で、アスペクト比は Scene 用描画サイズの `width / height` を使う。カメラ姿勢は Editor の表示状態として扱い、World の Entity や Scene の保存データから独立した寿命を持つ。Editor の起動時に初期姿勢を設定する。 [カメラ定数と Shader の接続](../RenderPass.md#カメラ定数と-shader-の接続)

Sceneビューは独自の背景を持たず、`GraphicsSystem`が`CameraSubmission`の形で返すゲームカメラから、背景Material（クリアモードを含む）と影の距離・カスケード設定を借りて提出する。Sceneの背景はゲームカメラの設定に従って変わる。Sceneビュー独自の背景設定が必要になったら追加し、その既定値をゲームカメラの設定にして、既存の見た目を変えない。 [ゲームカメラの提出](../Graphics/RenderThread.md#入出力モデルeditor依存の撤去)

| 入力 | 動作 |
| --- | --- |
| 右ボタン＋ドラッグ | 現在位置で視点を回す。水平は World の上軸、垂直はカメラの右軸を使う |
| 中ボタン＋ドラッグ | カメラのローカル X／Y 方向に平行移動する |
| Alt＋右ボタン＋ドラッグ | カメラのローカル Z 方向に前後移動する。Alt が押されている間は右ドラッグの視点回転に優先する |
| 右ボタン＋WASD | カメラのローカル前後左右へ移動する。移動量は Editor のフレーム時間で計算する |
| Shift＋右ボタン＋WASD | Shift を押している間、WASD の移動速度を 10 倍にする |

10 倍の倍率は `SceneWindow` の定数に置く。回転、平行移動、前後のドラッグは、それぞれマウス移動量に対する感度で決める。割り当ては Unity の透視 Scene ビューの操作に合わせる。 [Unity の Scene ビュー操作](https://docs.unity.com/en-us/engine/6000.6/manual/unity-editor/editor-windows-views-reference/using-the-scene-view/scene-view-navigation)

Scene の画像領域内で押し始めた操作を ImGui の入力から取得する。ドラッグ中はカーソルが領域外に出ても継続し、操作ボタンの解放、フォーカス喪失、SceneWindow の非表示で終了する。カメラ操作中は Editor がマウスとキーボードをキャプチャし、Play 中のゲーム側への入力を抑止する。 [Editor の入力キャプチャ](../Editor.md#win32-メッセージ)

## 初版の確認項目

- SceneWindow を縦長と横長にリサイズしても、画像が内容領域に収まり、描画先と投影の比率が一致する。GameWindow の映像は 16:9 を維持する。
- Game と Scene を同時に表示し、Scene カメラを動かしても各映像が自身の視点を使う。Game が非表示のときも、表示中の Scene に World が描画される。Scene の映像は切り離し後も確認できる。
- 右／中／Alt＋右ドラッグがそれぞれの軸に作用する。同じ時間の WASD 操作で Shift を押したときの移動距離が 10 倍になる。枠外へドラッグした後に解放した場合も操作が終了する。
- Play 中に Scene のカメラを操作したとき、ゲーム側の入力でカメラやプレイヤーが動かない。Scene の姿勢変更は Editor の表示にだけ反映される。
- ゲームカメラの背景Materialを差し替えると、GameとSceneの両方の背景が切り替わる。
