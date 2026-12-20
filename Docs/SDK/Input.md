# Input

`HestiaGame::Input` は、現在の押下状態と、フレーム中の押し始め・離し始めを取得する。押している間に続ける操作は `Hold`、押したフレームで反応する操作は `Down` を使う。

| 操作 | API | 使い方 |
| --- | --- | --- |
| キーボードの押下状態・遷移 | `KeyHold(key)`、`KeyDown(key)`、`KeyRelease(key)` | `Key::W`、`Key::Escape` などを指定する |
| マウスボタンの押下状態・遷移 | `MouseHold(button)`、`MouseDown(button)`、`MouseRelease(button)` | `MouseButton` のボタンを指定する |
| カーソルの位置・移動量 | `MousePosition()`、`DeltaPosition()` | 位置はクライアント左上を原点とするピクセル座標。移動量はフレーム内に積算した Raw Input のカウントで、右・下が正 |
| スクロール量 | `DeltaScroll()` | 水平は右、垂直は奥が正。1 目盛りが `1.0` |
| カーソルの移動範囲 | `SetCursorLockMode(mode)`、`GetCursorLockMode()` | `None` で解除、`Confined` でクライアント内、`Locked` でクライアント中央に固定 |
| カーソルの表示 | `SetCursorVisible(visible)`、`GetCursorVisible()` | `Locked` 中は非表示。表示の設定値は保持され、ロック解除後に反映される |

カーソルを固定する Script は、無効化や破棄の際に自分が設定した固定を解除する。各操作は GameRuntime と同じスレッドで行う。 [Input の公開ヘッダー](../../GameCore/Include/Facade/GameInput.h) ・ [入力とカーソルの詳細](../Design/InputSystem.md)
