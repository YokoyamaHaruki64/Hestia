# Profiler

## 目的

`Editor|x64`構成のメインスレッドとレンダースレッドで継続的に時間がかかる区間と一時的なスパイクを見つけ、同じフレーム番号を基準にPerformanceパネルへ並べて比較する。[Editorの設計](Editor.md) ・ [レンダースレッドの設計](Graphics/RenderThread.md)

## 計測区間

単調増加クロックで開始と終了の差を取り、ミリ秒で記録する。メイン律速・レンダー律速・GPU律速を切り分けられるよう、待機時間（Render Wait・GPU Wait）を独立した系列として扱う。

| スレッド | 系列 | 色（sRGB） | 何を計測するか |
| --- | --- | --- | --- |
| メイン | Fixed Update | ピンク `#DA80B1` | `Engine::FixedUpdate`で実行するECSとScript（フレーム内の複数回分は合算） |
| メイン | ECS | 水色 `#56B4E9` | `FrameBegin`、`Update`、`LateUpdate`、`PreRender`のECS処理 |
| メイン | Script | 橙 `#F59E42` | 通常フレームのGameRuntimeの`Update`と`LateUpdate` |
| メイン | Editor UI | 紫 `#B7A0F5` | メインスレッドでのImGui / ImPlot構築、`UpdatePlatformWindows`、`ImDrawData`スナップショット作成 |
| メイン | Render Wait | ティール `#2DD4BF` | `GraphicsSystem::Render()`で2枠満杯（`m_writeIndex == m_readIndex`）によりレンダースレッドの空き枠を待った時間 |
| メイン | Frame End | 黄 `#E8DE68` | Editorコマンド反映、Script・ECS終了処理、Scene保存・切り替え、入力フレーム終了処理 |
| レンダー | Draw CPU | 緑 `#52C88E` | コマンド消化、`Resolve`、`Build`、`Sort`、`Record`、メインCommandList送信 |
| レンダー | Overlay Render | ライム `#A3E635` | レンダースレッドでの`IOverlayHook::RecordMain`と`PostExecute`（切り離しウィンドウ送信・`Present`） |
| レンダー | GPU Wait | 赤 `#FF6B6B` | `DX12Frames::BeginDraw`でフレーム資源を再利用するためにGPU Fence完了を待つ区間 |

## フレームの確定と2スレッド合流

1. **メインスレッド**：Appが固定更新を0回以上実行してから`Engine::FrameExecute`を呼び、固定更新〜フレーム末尾の区間値を加算してフレーム番号を付与し、次回呼び出し時に渡されたFrameTimeを対にして保留する。`HESTIA_PROFILE_SCOPE`は非Editor構成では空マクロとする。
2. **レンダースレッド**：`DX12Backend`内で自スレッドの3区間（Draw CPU・Overlay Render・GPU Wait）をローカル記録し、現在処理中の`FrameSlot`の`RenderTimings`へ対応するフレーム番号と共に書き込む。GraphicsはProfilerへ直接依存しない。
3. **追加ロックなしの合流**：その`FrameSlot`が`GraphicsSystem`のリングバッファ同期によりメインスレッド側へ戻ったタイミングで、メインスレッドが`RenderTimings`を読み取って`Profiler`へ渡す（追加の`mutex`・`atomic`は使わない）。`Profiler`は同一フレーム番号のメイン計測とレンダー計測が揃った記録を直近240フレームの固定長履歴へ公開する。

## 表示

- パネル上部に実効値（FPS・FrameTime、待機込みのフレーム間経過時間）に加え、待機を除いた純粋な処理時間（Main・Render）を数値表示し、VSyncや上限FPS固定中でも負荷とボトルネックを確認できるようにする。
- グラフの横軸はフレーム番号（1フレーム＝1点の直近240フレーム）、縦軸はミリ秒とし、全系列をゼロ基準で重ねて表示する。
- 各系列のチェックボックスは同じ色を使い、非表示中も計測と履歴更新は継続する。
- 一時停止（Pause）ボタンを備え、スパイク発生時にグラフ表示を止めて確認できるようにする（停止中も計測は継続し、再開時に最新履歴を反映する）。

## 成立条件

- 2スレッドの計測が同一フレーム番号で揃い、Render WaitとGPU Waitからメイン律速・レンダー律速・GPU律速を切り分けられること。
- 固定更新の複数回分が合算され、チェックボックス切り替え後もフレーム番号が一致すること。
- Pause操作でグラフの更新を一時停止・再開でき、VSyncやFPS制限中でもMain・Renderの純粋な処理時間を読めること。

個別のECS Process / Script、GPU実行時間、Appのメッセージ処理やFPS制限待ちの個別計測は後続候補とする。
