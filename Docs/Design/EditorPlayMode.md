# Editor の Edit／Play

Editor は Edit で起動する。Edit では `Game.dll` をロードし、Scene の Script を実体としてアタッチする。Inspector から値を読み書きできる。Play に切り替わると、保存した Scene の値で実体を作り直し、Script の開始コールバックを呼んでゲームを実行する。 [Editor](Editor.md) ・ [Script のシリアライズ](Serialize/ScriptSerialization.md)

## 責務の分担

Edit／Playの遷移とGameのビルド管理はEditorモジュール（Editor構成でだけビルドする）が担当する。Engineは`Game.dll`とGameRuntimeのHandleを所有し、Game.dllとSceneの汎用の操作だけを持つ。 [Editorの構成](Editor.md#editorの構成) ・ [Game.dll](GameRuntime/GameDLL.md)

| 担当 | 責務 |
| --- | --- |
| `EditorSession`（Editor） | ツールバーの要求の処理、Edit／Play／Pauseの遷移と確定、Play・Compileの前の保存と復元先のScene GUIDの保持、StopでのSceneの復元、Stepの予約 |
| `GameBuildController`（Editor） | ビルド対象の有無の確認、MSBuildの探索・起動・完了確認、変更がないときにビルドを省略できるかの最新判定、ビルド後の`Game_raw.dll`と`Game.dll`の差分判定 |
| Engine | `Game.dll`のロード・アンロード・差し替え、`SceneSystem`経由のSceneの復元、Editorの確定状態に応じたゲーム更新の実行 |

Engineは次の操作をEditorへ非所有の参照として渡す。渡し方（Engineの参照か関数の組か）は実装時に決める。InspectorのScript欄などが使うGameRuntimeの借用は、ロードとアンロードに合わせてEngineがEditorへ接続・解除する。

| 操作 | 内容 | 失敗時 |
| --- | --- | --- |
| Game.dllの再ロード | Scriptの接続を解除してGameRuntimeを破棄し、`Game.dll`をアンロードする。差し替えを指定された場合は`Game_raw.dll`を`Game.dll`に上書きコピーする（`Game_raw.pdb`があれば`Game.pdb`にコピーする）。その後`Game.dll`をロードしてGameRuntimeを生成する | `Error`を記録して失敗を返す。GameRuntimeのない状態でEditに留まる |
| Sceneの復元 | 指定したGUIDのSceneをAssetDBの現在のパスから読み込み、現在のGameRuntimeでScriptを復元する。Playとして復元する場合は、ゲームの時刻を初期化してから初期のScriptを開始する | `Error`を記録して失敗を返す |

Sceneの保存は`EditorFileActions`が`SceneSystem`の保存経路で行う。Engineの`#if HESTIA_EDITOR`はEditorの生成とフレームの中継に限り、遷移の手順を持たない。

## モードとフレーム処理

Editorが確定した`EditorState`とツールバーからの要求を持つ。Engineは確定状態を読み、ゲーム更新を制御する。パネルの走査、Editorコマンドの反映、ScriptとECSのフレーム末尾処理を終えてから、`EditorSession`が要求を処理する。`EditorSession`が遷移を行わなかったフレームだけ、Engineは通常のScene切り替えを行う。

| 処理 | Edit | Play セッション |
| --- | --- | --- |
| Scene と Script 実体 | 編集用の値を持つ | Play 用の値を持つ |
| ゲームの固定更新、通常更新、Script の開始・終了通知 | 構造変更の確定だけを行う | 再生中は通常のゲーム実行順で呼ぶ。一時停止中はゲーム更新を止める |
| Transform、Camera、Mesh の描画と Editor UI | 描画する | 描画する |
| Inspector／Hierarchy の変更 | 編集中の Scene に反映する | Play 中の World に反映する |
| Material Editor | `Assets` 配下の Material を編集できる | Material の値を閲覧できる |
| Editor の Save と Scene の読み込み | File メニューから操作する | Edit に戻ってから操作する。Pause 中の別名保存は [SceneSystem の契約](SceneSystem.md#guid-とパスの要求)に従う |

ゲーム更新を呼ぶかどうかは Engine のフレーム処理で決める。`HESTIA_EDITOR` では Play の再生中と Step を受けたフレームにゲーム更新を呼ぶ。Development／Shipping は起動直後からゲームを実行する。描画に必要な `PreRender` と World の変更を確定する `EndFrame` は Edit と一時停止中も呼ぶ。ゲームの経過時間と `TimeScale` は Play 開始時に初期化する。 [既存のフレーム処理](../../Engine/Source/Engine.cpp) ・ [既存の ECS Process 登録](../../Engine/Source/ECS/ECSSystem.cpp)

## 操作と入口

Editor はメインウィンドウのクライアント領域上端に ImGui のツールバーを置く。ネイティブの Win32 メニューはタイトルバー下のメニューとして扱い、ImGui のドックスペースはツールバーの下に配置する。

ツールバーの中央に、再生操作のアイコンを三つ並べる。各ボタンの操作名はツールチップに表示する。

| ボタン | 押せる状態 | 押下時に呼ぶ関数 |
| --- | --- | --- |
| `▶` Play | Edit | `RequestAction(EditorState::Play)` |
| `■` Stop | Play／Pause | `RequestAction(EditorState::Edit)` |
| `Ⅱ` Pause | Play | `RequestAction(EditorState::Pause)` |
| `Ⅱ` Resume | Pause | `RequestAction(EditorState::Play)` |
| `▏▶` Step | Pause | `RequestAction(EditorAction::Step)` |
| `Compile` | Edit かつ起動時に Game プロジェクトがある | `RequestAction(EditorAction::Compile)` |

`▶` と `■` は同じ位置で切り替える。一時停止中は `Ⅱ` を押下状態で表示する。`Compile` は再生操作のグループと離して配置する。ビルド中は進行状態を表示し、ボタン入力を止める。GameWindow は自身の内容領域に 16:9 の映像を表示する。 [GameWindow の描画](Editor.md#gamewindow)

```cpp
enum class EditorState { Edit, Play, Pause };
enum class EditorAction { Compile, Step };
using EditorRequest = std::variant<EditorState, EditorAction>;

void Editor::RequestAction(EditorRequest request);
std::optional<EditorRequest> Editor::TakeAction();
EditorState Editor::GetEditorState() const;
void Editor::SetStatus(EditorState state, bool building);
```

全ボタンの入口を `RequestAction` とする。Editor が持つ `std::optional<EditorRequest>` に代入し、同じフレームに複数の操作があれば最後の要求で上書きする。

`EditorSession`はフレーム末尾に`TakeAction()`を呼ぶ。この関数は`std::exchange`で要求を取り出し、Editorの保持欄を`nullopt`に戻す。`nullopt`が返ったフレームは要求の処理を省く。要求があれば`std::get_if<EditorState>`で遷移先を取り出すか、`std::get<EditorAction>`でCompile／Stepを取り出す。

状態の要求は`GetEditorState()`が返す確定状態と比較し、差分に応じて処理する。`SetStatus`は`EditorSession`が状態遷移を確定したときと、`GameBuildController`がビルドを開始・終了したときに呼ぶ。ツールバーはその状態を使って描画する。

| 遷移 | 処理 |
| --- | --- |
| `Edit` → `Play` | Editorの`Save`、開発環境でのビルド（変更がなければ省略する）、DLLの読み直しとScene復元を行う。完了時に`Play`を確定する |
| `Play` ↔ `Pause` | 現在の Play セッションを保持したまま、次のフレームから更新の有無を切り替える |
| `Play`／`Pause` → `Edit` | Stop で Scene を復元し、成功時に `Edit` を確定する |

現在と同じ状態への要求はその場で消費する。Compile／Step の要求は、現在の状態で受け付ける操作としてそれぞれ処理する。

一時停止中は現在の Play セッションを保持し、ゲーム時刻を止める。再開時は同じセッションの更新を続ける。

## Compile と Play の共通処理

1. 編集を反映する。`EditorSession`が、PlayではFileメニューと同じ`Save`でSceneと未保存のMaterialを書き出し、Compileでは現在のSceneを保存する。保存先が未決なら既存の保存ダイアログで指定する。要求したファイルの保存成功をビルド開始の条件とし、復元先として保存したSceneのGUIDを保持する。キャンセルや書き出し失敗時はEditに留まる。 [Editorの保存](Editor.md#未保存の変更と保存)
2. `GameBuildController`がGameプロジェクトを`Editor|x64`で増分ビルドする。Playで変更がないと判定できた場合はMSBuildを起動しない（[変更がないときのビルド省略](#変更がないときのビルド省略)）。Editorはビルド中も描画し、ビルドプロセスが終了したかを毎フレーム待たずに確認する。ビルド結果を待つ間はSceneの編集・保存・読み込みとCompile／Playの操作を止める。
3. ビルド成功後、[Game.dll の差し替え](#gamedll-の差し替え)の手順で DLL を読み直す。
4. Compile では保存した `.scene` を Edit として、Play では Play として復元する。

ビルド対象は、Engineから受け取ったゲームリポジトリルートを使って`GameRepositoryRoot/Game/Game.vcxproj`と決める。SandboxのGameプロジェクトもこの配置に揃える。ビルドは既存のMSBuildとGameCodeGeneratorの経路を使い、ログは`GameRepositoryRoot/Build/EditorGameBuild.log`に書く。 [SDKのビルド構成](SDK/Specification.md#sdk-参照とビルド) ・ [既存のビルド経路](GameRuntime/CppScript.md#ビルド時のデータフロー)

`GameBuildController`は起動時にビルド対象が通常ファイルとして存在するかを確認する。ファイルが存在しない配布環境では`Compile`を無効化し、`EditorSession`もCompile要求を受け付けない。Playは通常と同じ保存を行い、ビルドの確認と`Game_raw.dll`の差し替えを省いて、同梱された`Game.dll`をアンロード・再ロードする。これによりDLLのstatic状態を初期化してから保存済みのSceneを復元する。ロードや復元に失敗した場合はログとツールバーに失敗を表示し、Editに留まる。

ビルドの起動失敗、ビルドの失敗、DLLの比較・コピー・ロードの失敗、Sceneの復元の失敗からは回復する。`Error`を記録し、ツールバーに失敗を表示してEditに留まる。Editorは終了しない。一方、起動時の`Game.dll`のロード失敗、関数テーブルの不備、起動Sceneの読み込み失敗は、Editorでも回復せず`Fatal`で終了する。

### 変更がないときのビルド省略

変更がなくてもPlayのたびにMSBuildが走ると操作を大きく妨げるため、前回のビルドから入力が変わっていない場合はPlayでのMSBuildの起動を省く。

1. **記録の作成**。Editor構成のGameプロジェクトのビルドが成功した後、MSBuildのターゲットが`GameCodeGenerator --record-build <dll> <input-list> <tracking-directory> <generated-directory>`を実行する。GameCodeGeneratorは、入力一覧（プロジェクト、props／targets、C++ ソース、Scriptと`.meta`、生成ツール）と、MSBuildの追跡ログ（`CL.read.1.tlog`・`link.read.1.tlog`）からコンパイラとリンカが実際に読んだファイルを集め、それぞれの時刻とサイズをDLLの隣の記録ファイルに書く。ビルド中に入力が更新された場合は記録しない。記録の作成に失敗してもビルドは失敗にしない。
2. **照合**。Playの要求時に、`GameBuildController`が`GameCodeGenerator --check-build <Game_raw.dll>`を別プロセスで起動し、最大250 ms待つ。プロセスが時間内に終了コード`0`（記録したDLLと全入力の時刻・サイズが一致）を返したときだけ最新とみなす。
3. **省略**。最新ならMSBuildを起動せず、[Game.dllの差し替え](#gamedll-の差し替え)へ進む。起動の失敗、タイムアウト、`0`以外の終了コードはすべて最新でないとみなし、通常どおりビルドする。

- 省略するのはPlayだけとする。Compileは明示的な再ビルドの操作として、常にMSBuildを起動する。
- 記録の形式を読み書きするのはGameCodeGeneratorだけとする。`GameBuildController`は終了コードだけを使う。
- 照合はコンパイラが読んだヘッダーまで含めて数百件以上のファイル時刻を調べるため、Editorのフレームを処理するスレッドで直接行うと待ち時間に上限がなくなる。そのため別プロセスで照合し、250 msで打ち切る。
- 追跡ログはMSBuildの非公開の形式で、形式の変更に備えた互換処理は持たない。形式が変わった場合は記録の作成に失敗し、照合が最新と判定しないため、常にビルドする側に倒れる。

## Game.dll の差し替え

Editor 構成の Game プロジェクトは、出力先に `Game_raw.dll` を生成する。初回起動用の `Game.dll` は、Editor を起動する前に `Game_raw.dll` から用意する。Engine は起動時も再ロード時も、出力先の `Game.dll` を読み込む。 [既存の DLL 接続](../../Engine/Source/Engine.cpp)

Compile／Playのビルド成功後（Playでビルドを省略した場合を含む）は、次の順で処理する。

1. `GameBuildController`が`Game_raw.dll`と`Game.dll`の内容を比較して差分を判定する。比較に失敗した場合は、使用中のDLLをアンロードせずにEditに留まる。
2. `EditorSession`がEngineにGame.dllの再ロードを要求する。Engineは既存の`UnloadGame`でScriptの接続を解除し、Runtimeと実体を破棄してDLLをアンロードする。
3. 差分がある場合、Engineは`Game_raw.dll`を`Game.dll`に上書きコピーする。
4. Engineは既存の`LoadGame`で`Game.dll`をロードし、Runtimeを生成する。

保存、ビルド、コピー、ロードに失敗した場合は、`Error`を記録してツールバーに失敗を表示し、Editに留まる。Sceneの復元とPlayの開始はロード成功後に行う。DLL内のC++ のstatic変数はDLLのロード期間を寿命とする。

## Script の開始と停止

Scene の復元は全 Entity を展開し、`AttachSceneScript` で Script を既定構築して追加を予約する。`WriteScriptField` で保存値を適用してから、`FlushScripts` で全 Script の追加を確定する。型が消えた Script や適用できない値はシリアライズ側の規則に従って保持する。 [復元と Missing Script](Serialize/ScriptSerialization.md#scene-の保存と復元)

`GameRuntimeAPI::FlushScripts(runtime, startScripts)` は Scene の Script を開始するかを受け取る。Edit の起動・再読み込み・Compile 後・Stop 後は追加の確定まで行う。Play の開始、Play 中に Game が要求した Scene 切り替え、Development／Shipping の Scene 復元では、追加確定と全保存値の適用を済ませてから初期の Script を開始する。Edit から Play に入るときは、開始コールバックの前にゲームの時刻を初期化する。

### Stop

Stop は `Play` と `Pause` で受け付ける。フレーム末尾で、編集コマンドと Script／ECS の `EndFrame` を反映してから処理する。Play 開始前に保持した編集 Scene の GUID を AssetDB で引き、その時点のパスから復元する。同じフレームにゲームが Scene 切り替えを予約した場合も、編集 Scene の復元を優先する。 [Scene の GUID とパス](SceneSystem.md#guid-とパスの要求)

既存のScene切り替えで、Playを開始したScriptの`OnDestroy`を旧Entityの解放前に呼ぶ。`EditorSession`はEngineのSceneの復元を使い、現在のGameRuntimeと型登録で保存済みの`.scene`をEditとして復元する。復元成功時に`EditorSession`が`Edit`を確定する。

Scene の復元では、Component と Process の登録を保持した同じ `ECSWorld` 上で Entity を再生成する。`EntityHandle` が変わるため、選択と Undo／Redo 履歴をリセットする。 [Scene の切り替え](SceneSystem.md#切り替え)

## Step

Stepは`Pause`で受け付ける。`EditorSession`は要求をフレーム末尾で一回分だけ予約し、Engineは予約を読んで次のAppフレームにゲーム更新を通す。そのAppフレームでは既存の固定更新スケジューリングに従って`FixedUpdate`を呼び、通常更新は`FrameExecute`で一回行う。通常更新を終えた時点で予約を消費する。 [Appのフレームループ](../../Application/Source/Application.cpp)

状態は `Pause` のままで、ゲーム時刻は Step を実行したフレームだけ進む。描画と Editor UI は通常どおり更新する。
