# SceneSystemの設計

`SceneSystem` は単一 `ECSWorld` の現在の Scene と保留要求を静的に管理する。読み込み済み・保存済みの Scene は GUID で識別し、ファイルを使うときに AssetDB から現在のパスを引く。Scene の切り替えでは全 Entity を入れ替える。Engine の終了時は GameRuntime を破棄してから Scene の状態をリセットする。

Sceneの切り替えと保存の手順は、`SceneSystem`がSerializeの操作（Entity階層のスナップショットと展開）で組み立てる。ECSは保存形式とScriptを知らない。 [ECSの設計](ECS.md) ・ [Componentのシリアライズ](Serialize/ComponentSerialization.md)

SceneはEntity以外のScene単位の設定を持たない。描画の背景はカメラの背景Material（`Camera`のComponent）で指定する。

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

切り替えは、旧Sceneを消す前に失敗し得る処理をすべて済ませる**準備**と、消した後に検証済みのデータを作るだけの**適用**に分ける。

1. **準備**：`CheckScene()`が対象の`.scene`を読み込み、Sceneの構造を検証する。続けてSerializeの準備が、ECSに触らずにComponent名とフィールドの値をRegistryと照合する（値は`SerializeFieldDescriptor::accepts`で書き込まずに変換できるかだけを判定する）。読み込みか検証に失敗した場合は、Sceneのパスと理由を`Error`で記録して切り替えを取りやめ、現在のSceneと`currentSceneGuid`をそのまま残す。
2. `GameRuntime::ClearSceneScripts()` が、旧Entityの実体がある間にScriptの `OnDestroy` を呼ぶ。Script実体と `EntityHandle → Storageインデックス列` を空にし、型の登録とGUID索引を保持する。この終了処理の間は旧SceneへのEntity生成とScript追加を受け付けない。
3. ECSの全Entityの破棄（`ECSSystem::ClearSceneEntities()`）が全EntityとComponentの実体を破棄する。旧Handleを無効にするため、使用中だったSlotの世代を進める。ComponentとProcessの登録を保持したWorldを、新Sceneの展開に使う。
4. **適用**：Serializeが検証済みのデータから全ルートを展開し、親子関係とActive設定を整えてからScriptを復元する。保存値を反映してからScriptの追加を確定し、モードに応じて開始コールバックを呼ぶ。`currentSceneGuid`を更新し、読み込み用のスナップショットを解放する。 [Scriptの復元](Serialize/ScriptSerialization.md#scene-の保存と復元) ・ [Edit／Play](EditorPlayMode.md)

全体の破棄は切り替え専用の操作とする。旧Sceneの全Entityが対象で、切り替えをまたいで残るEntityは初版の保存・復元契約に含めない。

**失敗の扱い**

- ファイル内容の検証の失敗（YAMLの解析エラー、構造の不正、Registryと合わないComponent名・フィールド・値）は回復する失敗とし、準備の段階で`Error`を記録して現在のSceneを残す。壊れた途中のWorldで前のSceneのファイルを上書きする状態を作らない。
- 適用では、未登録のScript、Scriptの付与の失敗、適用できなかったフィールド値を「付けられなかったScript」として保存データごと記録して保持し、残りの復元を続ける。Scriptの不具合でEditorごと終了させない。 [Missing Scriptの扱い](Serialize/ScriptSerialization.md#scene-の保存と復元)
- 適用の段階に残る失敗はメモリー不足やEngineの不具合だけで、`Fatal`で終了する。
- 性能：準備で増えるのは名前の検索と値の変換可否の判定で、読み込みのときだけ発生する。まず単純な形で作り、実装時に読み込み時間を前後で計測する。差が目立つ場合だけ、準備で解決したComponentのIDと記述子へのポインターを適用へ渡し、名前の検索を1回にする。

**Missing Scriptの照会**

`SceneSystem::GetMissingScriptGuids(entity)`は、Entityにひも付けて保持している未登録のScript GUIDを返す。全構成で公開する汎用APIとし、Inspectorはこれを使って`Missing Script`を知らせる。Inspectorから削除する操作は、必要になったときにEditorの機能として別に決める。

**階層の取得と構築**

Hierarchyの複製・Copy／Paste・削除のUndoでは、この保存・復元の処理から、指定した階層の取得と構築（`CaptureEntityHierarchies`／`InstantiateEntityHierarchies`）を共用する。どちらも全構成で公開する汎用APIとし、`HESTIA_EDITOR`や`HESTIA_TEST`で囲まない。構築するコマンドは自身が保持する退避データを使い、構築結果は生成したEntityのHandleとして返す。 [階層の取得と構築](Editor/Hierarchy.md#階層の取得と構築)

## 起動Scene

初版の起動パスは `Engine::Initialize()` 内に `Assets/` 基準の相対パスとして記述する。Asset・ECSを初期化し、GameRuntimeの生成とScript型の登録を済ませてから、`SceneSystem` で最初のSceneを復元する。起動時は最初の更新前に完了させる。起動Sceneの読み込みの失敗は回復せず、失敗した場所で理由を付けて`Fatal`で終了する（Editorも起動時は同じ）。[Engineの起動実装](../../Engine/Source/Engine.cpp)

Sandbox の起動用 `Scenes/Startup.scene` は生成役のEntityとScript参照を保持する。`DebugCubeGenerator::OnStart` が組み込みCubeとファイル由来の共有Materialを取得し、立方体を生成する。描画のView・ProjectionはEngineの起動処理で設定する。将来的には起動パスの取得元を `ProjectSettings` に移す。 [起動Scene](../../Sandbox/Assets/Scenes/Startup.scene) ・ [生成Script](../../Sandbox/Assets/Gameplay/DebugCubeGenerator.cpp)

## 初版の確認項目

- 複数ルート、子階層、非ActiveのEntity、GUID付きScriptが保存と復元で一致する。未登録GUIDが混ざっている場合は、当該Scriptのエラーを記録したうえで残りを復元する。
- 新規保存したSceneを同じ起動中に読み込める。現在のSceneと同じパスを指定しても、ファイルを読み直して再構築する。
- 現在の Scene を改名・移動しても GUID を維持する。現在パスの取得では新しいパスを返し、上書き保存も移動先に書き出す。
- 保存を繰り返し要求してもフレーム末尾の書き出しは1回とする。ロードを繰り返し要求した場合は最後に指定されたパスを読み込む。
- 切り替えではScriptの `OnDestroy` が旧Entityの解放より先に呼ばれ、旧Handleが無効になる。保存済みSceneの構造やComponentデータが不正な場合は、エラーを記録して現在のSceneと`currentSceneGuid`を残す。
