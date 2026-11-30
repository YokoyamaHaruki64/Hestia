# Editor の UI 基盤

## 対象と依存

`Editor|x64` で Dear ImGui `v1.93.1-docking` と ImPlot `v1.1` を使う。公式 Win32／Direct3D 12 バックエンドも同じ ImGui タグから取り込む。ヘッダーは `ThirdParty/Include/`、実装は `ThirdParty/Source/` に置き、Engine.dll でソースからビルドする。Development、Shipping、Test のビルド対象からは外す。Game.dll は既存の SDK 境界を使う。 [外部依存の配置](../../ThirdParty/README.md)

初回はメインウィンドウのドックスペースと、直近のフレーム時間を表示する Performance ウィンドウを提供する。パネルはメインウィンドウ内のドックやフロートに加えて、外部のネイティブウィンドウに切り離し、再ドックできる。既存の Win32 メニューは引き続き Scene 操作を担当する。編集用パネル、レイアウトの永続化、ゲーム入力の抑止規則は後続の設計とする。 [公式 Docking ガイド](https://github.com/ocornut/imgui/wiki/Docking)

## 初期化と所有

1. App がメインの HWND を作り、既存の Engine API から Engine を初期化する。
2. Engine が `Editor` を所有する。Performance を含む各パネルの状態と表示は Editor が管理する。今後パネルを追加する場合も、Editor がパネルを所有する。
3. Engine は Editor を GraphicsSystem に渡す。DX12Backend は Device、Direct Queue、描画ターゲット、フレーム資源を揃えた後で Editor の初期化を呼び、描画と終了処理の間だけ借用する。Editor は ImGui／ImPlot のコンテキストと UI 用の shader-visible SRV ヒープを所有する。Win32 バックエンドにはメイン HWND、DX12 バックエンドには Device、Direct Queue、色ターゲット形式、同時フレーム数と SRV の確保・返却を渡す。
4. ImGui の `DockingEnable` と `ViewportsEnable` を有効にする。初期化に失敗した場合は確保済みの UI 資源を解放し、DX12Backend の初期化を失敗させる。

## Win32 メッセージ

メインウィンドウのメッセージは `Application::WindowProc` → `Engine::ProcessMessage` → `Editor::ProcessMessage` の順に渡す。Editor は Win32 バックエンドの処理結果を返す。バックエンドが処理済みであれば Engine はその結果を App に返し、それ以外は既存の入力処理を続ける。切り離し先の HWND とそのメッセージは公式バックエンドが管理し、App の既存メッセージループで配送する。

## 描画サイクル

1. `GraphicsSystem::Render` は従来どおりフレームを開始し、`DX12Backend::Draw` で Scene を記録する。
2. `DX12Frames::EndDraw` で Scene の記録後、BackBuffer へのコピー前に `Editor::Render` を呼ぶ。Editor は DX12／Win32 の `NewFrame` と `ImGui::NewFrame` を呼び、ドックスペースと Performance ウィンドウを構築する。グラフは Profiler が公開したフレーム履歴を参照する。`ImGui::Render` 後に UI 用ヒープをバインドし、Scene の色ターゲットへ UI を重ねる。
3. 既存の BackBuffer コピーを記録し、主コマンドリストを同じ Direct Queue に送信する。その直後に `UpdatePlatformWindows` と `RenderPlatformWindowsDefault` を呼んで切り離したウィンドウを更新・描画する。続く既存のフレームフェンスは両方の描画送信より後に Signal し、メインウィンドウを Present する。 [公式 Win32／DX12 サンプル](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)

## 終了

DX12Backend は新規描画を止め、Direct Queue の処理完了を待ってから `Editor::Finalize` を呼ぶ。Editor は切り離しウィンドウの破棄を含む DX12 バックエンドの終了処理を呼び、Win32 バックエンド、ImPlot／ImGui コンテキスト、UI 用 SRV ヒープをこの順に解放する。その後で DX12Backend が借用を終了して既存のフレーム資源や Device を解放し、App がメイン HWND を破棄する。

Performance パネルを使った CPU 計測の追加設計は [Profiler](Profiler.md) に定める。
