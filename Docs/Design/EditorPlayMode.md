# Editor の Edit／Play

Editor は Edit で起動する。Edit では `Game.dll` をロードし、Scene の Script を実体としてアタッチする。Inspector から値を読み書きできる。Play に切り替わると、保存した Scene の値で実体を作り直し、Script の開始コールバックを呼んでゲームを実行する。 [Editor](Editor.md) ・ [Script のシリアライズ](Serialize/ScriptSerialization.md)

## モードとフレーム処理

Editor が確定した `EditorState` とツールバーからの要求を持つ。Engine は確定状態を読み、ゲーム更新を制御する。パネルの走査、Editor コマンドの反映、Script と ECS のフレーム末尾処理を終えてから要求を処理する。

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

Engine はフレーム末尾に `TakeAction()` を呼ぶ。この関数は `std::exchange` で要求を取り出し、Editor の保持欄を `nullopt` に戻す。`nullopt` が返ったフレームは要求の処理を省く。要求があれば `std::get_if<EditorState>` で遷移先を取り出すか、`std::get<EditorAction>` で Compile／Step を取り出す。

状態の要求は `GetEditorState()` が返す確定状態と比較し、差分に応じて処理する。`SetStatus` は Engine が状態遷移を確定したときと、ビルドを開始・終了したときに呼ぶ。ツールバーはその状態を使って描画する。

| 遷移 | 処理 |
| --- | --- |
| `Edit` → `Play` | Editor の `Save`、開発環境でのビルド、DLL の読み直しと Scene 復元を行う。完了時に `Play` を確定する |
| `Play` ↔ `Pause` | 現在の Play セッションを保持したまま、次のフレームから更新の有無を切り替える |
| `Play`／`Pause` → `Edit` | Stop で Scene を復元し、成功時に `Edit` を確定する |

現在と同じ状態への要求はその場で消費する。Compile／Step の要求は、現在の状態で受け付ける操作としてそれぞれ処理する。

一時停止中は現在の Play セッションを保持し、ゲーム時刻を止める。再開時は同じセッションの更新を続ける。

## Compile と Play の共通処理

1. 編集を反映する。Play は File メニューと同じ `Save` で Scene と未保存の Material を書き出す。Compile は現在の Scene を保存する。保存先が未決なら既存の保存ダイアログで指定する。要求したファイルの保存成功をビルド開始の条件とし、復元先として保存した Scene の GUID を保持する。キャンセルや書き出し失敗時は Edit に留まる。 [Editor の保存](Editor.md#未保存の変更と保存)
2. Game プロジェクトを `Editor|x64` で増分ビルドする。Editor はビルド中も描画し、ビルド結果を待つ間は Scene の編集・保存・読み込みと Compile／Play の操作を止める。
3. ビルド成功後、[Game.dll の差し替え](#gamedll-の差し替え)の手順で DLL を読み直す。
4. Compile では保存した `.scene` を Edit として、Play では Play として復元する。

ビルド対象は、Engine が保持するゲームリポジトリルートを使って `GameRepositoryRoot/Game/Game.vcxproj` と決める。Sandbox の Game プロジェクトもこの配置に揃える。ビルドは既存の MSBuild と GameCodeGenerator の経路を使う。 [SDK のビルド構成](SDK/Specification.md#sdk-参照とビルド) ・ [既存のビルド経路](GameRuntime/CppScript.md#ビルド時のデータフロー)

Engine は起動時にビルド対象が通常ファイルとして存在するかを確認し、その結果を Editor に渡す。ファイルが存在しない配布環境では `Compile` を無効化し、Engine も Compile 要求を受け付けない。Play は通常と同じ保存を行い、ビルドの確認と `Game_raw.dll` の差し替えを省いて、同梱された `Game.dll` をアンロード・再ロードする。これにより DLL の static 状態を初期化してから保存済みの Scene を復元する。ロードや復元に失敗した場合はログとツールバーに失敗を表示し、Edit に留まる。

## Game.dll の差し替え

Editor 構成の Game プロジェクトは、出力先に `Game_raw.dll` を生成する。初回起動用の `Game.dll` は、Editor を起動する前に `Game_raw.dll` から用意する。Engine は起動時も再ロード時も、出力先の `Game.dll` を読み込む。 [既存の DLL 接続](../../Engine/Source/Engine.cpp)

Compile／Play のビルド成功後は、次の順で処理する。

1. `Game_raw.dll` と `Game.dll` の内容を比較して差分を判定する。
2. 既存の `UnloadGame` で Script の接続を解除し、Runtime と実体を破棄して DLL をアンロードする。
3. 差分がある場合は `Game_raw.dll` を `Game.dll` に上書きコピーする。
4. 既存の `LoadGame` で `Game.dll` をロードし、Runtime を生成する。

保存、ビルド、コピー、ロードに失敗した場合は、エラーを報告する。Scene の復元と Play の開始はロード成功後に行う。DLL 内の C++ の static 変数は DLL のロード期間を寿命とする。

## Script の開始と停止

Scene の復元は全 Entity を展開し、`AttachSceneScript` で Script を既定構築して追加を予約する。`WriteScriptField` で保存値を適用してから、`FlushScripts` で全 Script の追加を確定する。型が消えた Script や適用できない値はシリアライズ側の規則に従って保持する。 [復元と Missing Script](Serialize/ScriptSerialization.md#scene-の保存と復元)

`GameRuntimeAPI::FlushScripts(runtime, startScripts)` は Scene の Script を開始するかを受け取る。Edit の起動・再読み込み・Compile 後・Stop 後は追加の確定まで行う。Play の開始、Play 中に Game が要求した Scene 切り替え、Development／Shipping の Scene 復元では、追加確定と全保存値の適用を済ませてから初期の Script を開始する。Edit から Play に入るときは、開始コールバックの前にゲームの時刻を初期化する。

### Stop

Stop は `Play` と `Pause` で受け付ける。フレーム末尾で、編集コマンドと Script／ECS の `EndFrame` を反映してから処理する。Play 開始前に保持した編集 Scene の GUID を AssetDB で引き、その時点のパスから復元する。同じフレームにゲームが Scene 切り替えを予約した場合も、編集 Scene の復元を優先する。 [Scene の GUID とパス](SceneSystem.md#guid-とパスの要求)

既存の Scene 切り替えで、Play を開始した Script の `OnDestroy` を旧 Entity の解放前に呼ぶ。現在の GameRuntime と型登録を使って保存済みの `.scene` を Edit として復元し、復元成功時に Engine のモードを `Edit` にする。

Scene の復元では、Component と Process の登録を保持した同じ `ECSWorld` 上で Entity を再生成する。`EntityHandle` が変わるため、選択と Undo／Redo 履歴をリセットする。 [Scene の切り替え](SceneSystem.md#切り替え)

## Step

Step は `Pause` で受け付ける。Engine は要求をフレーム末尾で一回分だけ予約し、次の App フレームにゲーム更新を通す。その App フレームでは既存の固定更新スケジューリングに従って `FixedUpdate` を呼び、通常更新は `FrameExecute` で一回行う。通常更新を終えた時点で予約を消費する。 [App のフレームループ](../../Application/Source/Application.cpp)

状態は `Pause` のままで、ゲーム時刻は Step を実行したフレームだけ進む。描画と Editor UI は通常どおり更新する。
