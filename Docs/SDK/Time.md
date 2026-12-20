# Time

`HestiaGame::Time` で、ゲームの通常更新・固定更新に使う秒数と時間倍率を扱う。

| 操作 | API | 使い方 |
| --- | --- | --- |
| 通常更新の経過秒数を取得する | `DeltaTime()`、`UnscaledDeltaTime()` | 前者は時間倍率を反映し、後者は実時間を返す。移動量などは速度と `DeltaTime()` を掛けて求める |
| 累積秒数を取得する | `TotalTime()`、`UnscaledTotalTime()` | 通常更新で累積した時間を、倍率適用済みと実時間で取得する |
| 固定更新の刻みを取得する | `FixedDeltaTime()`、`UnscaledFixedDeltaTime()` | `FixedUpdate` の処理で刻みを使う。前者は時間倍率を反映する |
| 時間倍率を取得・変更する | `TimeScale()`、`SetTimeScale(scale)` | `scale` は有限の非負値。`0` はスケール適用済みの時間を進めない |

GameRuntime と同じスレッドで、初期化から終了処理まで利用する。 [Time の公開ヘッダー](../../GameCore/Include/Facade/GameTime.h)
