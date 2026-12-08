# SceneSystemの設計

`SceneSystem` は単一 `ECSWorld` の現在の Scene と保留要求を静的に管理する。読み込み済み・保存済みの Scene は GUID で識別し、ファイルを使うときに AssetDB から現在のパスを引く。Scene の切り替えでは全 Entity を入れ替える。Engine の終了時は GameRuntime を破棄してから Scene の状態をリセットする。

[Sceneの保存・読み込み](Serialize/SceneSerialization.md) ・ [ECSの設計](ECS.md) ・ [Scriptの設計](GameRuntime/Script.md)

## GUID とパスの要求

| 操作・状態 | 契約 |
| --- | --- |
| `currentSceneGuid` | 最後に復元が完了した Scene の GUID。初回の復元までは空とする。 |
| `lastSavedSceneGuid` | 最後に保存が成功した Scene の GUID。新規保存では AssetDB へ登録した GUID を保持する。 |
| `SaveScene(path)` | 指定された保存先を保留し、フレーム末尾に書き出す。パス省略時は現在の Scene、直近に保存した Scene、自動命名の順に選ぶ。現在または直近の Scene に保存する場合は、実行時にその GUID からパスを引く。 |
| `LoadScene(path)` | `.scene` の Asset ルート相対パスを一時的な切り替え要求として保留する。処理前に複数回呼ばれた場合は最後の要求を使う。 |

保存とロードはそれぞれの処理を始める時点で保留要求を取り出す。ロード要求があれば、同じ GUID の Scene を開く場合もファイルを読み直して World を再構築する。改名・移動で AssetDB のパスが変わった場合、現在の Scene の表示と次回の上書き保存は新しいパスを使う。改名・移動自体は World の再構築を伴わない。 [Asset Browser の改名・移動](Editor/AssetBrowser.md#フォルダ作成改名移動)

Editor の `File > Save` は現在の Scene の GUID が指す先に Scene を保存し、未保存の Material も書き出す。Scene の保存先が未設定なら保存ダイアログを開く。 [Editor の未保存管理](Editor.md#未保存の変更と保存)

`File > Save Scene As…` と `Ctrl+Shift+S` は保存ダイアログを開き、選択した `.scene` の Asset ルート相対パスで Scene の書き出しを予約する。書き出しに成功したら Editor が未保存 Asset を保存する。ダイアログをキャンセルした場合は要求を残さない。別名保存後も現在の GUID はロード済みの Scene を指し、別ファイルへ書き出した場合は現在の Scene の未保存状態を保持する。 [Editor の保存とショートカット](Editor.md#未保存の変更と保存)

File メニューの登録とダイアログは Editor が担当する。Engine はフレーム末尾に保存・復元の予約を処理する。 [Editor の File メニュー](../../Engine/Source/Editor/Editor.cpp)

Pause 中は `File/SaveSceneAs...` で実行中の World を書き出せる。保存先に登録済み Scene がある場合は、Play 開始前に保持した編集 Scene の GUID と照合して上書きを防ぐ。フレーム末尾で Script と ECS の変更を確定した後、Stop や Scene の切り替えを処理する前に書き出す。Stop の復元先は Play 開始前の編集 Scene の GUID から解決する。

`File/OpenScene...` は読み込みダイアログで選んだ `.scene` の Asset ルート相対パスを保持し、未保存の確認が済んだら `LoadScene` に渡す。現在の Scene はフレーム末尾の復元が成功した時点で更新する。 [Scene を開く前の確認](Editor.md#未保存の変更と保存)

## SceneSettings

`SceneSystem` が現在の `SceneSettings` を保持し、保存要求では Entity のスナップショットと一緒に `.scene` に書き出す。Scene の復元が成功した時点で、現在の設定を読み込んだ設定に切り替える。 [Scene の保存スキーマ](Serialize/SceneSerialization.md#scene-settings)

Scene の復元と Editor の編集・Undo／Redo が確定したときに、Sky Material と Sky Texture の GUID を既存の AssetSystem で解決し、それぞれ `GraphicsSystem::SetSkyMaterial(handle)` と `SetSkyTexture(handle)` に渡す。Material の指定が空なら組み込みの `Default_Sky.material` を設定する。Texture の指定が空の場合や、指定された Asset が解決できない場合は無効 Handle を Graphics に渡す。解決できない GUID はログと保存値に残す。 [SkyDome](SkyDome.md)

## Game への公開

Game Script は `HestiaGame::Scene` の3つの操作を使う。`SceneAPI` は対応する `SceneSystem` の静的関数を GameRuntime に渡す。Scene の保存要求は Engine 側で扱う。

| 操作 | 契約 |
| --- | --- |
| `GetCurrentSceneName()` | 現在のパスのファイル名から拡張子を除いた名前を返す。名前が同じ Scene はパスで区別できる。 |
| `GetCurrentScenePath()` | 現在の Scene の GUID を AssetDB で引き、`Assets/` 基準の最新の相対パスを返す。 |
| `LoadScene(path)` | `.scene` の相対パスを検証し、受理できればフレーム末尾の切り替えを予約して `true` を返す。読み込みと復元の結果はフレーム末尾で確定する。 |

現在の名前とパスは初回の復元まで空で、切り替え要求を受理した時点では変化しない。取得した `std::string_view` を AssetDB の更新や Scene の切り替えの後も使う場合はコピーする。

## フレーム末尾での処理

描画後にEngineが次の順に呼ぶ。

1. `GameRuntime::EndFrame()` で破棄対象のScriptを除去し、保留中のScript変更と保存用の逆引き索引を反映する。
2. `ECSSystem::EndFrame()` で構造変更とEntityの破棄を確定する。
3. `SceneSystem::SerializeScene()` は保存要求のフラグを確認する。フラグが立っていれば解除し、確定済みWorldのスナップショットと保存先を `AssetSystem::Save` に渡す。フラグが立っていなければ関数から戻る。 [YAML Asset の保存](AssetSystem.md#yaml-asset-の保存)
4. `SceneSystem::CheckScene()` は `nextScenePath` の有無を確認し、要求があれば切り替える。

## 切り替え

1. `CheckScene()` が対象の `.scene` を読み込み、Sceneの構造とComponentデータを検証する。
2. `GameRuntime::ClearSceneScripts()` が、旧Entityの実体がある間にScriptの `OnDestroy` を呼ぶ。Script実体と `EntityHandle → Storageインデックス列` を空にし、型の登録とGUID索引を保持する。この終了処理の間は旧SceneへのEntity生成とScript追加を受け付けない。
3. `ECSSystem::ClearSceneEntities()` が全EntityとComponentの実体を破棄する。旧Handleを無効にするため、使用中だったSlotの世代を進める。ComponentとProcessの登録を保持したWorldを、新Sceneの展開に使う。
4. 全ルートを展開し、親子関係と Active 設定を整えてから Script を復元する。保存値を反映してから Script の追加を確定し、モードに応じて開始コールバックを呼ぶ。`currentSceneGuid` を更新し、読み込み用のスナップショットを解放する。 [Script の復元](Serialize/ScriptSerialization.md#scene-の保存と復元) ・ [Edit／Play](EditorPlayMode.md)

全体の破棄は切り替え専用の操作とする。旧Sceneの全Entityが対象で、切り替えをまたいで残るEntityは初版の保存・復元契約に含めない。

`.scene` の読み込みや Entity 展開、登録済み Script の生成・追加の確定に失敗した場合は、Scene のパスと失敗理由をログに出し、通常の Scene 切り替えでは `ApplicationAPI::RequestQuit()` で終了を要求する。未登録の Script と適用できなかったフィールド値は記録して保持し、残りの復元を続ける。 [Missing Script の扱い](Serialize/ScriptSerialization.md#scene-の保存と復元)

Hierarchy の複製・Copy／Paste・削除の Undo では、この保存・復元の処理から、指定した階層の取得と構築を共用する。構築するコマンドは自身が保持する退避データを使い、構築結果は生成した Entity の Handle として返す。 [階層の取得と構築](Editor/Hierarchy.md#階層の取得と構築)

## 起動Scene

初版の起動パスは `Engine::Initialize()` 内に `Assets/` 基準の相対パスとして記述する。Asset・ECSを初期化し、GameRuntimeの生成とScript型の登録を済ませてから、`SceneSystem` で最初のSceneを復元する。起動時は最初の更新前に完了させ、失敗は `Engine::Initialize()` の失敗として返す。[Engineの起動実装](../../Engine/Source/Engine.cpp)

Sandbox の起動用 `Scenes/Startup.scene` は生成役のEntityとScript参照を保持する。`DebugCubeGenerator::OnStart` が組み込みCubeとファイル由来の共有Materialを取得し、立方体を生成する。描画のView・ProjectionはEngineの起動処理で設定する。将来的には起動パスの取得元を `ProjectSettings` に移す。 [起動Scene](../../Sandbox/Assets/Scenes/Startup.scene) ・ [生成Script](../../Sandbox/Assets/Gameplay/DebugCubeGenerator.cpp)

## 初版の確認項目

- 複数ルート、子階層、非ActiveのEntity、GUID付きScriptが保存と復元で一致する。未登録GUIDが混ざっている場合は、当該Scriptのエラーを記録したうえで残りを復元する。
- 新規保存したSceneを同じ起動中に読み込める。現在のSceneと同じパスを指定しても、ファイルを読み直して再構築する。
- 現在の Scene を改名・移動しても GUID を維持する。現在パスの取得では新しいパスを返し、上書き保存も移動先に書き出す。
- 保存を繰り返し要求してもフレーム末尾の書き出しは1回とする。ロードを繰り返し要求した場合は最後に指定されたパスを読み込む。
- 切り替えではScriptの `OnDestroy` が旧Entityの解放より先に呼ばれ、旧Handleが無効になる。保存済みSceneの構造が不正な場合は、エラーを記録して終了処理へ進む。
