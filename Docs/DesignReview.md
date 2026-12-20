# 設計レビュー（Stage 2相談用メモ）

## この文書の位置づけ

- Hestia全体リファクタのStage 1（設計方針を変えない破壊的リファクタ）で見つけた、設計方針を変えないと解決できない問題を記録する。
- 正本ではない。Stage 2の設計相談で採用した内容は`Docs/Design/`の正本へ反映し、この文書の該当項目は「反映済み」として正本へのリンクに置き換える。
- [未決事項](OpenDecisions.md)は仕様として未決の事項を扱う。この文書は現行コードと設計書の乖離・過剰設計・将来の破綻要因を扱い、未決事項に触れる項目はその行を明示する。
- 調査基準は2026-12-19のブランチ`refactor/architecture`（コミット`0ee1c61`）。行数は調査時点の総行数で、Stage 1の進行に合わせて更新する。
- 末尾の[保留中のテストRed台帳](#保留中のテストred台帳)はStage 3でまとめて解消するテストの一覧とする。

## 既存計画・段階導入との整理

次の事項は意図した段階導入または計画済みの作業であり、Stage 1の削除・統合対象にしない。

| 計画 | 状態 | Stage 1での扱い |
| --- | --- | --- |
| [WorldBoundsとTransformVersionのECS移行](../.agents/handoff/WorldBoundsECS.md) | 未着手（全項目未完了） | `RenderWorld`のAABB算出と`BoundsSoA`は触らない |
| [Bindless移行](../.agents/handoff/BindlessPhase2.md) | 実装済み、設計書同期と最終確認が残る | Descriptor構成の変更はDR-07で扱う |
| [InstancedStruct](../.agents/handoff/InstancedStruct.md) | 実装済み、設計書同期と実機確認が残る | `InstancePropertyBlock`の公開APIは変更しない |
| [RenderWorld Phase 3](../.agents/handoff/RenderWorldPhase3.md) | 実装済み、設計書同期と実機確認が残る | `RenderWorld`内部契約はDR-08で扱う |
| [Render Thread Phase 1](../.agents/handoff/RenderThreadPhase1.md) | 完了 | 旧`DX12Backend::BeginDraw`／`Draw`／`EndDraw`は移行残骸としてStage 1で削除する |
| [Profiler刷新](../.agents/handoff/RefactorProfiler.md)・[Phase 2](../.agents/handoff/ProfilerPhase2.md) | 実装済み | 自作グラフ採用は確定済み。構造はDR-14で扱う |
| 個別アンロード・Descriptor再利用 | [DesignPrinciples](DesignPrinciples.md#asset)で将来導入と明記 | 生ポインタ運用は現行方針どおり。DR-07で導入条件を整理する |
| GameからApplicationへの操作 | [未決事項](OpenDecisions.md)に記載 | `ApplicationAPI`のFPS関連APIは未使用でも削除しない |
| GameからのMaterial操作 | [未決事項](OpenDecisions.md)のAssetの拡張 | `Material`の型別Set／Getは未使用でも削除しない（DR-21） |

## 一覧

優先度は、拡張・保守を妨げる度合いと、他項目の前提になる度合いで決める。

| ID | 領域 | 優先度 | 現行コード上の影響 | Stage 1で保留する理由 |
| --- | --- | --- | --- | --- |
| [DR-01](#dr-01下位systemへのeditor依存) | Editor／ECS／Graphics／Transform／UI／Engine | 高 | Process・ECS・Input・Scene・MaterialにEditor固有の型と分岐が入り、Test構成の特例も増やしている | 責務境界とInspectorの設計契約の変更を伴う |
| [DR-02](#dr-02-s_instanceとstatic窓口) | 全System・GameCore | 高 | static窓口とnull確認が散在し、テストの独立性も損なう | `s_instance`の方針変更に当たる |
| [DR-03](#dr-03-ecssystem--ecsworldの責務過多) | ECS | 高 | `ECSSystem.cpp` 835行にPrefab展開・Static階層・Editor履歴・UIが同居 | モジュール境界の変更に当たる |
| [DR-04](#dr-04-engineホストとgamedllビルド管理) | Engine／Tools | 中 | `Engine.cpp` 970行の約4割がEditorとGame.dllビルド管理 | Engineホスト構造の分離に当たる |
| [DR-05](#dr-05-assetsystemのstdtupleとloader構成) | Asset | 中 | 型追加のたびにtuple・明示的インスタンス化・if constexpr連鎖を修正する | `AssetSystem`構造の変更に当たる |
| [DR-06](#dr-06-cpugpu同期境界とアップロード経路) | Asset／Graphics | 中 | AssetがGraphicsを直接呼び、Materialのdirtyがプロセス全体のstatic | CPU／GPU同期境界の設計変更に当たる |
| [DR-07](#dr-07生ポインタキーとdescriptor回収) | Graphics／Asset | 中 | 削除経路がなく、Descriptorは積み増しのみ | Handle化と遅延破棄の新規導入に当たる |
| [DR-08](#dr-08-graphics内部構造) | Graphics | 中 | d3d12がEngine全体へ露出し、`DX12Backend`が計算・Pass直結・統計を抱える | `RenderWorld`・提出契約の刷新に当たる |
| [DR-09](#dr-09例外とエラー通知の方針) | 全体 | 中 | try／catchの契約が層ごとに異なり、レンダースレッドからMessageBoxを出す | 例外方針の全層変更に当たる |
| [DR-10](#dr-10境界apiテーブルの作り方) | API／GameCore／Tools | 中 | APIテーブルの作り方が7通りあり、Engine側の初期化フラグも増える | DLL境界APIの構成変更に当たる |
| [DR-11](#dr-11-editor本体とinspectorの構造) | Editor | 中 | `Editor.cpp` 1260行の神クラス、値編集ウィジェットの3系統並立 | Inspector設計契約の変更を伴い、DR-01と一体 |
| [DR-12](#dr-12-mathのsimd非simd構成とsdk提供範囲) | Utility／SDK | 中 | 本番未使用の公開型が約1,700行 | SDKの外部契約に当たる |
| [DR-13](#dr-13-include方針) | 全体 | 中 | `AGENTS.md`と`CodingStandard.md`の記述が食い違う | include方針は未決と明記されている |
| [DR-14](#dr-14-profilerの構造) | Profiler | 低 | インターフェースでない基底、データで表せる派生7クラス | Profilerの設計変更に当たる |
| [DR-15](#dr-15-serializeのモジュール構成) | Serialize／Asset／Scene | 低 | コンパイル時合成と実行時ディスクリプタの二重構造、モジュール間の循環的依存 | モジュール境界の変更に当たる |
| [DR-16](#dr-16-materialshaderparser) | Asset | 低 | 1180行の手書きパーサとHLSLのトークン書き換え | ファイル形式の契約に触れる |
| [DR-17](#dr-17-script向けヘッダーと境界型の置き場所) | GameCore／Application | 中 | ヘッダーのグローバル`using namespace`に全Scriptが依存 | SDK契約に当たる |
| [DR-18](#dr-18-logキューの構成と待機) | Log | 高 | Logスレッドが待機なしで回る可能性がある | 修正は挙動変更で、キュー構成の見直しと一体 |
| [DR-19](#dr-19テスト基盤) | Test | 中 | Test構成でEditorコマンドをビルドし、クラッシュ時の件数を誤報告する | テスト構成の変更はStage 3と一体 |
| [DR-20](#dr-20設計書の陳腐化と矛盾) | Docs | 低 | 撤去済みの仕組みを前提にした記述や記載漏れ | Docs更新は相談のうえ行う |
| [DR-21](#dr-21設計書に契約がある本番未使用api) | Asset／Graphics | 低 | 型別APIが約340行あり、テストだけが使う | 設計書の契約と未決事項に触れる |

## 各論

### DR-01下位SystemへのEditor依存

**現状と根拠**

- Graphics：`Camera`・`DirectionalLight`・`MeshRenderer`の.h／.cppが`HESTIA_EDITOR`で`Editor/InspectorBuilder.h`をincludeし、Inspector実装を合計約100行持つ。
- Transform・UI：`TransformProcess.cpp`が`DrawScale`／`BuildInspector`（約70行）、`UIProcess`が同様のInspector実装を持つ。
- ECS：`ECSSystem.h`の`EditorProcess`・`GetEditorProcesses`・`GetLiveEntitySlot`、`ECSWorld`の`Remove／RestoreEditorComponents`、`ComponentRegistry.h`のコピー情報、`Archetype.h`の`m_matchingProcesses`。
- Scene：`SceneSystem`の`GetMissingScriptGuids`・`Capture／InstantiateEntityHierarchies`。
- Input：`InputSystem::SetEditorCapture`。
- Asset：`Material`が`MaterialEditor`と`Set*Cmd`をfriendにする。
- GraphicsのEditor専用口：`GraphicsSystem::SetAutoSubmitGameCamera`、`GetGameCamera`／`GetGameClearMode`／`GetGameCameraName`、`GetWriteSlotIndex`（内部リング位置をEditorのスナップショット添字に流用）。ゲームカメラ提出の組み立てが`GraphicsSystem::Render`と`Editor.cpp`で重複する。
- Editorコマンドが`ECSSystem::s_instance->m_world`を直接触る（`EntityEditCommands.cpp`・`EntityHierarchyCommands.cpp`の計5箇所）。
- 上記の多くは`#if HESTIA_EDITOR || HESTIA_TEST`で囲まれ、Test構成は`Engine.vcxproj`でEditorコマンドの.cppをビルドする特例を持つ。

**既存設計書との関係**

- [DesignPrinciples](DesignPrinciples.md)の「下位Systemは上位の用途やUIを知らない」「GraphicsはEditor・ImGuiを知らない」「Editorは利用側に徹する」から逸脱している。
- 一方[Inspector](Design/Editor/Inspector.md)はProcessに`BuildInspector`を持たせると定めており、設計書どうしが矛盾している。

**設計変更が必要な理由**

- ComponentやProcessを追加するたびに、Editor用の分岐を下位Systemに書き足す構造になっている。
- Test構成がEditorのコードを部分的に取り込むため、構成ごとの差分とプリプロセッサ分岐が増え続ける。

**選択肢とトレードオフ**

- A：Editor側に`InspectorRegistry::Register<CameraProcess>(...)`のような登録口を置き、下位Systemから`#if`とEditorのincludeを撤去する。下位Systemは単純になるが、Component定義とInspector定義が別ファイルに分かれる。
- B：現状を正とし、DesignPrinciplesにInspector例外を明記する。変更は最小だが、分岐の増加は止まらない。
- Editor履歴用のCapture／Restoreは、汎用のEntityスナップショットAPIとしてECSに置き直すか、Editor側へ移す。

**決定が必要なポイントと影響範囲**

- Inspector定義の所在（Process側かEditor側か）。
- ECSが提供する汎用操作（階層コピー、Componentのコピー情報）の範囲。
- 影響はGraphics・Transform・UI・ECS・Scene・Input・Asset・Editor・Test構成。

**削減効果**

- 下位Systemから`#if`ブロック約25個とEditor includeを除去。Test構成のEditor特例と`HESTIA_EDITOR || HESTIA_TEST`約13箇所が不要になる。

**決定（2026-12-19）**

- 論点1 Inspector定義の所在：**宣言はProcessに残し、定義の.cppだけEditor側へ分ける**（Camera・DirectionalLight・MeshRenderer・Transform・UIの5つ）
  - Processのヘッダーは`#if HESTIA_EDITOR`内に`InspectorBuilder`・`InspectorLayout`の前方宣言と`BuildInspector`の宣言1行だけを残し、includeはしない
  - 定義と専用の描画補助（`DrawScale`・`DrawAlignmentGrid`など）は`Engine/Source/Editor/Inspectors/`の.cppへ移し、Editor構成でだけビルドする
  - `RegisterProcess`の`requires`による自動判定、Processごとのセクション表示、`Add Process`は維持する
  - 正本の反映先：[Inspector](Design/Editor/Inspector.md)に定義の置き場所、[DesignPrinciples](DesignPrinciples.md)に「Inspectorの宣言だけは下位Systemに置いてよい」例外を追記する
- 論点2 Editor操作用のECS・Scene API：**汎用APIとして全構成に公開する**
  - `GetEditorProcesses`・`AddEditorProcess`・`GetEditorProcessRemoval`・`Capture`／`Remove`／`RestoreEditorComponents`・`GetLiveEntitySlot`・`ComponentRegistry`の`capture`／`copyConstruct`・`SceneSystem`の`Capture`／`InstantiateEntityHierarchies`から「Editor」の名前と`#if HESTIA_EDITOR || HESTIA_TEST`を外す
  - `SetEntityStaticCmd`・`ReparentEntityCmd`が使うStaticの一括切り替えと親の付け替えを公開APIにし、`ECSSystem`のfriendから外す
  - 論点1の自動判定のため、Processの登録情報が持つInspector関数ポインタだけは`#if HESTIA_EDITOR`を残す
  - Test構成でEditorコマンドの.cppをビルドする特例（`Engine.vcxproj`）は不要になる。テスト構成の詳細はDR-19で決める
- 論点3 Graphics・Material・Input・SceneのEditor専用口
  - ゲームカメラ：**1カメラ前提を維持する**。有効なCameraは1つとし、複数ある場合は最後に処理されたものが採用される現状の挙動を仕様として明記する。2カメラ以上が必要になったら、先にRenderTextureとカメラの出力先指定を設計する
  - Editorのゲームカメラ取得：`GraphicsSystem`がゲームカメラを提出の形（`CameraSubmission`）で返す関数を1つ持ち、自動提出とEditorの両方が使う。`GetGameCamera`／`GetGameClearMode`／`GetGameCameraName`と`Render`内の重複した組み立てを統合する。GameWindowのカメラ選択プルダウンは複数カメラ対応時に検討する
  - フレームスロット：`GetWriteSlotIndex`の名前を維持し、「メインスレッドがレンダースレッドへ渡すデータを書く今フレームのスロット番号」という汎用の契約を明記する
  - Material：値の型を問わない`SetProperty`／`FindPropertyValue`をEngine内部（`Hestia`）に公開し、`MaterialEditor`・`Set*Cmd`のfriendを外す。DLL境界（AssetAPI・`HestiaGame`）には`MaterialPropertyValue`（variant）を出さない
  - Shaderの差し替え：**Gameからも呼べるようにする**（[未決事項](OpenDecisions.md)の「GameからのMaterial操作」の一部を決定。Shaderの指定方法はDR-21・Asset Facadeで決める）
  - Input：`InputSystem::SetEditorCapture`は現状維持。[未決事項](OpenDecisions.md)の「ゲーム入力の抑止規則」が決まった時点で名前と意味を決め直す
  - Missing Script：`SceneSystem::GetMissingScriptGuids`を汎用APIとして全構成に公開する。用途は「未登録のScript GUIDを保存データとして保持し、Inspectorで知らせる」。Inspectorから削除する操作は必要になったらEditor機能として別に決める

### DR-02 s_instanceとstatic窓口

**現状と根拠**

- `s_instance`：`ECSSystem`・`AssetSystem`・`GraphicsSystem`・`Logger`・`LogSystem`・`TimeSystem`・`Application`の7箇所。
- s_instance以外のstatic状態：`InputSystem`（s_メンバ9個）、`SceneSystem`（全static）、`Material::s_dirtyMaterials`、GameCoreの`World::s_runtime`とFacadeの`s_api` 5個。
- `s_instance`の確認は`ECSSystem`で約21箇所（`m_isInitialized`との組み合わせを含む）、`GraphicsSystem`で8箇所、`AssetSystem`で3箇所あり、未初期化時のエラーログも散在する。GameCoreのFacadeはnullの扱いがTime（assertのみ）・Logger（毎回確認）・Scene（ポインタのみ）で異なる。
- テストでは、クラッシュで破棄されなかった`TimeSystem`が次のテストのassertを失敗させる連鎖が起きている。

**既存設計書との関係**：未整理。[全体設計](Architecture.md)は単一Worldを前提とする。

**設計変更が必要な理由**：static窓口の網羅的なnull確認が定型コードを増やし、所有と寿命が型から読めない。

**選択肢とトレードオフ**

- A：Engineが所有するSystemを参照で渡す（DI）。依存が型に現れるが、呼び出し側の引数が増える。
- B：static窓口は残し、初期化済みであることをEngineの起動順で保証してnull確認を境界（APIテーブル）だけに寄せる。変更量が少ない。
- C：GameCoreの`s_api`群を`GameEngineAPI` 1つに集約し、必須テーブルを`Create`で一度だけ検証する（約40行減）。
- 複数World対応は要件がなく、推奨しない。

**決定が必要なポイント**：System間参照の渡し方、null確認を置く層、GameCoreのAPI保持方式。

**削減効果**：B／Cでnull確認と重複ログ約100行。

**決定（2026-12-19）**

- 論点1 System間の参照：**static窓口を維持し、寿命はEngineの起動順で保証する**。窓口の利用はInitializeからFinalizeの間に限る契約とし、窓口内は`assert`だけにする。ログ付きの実行時確認はDLL境界（API表とGameCoreのFacade）に寄せる。複数Worldには対応しない
- 論点2 GameCoreの接続先：**`Detail::EngineConnection::s_api`（`GameRuntime::m_engineAPI`の借用）1つにまとめる**
  - `GameRuntime::Create`で必須のAPI表と関数をすべて一度だけ検証し（`IsComplete`）、欠けていれば生成失敗とする。Engine側はFatalで終了する
  - 接続と解除は`Create`と`Finalize`の2箇所だけで行い、Time・Logger・Scene・Input・Assetの`s_api`と`Bind`／`Unbind`を廃止する
  - Facadeは`Detail::Engine()`（`assert`付き）から各表を取る。Runtimeの寿命外からの呼び出しは契約違反とする。Script作者から見た呼び方は変わらない

### DR-03 ECSSystem / ECSWorldの責務過多

**現状と根拠**

- `ECSSystem.cpp` 835行の内訳：Editor履歴 約113行、Prefab／Scene展開 約190行、Script照会と保存 約97行、Static階層 約110行、UI生成 約30行。
- `ECSWorld.cpp` 1405行。`ECSSystem`⇄`EntityHierarchy`⇄`TransformProcess`、`UITransformProcess`、Editorコマンドがfriendで内部を共有し、public契約がない。

**既存設計書との関係**：[ECS](Design/ECS.md)はStaticTagをECSの契約とする。Prefab展開の置き場所は[未決事項](OpenDecisions.md)の将来案に関わる。

**設計変更が必要な理由**：ECSコアの変更と周辺機能の変更が同じファイルで衝突し、friend網で変更の影響範囲が読めない。

**選択肢とトレードオフ**

- Prefab／Scene展開をSceneSystemまたはSerializeへ、Static階層をTransformまたはECSWorldへ、Editor操作をEditor側へ移す。ECSSystemは半分以下になる見込み。
- friendを、Entity生存判定・階層操作などのpublic契約へ置き換える。

**決定が必要なポイント**：各機能の移動先、ECSが公開する最小API。

**削減効果**：ECSSystemから約400行が移動。friend越しのフィールド参照と重複判定が減る。

**決定（2026-12-19）**

- 論点1 保存・Prefab展開・Scene展開の置き場所と、ECSとSerializeの公開操作
  - **ECSは保存形式（`SerializedEntity`・YAML）、Prefab、Scriptを知らない。** Serializeが`SerializedEntity`を受け取り、ECSの汎用操作で生成・保存する。Scene切り替えの手順はSceneSystemがSerializeの操作で組み立てる
  - ECSが外へ出す操作：`CreateEntity(型ID列)`／`CreateEntity<Components...>()`、`DestroyEntity`、全Entityの破棄、`IsLive`、`SetActive`／`IsActive`、`AddComponent<T>`／`AddComponent(型ID)`、`RemoveComponent`、`HasComponent<T>`／`HasComponent(型ID)`、`GetComponent<T>`／`GetComponent(型ID)`、`GetComponentTypes`、`AddProcess`／`RemoveProcess`／Process一覧／削除可否、Componentの退避・除去・復元、`GetRegistry`、`QueryArchetypes`、Active・Static変更の通知、Engine専用の`Initialize`／`Finalize`／`Run`／`EndFrame`
  - **TagのAPIは`HasComponent`／`AddComponent`／`RemoveComponent`に一本化する。** 0バイト型に列を確保しない最適化はECS内部に残す（Tagは列を持たないため`GetComponent`では判定できない）。`IsStatic`は`HasComponent<StaticTag>`にする
  - 複数形（`AddComponents`・`HasComponents`）は公開しない。まとめて反映する用途は`CreateEntity(型ID列)`・`AddProcess`・復元で足りている
  - Serializeが外へ出す操作：フィールドの入出力（`SERIALIZE_FIELDS`・`ReadYamlValue`／`WriteYamlValue`）、Entity階層のスナップショット（`Capture`・`Instantiate`、Script照会と付与は呼び出し側から関数で渡す）、Prefab展開（DLL境界の`EntityAPI.Instantiate`の差し先）、ファイル形式（`Serializer<T>`・`YamlReader`）
  - 依存はSerialize→ECSの公開API（とTransform）の一方向。`ComponentRegistry`が使うフィールド記述子（`SerializeFields.h`）の置き場所はDR-15で決める。`GetEntity`（生の`Entity*`）は`IsLive`／`IsActive`への置き換えを、API一覧を正本へ書く段階で呼び出し元ごとに確認する
- 論点2 Staticの親子不変条件：**波及を伴う付け外しは`TransformProcess::SetStatic`（変更したEntity一覧を返す）へ移す。ECSは`StaticTag`の型と付け外しの通知だけを持つ**
  - 理由：Staticは「ワールド変換が変わらない」というTransformの性質で、「Staticの親は必ずStatic」は親のワールド行列が子へ伝わることから来る。不変条件を守る`SetStatic`と`SetParent`が同じモジュールにまとまる
  - `AddComponent<StaticTag>`を直接使ってよいのは、不変条件を満たすと保証できる経路（保存データの展開とUndoの復元）だけとする。`AddComponent`に`if constexpr`で波及を挟む案は、ECSが親子関係に依存すること、型ID経由の経路が漏れること、展開中に親子が未接続であることから採らない
  - 正本の反映先：[ECS](Design/ECS.md)の`StaticTag`の記述を「型と通知はECS、親子不変条件はTransform」に書き分け、[Transform](Design/Transform.md)へ`SetStatic`を追記する
- 論点3 UIの生成とfriend関係
  - `CreateCanvas`／`CreateUI`／`CreateUIImage`はUIモジュールへ移す（ECSの汎用操作と`UITransformProcess::SetParent`だけで書ける）
  - **`TransformProcess`・`EntityHierarchy`・`UITransformProcess`の`ECSSystem`へのfriendをなくし、公開APIだけを使う。** ECSWorldに触れるのはECS自身だけにする。親子をたどる処理の性能は実装時に前後で計測し、問題が出た場合だけECS側にまとめて読む口を足す

### DR-04 EngineホストとGame.dllビルド管理

**現状と根拠**

- `Engine.cpp` 970行のうち、Editor関連が約400行（`#if HESTIA_EDITOR`約25ブロック）、MSBuild探索・起動・DLL比較・リロードが約300行。
- `GameCodeGenerator`の`--check-build`／`--record-build`（約110行）がMSBuild内部のtlog（UTF-16の`CL.read.1.tlog`）を解析してビルドを省略する。Engineは250 msのタイムアウト付きで生成器を起動する。

**既存設計書との関係**：[Game.dll](Design/GameRuntime/GameDLL.md)・[Edit／Play](Design/EditorPlayMode.md)。tlog解析はMSBuildの非公開形式への依存で、設計書に根拠がない。

**選択肢とトレードオフ**

- A：Gameビルド管理をEditor側の`GameBuildController`等へ分離する。Engine.cppは約550行になる。
- B：独自のビルド記録をやめ、常にMSBuildの差分ビルドに任せる（約150行減、Play開始が遅くなる）。
- C：現状維持。

**決定が必要なポイント**：Play開始の遅延の許容範囲、ビルド管理の所有者。

**決定（2026-12-19）**

- 論点1 ビルド管理とEdit／Play手順の所有者：**Editorモジュールへ移す**
  - MSBuildの探索・起動・完了確認・最新判定は`GameBuildController`、Edit／Playの遷移とSceneの退避・復元の手順は`EditorSession`として、Editorフォルダ（Editor構成でだけビルドする）へ置く
  - EngineはGame.dllのロード・アンロード・差し替えと、`SceneSystem`経由のSceneの保存・復元という汎用の操作だけを持ち、Editorへ非所有の参照として渡す。Game.dllとRuntime Handleの所有者はEngineのままとし、[Architecture](Architecture.md)の記述と合わせる
  - Engine（Engine.dllの最上位のホスト）がEditorを生成すること自体は、DesignPrinciplesの「下位System」に当たらないため残す。Engine.cppの`#if HESTIA_EDITOR`は、Editorの生成とフレームの中継程度に減らす
  - EditorがEngineへ要求できる操作の一覧は、正本（[Edit／Play](Design/EditorPlayMode.md)）を更新する段階で決める → 2026-12-20に決定：「Game.dllの再ロード（差し替えの指定付き）」と「Sceneの復元（Playなら時刻を初期化して初期のScriptを開始）」の2つ。DLLの差分比較は`GameBuildController`が持つ。渡し方（Engineの参照か関数の組か）は実装時に決める
- 論点2 変更がないときのMSBuild省略：**仕様を維持する（A）**
  - 理由：変更がなくてもPlayのたびに再ビルドが走り、操作が大きく妨げられたため追加した機能である
  - 整理の範囲：Engine側の`IsGameBuildCurrent`は論点1の`GameBuildController`へ移す。記録の形式を読み書きするのは`GameCodeGenerator`だけという今の分担は保つ
  - 照合を別プロセスで行い250 msで打ち切る構成は残す。照合ではコンパイラが読んだヘッダーまで含めて数百件以上のファイル時刻を調べるため、Editorの描画スレッドで直接行うと待ち時間に上限がなくなる
  - tlog（MSBuildの非公開形式）への依存は残す。形式が変わった場合は記録の作成に失敗し、常にビルドする側に倒れることを正本に明記する
  - 正本の反映先：[Edit／Play](Design/EditorPlayMode.md)のビルド手順と[C++ Script](Design/GameRuntime/CppScript.md)のビルド時のデータフローへ、記録の作成・照合・省略の条件（Playだけで省略し、Compileは常にビルドする）を追記する

### DR-05 AssetSystemのstd::tupleとLoader構成

**現状と根拠**

- `AssetSystem.h`の`m_loaders`（5個中4個は状態を持たない特殊化）と`m_storages`をtupleで持つ。汎用的に使うのは`std::apply`による名前衝突チェック1箇所だけ。
- `LoadReference`・`RegisterNamed`・`RegisterFromLoader`は結局`if constexpr`で型ごとに分岐し、明示的インスタンス化が約35行（`AssetSystem.cpp`）ある。
- 破棄順はtupleの要素順に依存し、`Material`だけ手で先にリセットしている。`AssetSystem.h`が`Material.h`・`MaterialShader.h`をincludeし結合が広い。

**既存設計書との関係**：[AssetSystem](Design/AssetSystem.md)は型別Loader・Storageの所有を定めるが、tupleは実装上の選択。

**選択肢とトレードオフ**

- A：Storageを型ごとの名前付きメンバにし、Loaderを各cppの自由関数にする。`AssetLoader.h`と`m_loaders`を廃止し、破棄順を明示できる。型追加時の修正箇所は減らないが、読める形になる。
- B：tupleを維持し、if constexpr連鎖だけを型別関数に分ける。

**削減効果**：Aで約80〜120行。

**決定（2026-12-19）**

- 上のA・Bはどちらも採らない。原因は、型ごとの特殊化である`AssetLoader<T>`の契約（引数・戻り値・登録の責任）が型ごとに異なり、型ごとの違いがAssetSystemへ漏れていること（`LoadReference`の4分岐、Loaderが自分で登録するための`friend`と`RegisterFromLoader`、登録時の検証と後処理の`if constexpr`、組み込みMeshの2か所での特別扱い）
- **型ごとの違いを`AssetTraits<T>`に閉じ込め、AssetSystem本体を型によらない共通のコードにする（案C）**
  - `AssetTraits<T>::Load(const AssetSource&)`はファイルからCPU Assetを作って`std::unique_ptr<T>`で返すだけで、登録はしない（失敗時は`nullptr`）。依存するAssetは`AssetSystem::Load`で解決する
  - 登録後の型ごとの処理（Meshの転送、Materialのdirty）は任意の`AssetTraits<T>::OnRegistered`に置き、AssetSystemは`requires`で有無を見て呼ぶ
  - **組み込みMeshは、固定GUIDと名前（`Cube`など）を持つAssetDBの仮想的な項目にする。** `Load<Mesh>("Cube")`も通常のファイルと同じ経路を通り、形状の生成は`AssetTraits<Mesh>::Load`の中だけで行う
  - 型の一覧`AssetTypeList`を1か所に書き、Storageの集合とAssetAPIの型ごとのテーブルをそこから作る。破棄は一覧の逆順とし、「参照される側を先に並べる」規則をコメントに書く。明示的インスタンス化は型ごとにマクロ1行にする
  - 型を足すときの作業：`AssetTypes.h`の前方宣言と`AssetType`、型本体、`AssetTraits<T>`、`AssetTypeList`への1語、インスタンス化の1行。AssetSystem本体とAssetAPIは変更しない
- **名前を付けた実行時登録（`AssetSystem::Register(name, T*)`）は撤去する（X）**
  - 本番の呼び出し元がなく、テストとGameCoreが使っていないAssetAPIのテーブルの項目だけが参照していた（Stage 1で見落としたテスト専用API）。Storageの名前の索引（`m_nameToHandle`・`GetRegisteredName`・衝突チェック）と、型ごとの登録条件も消え、索引はGUIDだけになる
  - 必要になったら、Unity（`new Mesh()`と`AssetDatabase.CreateAsset`）と同じく、名前なしの追加（`Add(std::unique_ptr<T>)`でHandleを返す）と、`Save(handle, path)`で保存した時点のGUIDの付与で入れる
  - 正本の反映先：[AssetSystem](Design/AssetSystem.md)の「実行時に生成したAsset」と組み込みMeshの節、[API構成](Design/GameRuntime/APIArchitecture.md)の`Register`の記述。`AssetSystem::Register`を使うテスト（AssetTests・AssetGraphicsTests）はStage 3で直す

### DR-06 CPU/GPU同期境界とアップロード経路

**現状と根拠**

- `AssetSystem`が`GraphicsSystem*`を持ち、Mesh登録時に`UploadMesh`、TextureのLoaderが`UploadTexture`を直接呼ぶ。
- Materialのdirty管理は`Material::s_dirtyMaterials`（プロセス全体のstatic）。
- アップロードはBufferごとに専用CommandList・`ExecuteCommandLists`・`Signal`を発行し、Mesh 1つで最大約8回送信する。
- `GraphicsSystem`は`EnqueueCommand`・`UploadMesh`・`UploadTexture`・`NotifyRenderTargetResized`で、レンダースレッド起動前は直接実行、起動後はコマンド投入という2経路を持つ。

**既存設計書との関係**：[RenderThread](Design/Graphics/RenderThread.md)の初期化契約、[DesignPrinciples](DesignPrinciples.md)のPhase 4（Copy Queue）。

**選択肢とトレードオフ**

- 登録キューをGraphicsが取りに行く形へ反転する、dirtyリストを`AssetSystem`のメンバにする、アップロードをフレーム単位でまとめる。
- Initialize時にレンダースレッドを起動する契約にすれば、起動前経路が消える。
- Stage 1では、`DX12Backend::Initialize`でのゲーム描画先の事前作成（`initialGameSize`）と、`DX12Backend::ResizeScreen`のレンダースレッド起動前の分岐を残した。Editorが初回フレームより前に描画先を引く経路を実機で確かめられないため、起動前経路の整理と一緒に扱う。

**決定が必要なポイント**：アップロードの主導権、まとめ送信の単位、起動前経路の要否。

**決定（2026-12-19）**

- 論点1 起動前の直接実行経路：**レンダースレッドの起動を、Graphicsと外部初期化（EditorのImGui）の直後、AssetDB・ECS・起動Sceneの読み込みより前へ移す**
  - 転送・Resize・コマンドは常にコマンド経路を通し、`GraphicsSystem`の`m_renderThread.joinable()`による分岐（10箇所）と`Render()`での暗黙の起動をなくす。起動Sceneの転送は最初のフレームの先頭でまとめて行われる
  - [RenderThread](Design/Graphics/RenderThread.md)の「初期化中に限りDevice・Queueを外部初期化へ貸す」時間帯は残す（Queueを2つのスレッドから同時に使えないため）。`GetInitDevice`／`GetInitCommandQueue`の分岐だけが残る
  - Stage 1で残した`initialGameSize`（Backendの初期化時にゲーム描画先を作る処理）は貸与の時間帯の中に残る。最初のフレームまでの描画先の扱いは、実装時に実機で確認する
- 論点2 依存の向きとSkyの扱い：**Skyを「カメラの背景Material」という普通のMaterialにし、GraphicsからSky専用の状態をなくす**
  - 現状の問題：`GraphicsSystem::Render()`が毎フレーム`SceneSystem`と`AssetSystem`を読んでSkyを解決し、AssetとGraphicsが相互に依存している。Sky Textureは`PerFrameConstants`で全シェーダーへ配られているが、使うのは`Sky.matsh`だけ。`SkyRenderPass`の中身は「Materialを全画面三角形で最奥に描く」汎用の処理
  - Sky TextureはSky Materialのプロパティ（`_SkyTexture`）にし、`SampleSky`を`Sky.matsh`へ移す。`PerFrameConstants.skyTextureIndex`・`SetSkyTextureCommand`・`DX12Backend::m_skyTexture`・`GraphicsSystem::m_lastSkyTexture`をなくす
  - `CameraComponent`に背景Material（既定は`Default_Sky.material`）を持たせ、`CameraClearMode::Sky`は`Material`に改名する。`CameraSubmission`で毎フレーム渡し、レンダー側は他のMaterialと同じく解決する。Material自体の変更は既存のdirty同期に乗るので、通知の仕組みは要らない
  - `SkyRenderPass`は汎用の背景Pass（Materialを全画面に描く）にする。Graphicsのコードから「Sky」の語が消え、組み込みのシェーダーとMaterialの名前だけに残る
  - `SceneSettings`は中身がなくなるので撤去する（`SceneSystem::SetSkyTexture`／`SetSkyMaterial`／`GetSettings`、Sceneファイルの`settings`の節、SettingsWindowのScene設定タブとUndoコマンド）。GraphicsはSceneSystemとAssetSystemを読まなくなる。Sandboxの既存の`.scene`は書き換え、読み込み側に互換処理は入れない
  - 追加の決定（2026-12-20、正本の反映時）：Scene設定タブの撤去で内容がなくなる`SettingsWindow`とツールバーの`Settings`ボタンも撤去する。ProjectSettingsなど設定する対象ができた時点で作り直す
  - Asset→Graphicsの転送は、DR-02の`static`窓口で呼ぶ（`AssetTraits<Mesh>::OnRegistered`が`GraphicsSystem::UploadMesh`を呼ぶ）。`AssetSystem::m_graphics`とTextureのLoaderの状態をなくす。Materialのdirty一覧は今のstaticのまま
  - 反射などで同じTextureを読みたい場合は、利用者が各Materialに同じTextureを設定する。全体で共有したくなったら、名前付きのグローバルなTexture（Bindlessで実装しやすくなった）を後で足す
  - EditorのSceneビューは、ゲームカメラの`CameraSubmission`（DR-01論点3）から背景Materialを借りる（今と同じ挙動）。必要になったらSceneビュー独自の設定を足し、その既定値をゲームカメラの設定にして挙動を変えない
  - 正本の反映先：[RenderThread](Design/Graphics/RenderThread.md)・[Editor](Design/Editor.md)のSceneビュー、Scene保存形式（[Scene保存](Design/Serialize/SceneSerialization.md)）、Sky関連の記述
- 論点3 転送のまとめ送信：**1フレーム分の転送を1つのCommandListにまとめ、`ExecuteCommandLists`と`Signal`を1回にする（B）**
  - 理由：非同期ロードのためにいずれCopy Queueを導入する予定で、その準備として作る。論点1で転送がすべてフレーム先頭のレンダースレッドのコマンドになったため、仕組みを増やさずに作れる
  - 条件：コピー命令を記録する関数は`ID3D12GraphicsCommandList*`を受け取って記録だけを行い、送信とFenceは1か所で行う（記録と送信の分離）。Fenceによる遅延解放は今の仕組みを使う。転送ごとにCommandListを借りる`UploadContextPool`はなくす
  - Copy Queueへ移るときは、フレーム単位のまとめ方は作り直しになる（単位は「ロード要求ごと」などでよくなる）。引き継げるのは記録と送信の分離と遅延解放で、新たに要るのは、Copy QueueのFenceが届くまでAssetを描画に使わない完了の追跡と、使い始める前のDirect Queue側での状態遷移。導入の時期と方式は非同期ロードの設計で決める（DesignPrinciplesのPhase 4）

### DR-07生ポインタキーとDescriptor回収

**現状と根拠**

- `DX12Presentation`の`m_targets`／`m_shadowMaps`（`const RenderTarget*`キー）、`DX12Resources::m_gpuMaterials`（`const Material*`キー）、`DX12Pipelines`のPSOキャッシュ（`const MaterialShaderPass*`キー）。いずれも削除経路がない。
- Descriptorは積み増しのみ（RTV／DSV各64、SRV 65,536）。ShadowMapは1ビューでDSVを5つ使うため、ビュー生成の累計約12で枯渇する。
- `AssetStorage::Slot.generation`は常に1で、解放APIがない。`ViewStatsOverlay`も`const RenderTarget*`を`uintptr_t`キーに使う。

**既存設計書との関係**：[DesignPrinciples](DesignPrinciples.md#asset)の「不変実体のポインタ運用と将来のアンロード」どおりの意図した段階導入。[未決事項](OpenDecisions.md)のAssetの拡張に該当する。

**設計変更が必要な理由**：アンロードや動的ビューを入れた時点でABAと枯渇が起きる。

**選択肢**：`AssetHandle<Material>.index`を使ったvector化、DescriptorのフリーリストとGPU完了待ちの遅延破棄。

**決定が必要なポイント**：導入の契機（アンロード機能か、動的ビューか）。

**決定（2026-12-19）**：**導入のきっかけと中身を正本に記録し、今は作らない**

- 今は問題が起きない：描画先はゲーム用とSceneビュー用の固定2つで、Resizeは同じスロットを作り直す。DR-01で単一カメラを維持したため、ビューは当面増えない。作成途中の失敗でスロットを返さない経路は、DR-09でDX12の失敗を`Fatal`にしたためなくなる。Game.dllの差し替えとSceneの読み直しでは、Assetの再登録も描画先の追加も起きない
- きっかけ1 **RenderTexture（動的な描画先）の導入時**：RTV・DSV・SRVのフリーリスト、Fence完了を待つ遅延解放、`m_targets`／`m_shadowMaps`のHandleキー化と削除経路
- きっかけ2 **Assetのアンロードの導入時**：`AssetStorage`の`generation`の更新、`m_gpuMaterials`をHandleの`index`で引くvectorにすること、PSOキャッシュを「Shader Handle＋Pass番号」のキーにすること、遅延解放。`ViewStatsOverlay`のキーも合わせて直す
- 削除経路のない段階でフリーリストを作っても試験できないため、きっかけの機能と同時に入れる
- 正本の反映先：[DesignPrinciples](DesignPrinciples.md#asset)のアンロードの段階導入、[RenderThread](Design/Graphics/RenderThread.md)のDescriptorの記述

### DR-08 Graphics内部構造

**現状と根拠**

- `DX12Object.h`（246行）にメインスレッドの提出型（`CameraSubmission`・`UIDrawItem`・`RenderFramePacket`・`StaticRenderableData`）とGPU型（`DXMesh`・`DXMaterial`・`ComPtr`）が同居する。`GraphicsSystem.h`がこれと`DX12Support.h`をincludeするため、d3d12が`Engine.h`経由で全体へ露出する。
- `DX12Backend`がカスケード分割と光源定数の計算（約60行）、ビュー確定、Pass直結、メモリ統計を抱える。
- インスタンスのパックが`RenderWorld`と`DX12Frames::BindInstances`に分散する。
- `RenderCommand.h`（245行）が10クラスを個別にヒープ確保する。
- GraphicsフォルダにECS Component（Camera・Light・MeshRenderer・StaticRenderSync）が置かれている。

**既存設計書との関係**：[RenderThread](Design/Graphics/RenderThread.md)・[RenderWorld](Design/Graphics/RenderWorld.md)がクラス名を契約に含む。RenderGraphは[未決事項](OpenDecisions.md)の描画の拡張。

**選択肢とトレードオフ**

- 提出型ヘッダーとGPU型ヘッダーの分割（依存削減が大きい）。
- `RenderCommand`を`{order, move_only_function}`の1型にする（約150行減、契約名の変更）。
- フレーム計算を`RenderWorld`または専用の段へ移す。

**決定（2026-12-19）**

- 論点1 `DX12Object.h`の分割：**スレッドをまたぐ型を`RenderSubmission.h`（d3d12を含まない）、GPUの型を`DX12Types.h`に分ける**
  - 「現状と根拠」の「d3d12が`Engine.h`経由で全体へ露出する」は不正確だった。Engineの`pch.h`がすでに`<d3d12.h>`を含むため、分割してもEngine内のコンパイル時間と見える範囲は変わらない。効果は、どの型がスレッドをまたぐかがファイルの境界で分かる読みやすさ
  - `GraphicsSystem.h`は`RenderSubmission.h`だけを含み、`ID3D12Device`などは前方宣言にする。`DX12_FRAME_COUNT`も`RenderSubmission.h`へ移す
  - 正本の反映先：[RenderThread](Design/Graphics/RenderThread.md)の型の置き場所
- 論点2 `DX12Backend`のフレーム計算：**カスケード影と光源定数の計算を`ShadowPass::BuildLightConstants(const ViewCamera&, const DirectionalLightData&) -> LightConstants`へ移す**（影が無効なら`cascadeCount = 0`）
  - 理由：CPUだけで完結する数学の処理で、行列の当てはめ（`FitViewProjection`）はすでに`ShadowPass`にある。GPUなしで単体テストできる
  - Backendには調整役の仕事（ビューの確定、描画先とShadowMapの確保、定数のUpload、Passへの接続、メモリ統計）を残す。`RenderWorld`や新しい段へ移す案は、役割が違うか層が増えるため採らない
- 論点3 インスタンスのパック：**変更しない**
  - 「現状と根拠」の「パックが分散する」は不正確だった。形式を決める関数は`RenderWorld::PackInstance`の1つだけで、分かれているのは呼び出す場所（Staticは`RenderWorld`が事前にパックしてキャッシュ、Dynamicはカリングを通ったものだけを`BindInstances`がUploadページへ直接パック）。性能のための意図した分担
- 論点4 `RenderCommand`の形：**クラスの形のまま残し、Staticの同期だけを1フレーム1つの`SyncStaticRenderablesCommand`にまとめる**
  - `{order, move_only_function}`の1型にする案は採らない。順序を呼び出し側ごとに指定することになり、種類と順序の対応がコードから消える。コマンドは変化時だけ積まれるため、ヒープ確保のコストも問題にならない
  - `StaticRenderSync::PreRender`は毎フレーム1回dirtyな集合をループしており、そこで追加・更新（`std::vector<StaticRenderableData>`）、削除（`std::vector<EntityHandle>`）、Clearの有無を集めて1コマンドで送る。レンダー側はClearの後に削除と追加・更新を適用する（dirtyな集合内でEntityは重複しないため順序は結果に影響しない）。Upsert・Remove・Clearの3クラスが1つになり、Scene構築時に数千回あったコマンドの確保が1回になる
  - 正本の反映先：[RenderThread](Design/Graphics/RenderThread.md)のコマンド一覧、[RenderWorld](Design/Graphics/RenderWorld.md)のStatic同期
- 論点5 ECSのComponentとProcessの置き場所：**Engine直下に`ECSComponents/<機能>/`と`ECSProcess/<機能>/`を作り、Rendering・Transform・UIを分けて置く**
  - TransformとUIがすでにデータとProcessを別ファイルにしている形を、フォルダの規則にする。Serialize・Inspector・Sceneの読み書きはComponentのデータだけを読めばよく、ProcessとSystemを引き込まない
  - `ECSComponents/<機能>/`：データと`SERIALIZE_FIELDS`だけを置く。includeしてよいのはECSの中核・Math・Assetの型・Graphicsの境界の型（論点1の`RenderSubmission.h`）まで
  - `ECSProcess/<機能>/`：Processとその操作関数を置く（`TransformProcess`のほか`EntityHierarchy`・`StaticRenderSync`）。Systemに依存してよい
  - ECSの中核は`ECS/`に残す（DR-03の「ECSは機能を知らない」と一致）。Graphicsが使う`CameraConstants`・`CameraProjection`・`CameraClearMode`はGraphicsに残し、`CameraComponent`から参照する。データとProcessが同居する`Camera.h`・`DirectionalLight.h`・`MeshRenderer.h`は分割する
  - **例外：`Transform`の`SERIALIZE_FIELDS`のアクセサーは`TransformProcess`の関数を参照してよい。** ワールド空間の更新が親から伝わるなど、値の設定に他のEntityとの関係が必須な特殊なComponentであるため
  - 機能を足すときは両方のフォルダにサブフォルダを作る。今の`Transform/`・`UI/`と、Graphicsフォルダ内のComponentはここへ移す
  - 正本の反映先：[Architecture](Architecture.md)のフォルダ構成、[ECS開発手引き](Implementation/ECS/DevelopmentGuide.md)の追加手順

### DR-09例外とエラー通知の方針

**現状と根拠**

- try／catch：ECS・Log約8箇所（`ECSWorld::Run`でProcessの例外を記録など）、GameCore 5箇所、YAML読み込み3箇所（rymlのコールバックからthrow）。
- GameRuntimeの`Create`はnothrowだが、`RegisterScript`の`make_unique`／`emplace`は例外を投げ得て、`extern "C"`テーブル経由でEngineへ伝播し得る（OOM時のみ）。
- `CheckDX12Result`と`DX12Descriptors`がレンダースレッドからMessageBoxを出す。モーダル表示中はメインスレッドが待ちになり得る。
- `Logger`のFatalはTest構成でMessageBoxを抑止する分岐を持つ。

**選択肢**：境界（DLL関数テーブル・スレッド入口）で一括捕捉する方針、エラー型（`std::expected`等）への移行、Fatal通知のコールバック化。

**決定が必要なポイント**：例外を許す層、エラー通知の担当スレッド。

**先行して合意した基本方針（2026-12-19、DR-02の相談時）**

- 初期化の失敗と契約違反からは回復せず、エラーウィンドウを出して終了する（Fatal）。すべての異常系を仕様でカバーせず、仕様外の挙動はエラーとして出してよい
- 回復を残す範囲の案（DR-09の相談で確定する）：Editorでのゲームビルド失敗とGame.dllの差し替え失敗、Assetの保存失敗、ユーザー入力やファイル内容の検証失敗

**決定（2026-12-19）**

- 論点1 `Fatal`の意味と初期化失敗の流れ：**`Logger::Fatal`は戻らない（`[[noreturn]]`）**
  - 現状の問題：初期化の失敗は`bool`で上へ返り、最後は`Main.cpp`が何も表示せずに`-1`で終わる。エラーウィンドウが出る経路は`Logger::Fatal`（1箇所）、`CheckDX12Result`（28箇所）、Descriptorの上限とUploadの生成失敗の`MessageBox`に分かれている
  - `Fatal`の手順：ログをキューを通さず同期で書き出し、ダイアログを出し、デバッガーが接続されていれば停止し、後始末をせずにプロセスを終了する（`TerminateProcess`を想定）。後始末をしないのは、レンダースレッドの動作中やD3Dのオブジェクトが壊れた状態で、デストラクターやDLLの終了処理を走らせないため。同期の書き出しはDR-18の実装で扱う
  - 回復しない初期化は、失敗した場所で理由を付けて`Fatal`を呼び、`void`にする。Engineの`bool`の連鎖・初期化済みフラグ・途中までの後始末をなくす。`CheckDX12Result`と散らばった`MessageBox`も`Fatal`へ揃える
  - **テストのために仕様を変えない。** Test構成でダイアログを抑止する分岐は残してよいが、終了するという挙動は変えない。`Fatal`の経路を試すテストはgtestのdeath test（`EXPECT_DEATH`）で書く
- 論点2 `Fatal`と回復の線引き
  - **`Fatal`**：Engine・各Systemの初期化失敗、起動時のGame.dllのロード失敗・テーブル不備・起動Sceneの読み込み失敗（Editorも起動時は同じ）、D3D12／DXGIの呼び出しの失敗（生成・Signal・Resize・Presentを含む。デバイスを作り直す仕組みを持たないため）、Descriptorヒープの上限超過（固定の設計値。回収漏れはDR-07で直す）
  - **回復する**（`Error`を記録し、その操作を失敗として返す）：Editorでのゲームビルドの失敗とGame.dllの差し替え・再ロードの失敗（Editに留まる）、Scene・Asset・Materialの保存の失敗、ファイル内容の検証の失敗（YAMLの解析エラー・Assetの欠落など。無効なHandleや既定値で続ける）、ユーザーやScriptからの入力の検証の失敗
  - **契約違反**：`assert`だけで扱い、Shipping構成では確認しない（仕様外の挙動）。DLL境界の実行時確認はDR-02のとおり
  - 追加の決定（2026-12-20、正本の反映時）：AssetDBの走査で、必須の`.meta`の欠落・型やGUIDの不正・相対パスやGUIDの重複は、ファイル内容の検証の失敗として回復する。該当する項目を索引から除外して`Error`を記録し、走査を続ける。重複は重複したすべての項目を除外する。`Fatal`はAssetルートが存在しない・読めないなど走査そのものができない場合だけ
- 論点3 例外を捕まえる場所：**例外をエラーの通知に使わない。捕まえるのはScriptの境界と、例外を投げる外部ライブラリーの境界だけ**
  - Engine自身の処理の`catch`（ECSWorld 5・ECSSystem 1・LogSystem 2・GameRuntime 2・ScriptStorageの配置 1）と、ECSWorldの巻き戻し処理を消す。実際に起こり得るのは`bad_alloc`かEngineのバグで、どちらも回復しない
  - Scriptのコールバックとコンストラクターの例外は、Scriptの不具合として`Error`を記録して続ける（論点2の回復側。DR-10論点3と同じく、Scriptの不具合でEditorごと終了させない）。Scriptでのアクセス違反（SEH）は拾わず、仕様外の挙動として受け入れる
  - rymlは`ParseYaml`の1か所で`bool`へ変換する。`std::filesystem`は`error_code`を取る版の関数に替えて`catch`をなくす
  - `std::set_terminate`で、未処理の例外を`Fatal`と同じ表示とログで終了させる
  - エラー通知を出すスレッド：`Fatal`は呼び出したスレッドでダイアログを出してそのまま終了するため、メインスレッドへ通知を中継する仕組みは作らない（論点1から従う）

### DR-10境界APIテーブルの作り方

**現状と根拠**

- TimeAPI（inlineクラス）、LogAPI／AssetAPI（Initialize／Finalizeを持つクラス）、SceneAPI（`static Get`）、InputAPI（`InputSystem::GetAPI`）、EntityAPI（ECSSystemのメソッドをEntityAPI.cppに置く）、Transform（24関数を3回列挙）、MeshRenderer（lambda）の7通り。
- `Tools/APIGenerator`（90行）は対象2件のためにUtilityのビルドから起動され、生成ヘッダーは`../`の相対includeを使う。
- `LogAPI`に`Fatal`がなく、[API構成](Design/GameRuntime/APIArchitecture.md)の記述と食い違う。
- GameCoreの`Transform.h`（214行）は1行転送の列。

**選択肢**：1つの作り方への統一、APIGeneratorを撤去して手書きの`ECSProcessAPI`（約25行）にする。

**削減効果**：Engineの初期化フラグと定型コード、生成器90行とビルドターゲット。

**決定（2026-12-19）**

- 論点1 APIテーブルの形：**全APIを、状態を持たない関数ポインタの集約構造体に揃える**
  - 各APIは`Engine/Source/API/<名前>API.cpp`の`Create<名前>API()`（またはconstexprのテーブル）1か所で、DR-02で決めたSystemの`static`窓口へ結び付ける。テーブルはSystemのポインタを保持せず、`Initialize`／`Finalize`と初期化済みフラグをなくす
  - 読み取りの多い値は、データへのポインタを1つ持ってよい（`TimeAPI`の`const TimeData*`。`DeltaTime()`を間接呼び出しにしないため）
  - `AssetAPI::GetOperations<T>()`のように、状態を持たない選択用のメンバー関数は残してよい
  - `GameEngineAPI`は`LoadGame`で一度だけ組み立てる。実装関数をlambdaにするか名前付きの関数にするかは決めない（Transformの関数は保存用のアクセサーからも参照されるため、名前付きのまま残す）
- 論点2 `APIGenerator`：**撤去し、`ECSProcessAPI`を手書きにする**
  - 理由：公開Processの数はそれほど増えない見込みで、生成器が省くのは1件あたり3行（メンバー・`Member`オーバーロード・初期化）だけ。追加時は他にも3か所を手で書いており、書き忘れはFacadeの`Get<API>()`がコンパイルエラーにする
  - 撤去するもの：`Tools/APIGenerator`、`Utility.vcxproj`の生成ターゲット、`API/Generated/`。初期化は論点1の形で`ECSProcessAPI.cpp`の`CreateECSProcessAPI()`に書く
  - 正本の反映先：[ECS開発手引き](Implementation/ECS/DevelopmentGuide.md#公開processのapiとfacade)の追加手順へ「`ECSProcessAPI`へ3行追加する」を書き、生成器の段落を消す。[SDK仕様](Design/SDK/Specification.md)の`ECSProcessAPI.generated.h`の記述を更新する
- 論点3 Game側の`Fatal`：**公開しない**
  - 「現状と根拠」の「`LogAPI`に`Fatal`がない食い違い」は不正確だった。[Bindless](Design/Graphics/Bindless.md)が`LogAPI::Fatal`と`GameLogger::Fatal`の撤去を決めており、実装はそれに従っている。[API構成](Design/GameRuntime/APIArchitecture.md)の表が撤去前のまま残っているので、こちらから`Fatal`を消す
  - 理由：Scriptの不具合はEditorの中で直して再実行するもので、Play中にEditorごと終了させる経路を作らない。Game側は`Error`で記録し、致命的な状態は`assert`などで扱う
  - `Logger::Fatal`が終了まで行うかどうか（今は記録とダイアログだけで、終了判断は呼び出し元）はDR-09で決める
- 論点4 Process APIの本体の置き場所：**操作の本体は常にProcessの公開関数に置き、`<名前>API.cpp`はテーブルへの対応付けだけにする**
  - `TransformAPIImpl`は`TransformProcess`のpublic staticへ統合し、`friend`をなくす。`GetParent`／`SetParent`／`GetChildren`の包み直しの重複もなくなる。`SERIALIZE_FIELDS`とEditorも`TransformProcess`の同じ関数を使う
  - MeshRendererのlambdaも`MeshRendererProcess`の公開関数へ移す。Gameからしか呼ばれない操作も同じ扱いにする（呼び出し元によって置き場所を変えると、Engine内部から使い始めたときに移す作業が出るため）
  - 操作を1つ足すときに書く場所は、API構造体・Processの宣言と本体・対応付け・Facadeのまま。テーブルを細くする案（`Forward`や`Translate`をGameCore側で組み立てる）は、DLL越しの呼び出しが増え、逆算できない場合の処理がGameCoreに重複するため採らない
  - GameCoreのFacadeはScriptの公開面なので減らさない。`m_api != nullptr`の確認は空のFacade（rootの`GetParent()`など）の契約なので、DR-02のassert化の対象外とする

### DR-11 Editor本体とInspectorの構造

**現状と根拠**

- `Editor.cpp` 1260行に、ImGui DX12バックエンド・SRVヒープ・Viewportスナップショット（約400行）、Fileメニューと保存ダイアログ（約200行）、ツールバー・ショートカット・Hierarchy操作が同居する。`Finalize`は手作業のリセット羅列。
- 値編集ウィジェットがInspectorUI（540行）、InspectorWindowのScript欄（約200行）、MaterialEditorの`DrawMaterialProperty`（約80行）の3系統。
- Inspector Builderは型消去したctx（`void*`と手作りデリータ）、ウィジェットロックの状態機械を持つが、利用者はProcess 7箇所だけ。

**既存設計書との関係**：[Inspector](Design/Editor/Inspector.md)が`void* ctx`と`unique_ptr<void, void(*)(void*)>`を契約として定める。

**選択肢**：`EditorImGuiBackend`（`IOverlayHook`実装）と保存フローの分離、ウィジェットのInspectorUIへの一本化（約150〜200行減）、ctxを`std::function`のクロージャへ置き換え（約80〜120行減）。

**決定が必要なポイント**：DR-01のInspector定義の所在と一緒に決める。

**決定（2026-12-20）**

- 論点1 `Editor.cpp`の分割：**ImGuiとDX12の接続を`EditorImGuiBackend`（`IOverlayHook`の実装）、保存とファイル操作を`EditorFileActions`に分け、終了はRAIIにする**
  - `EditorImGuiBackend`：ImGuiとDX12バックエンドの初期化、SRVヒープ、`UpdateViewSrv`、マルチビューポートの関数差し替えと`s_activeEditor`、スレッド間の描画データのスナップショット、`RecordOverlay`／`PostExecuteOverlay`（約400行）
  - `EditorFileActions`：保存・名前を付けて保存・Scene／Material を開く操作、Fileメニュー、未保存の確認、dirtyな状態と保存要求（約200行）
  - Editorはこの2つとDR-04の`EditorSession`／`GameBuildController`をメンバーに持って組み立て、ウィンドウ・ツールバー・ショートカット・Hierarchy操作・コマンド履歴だけを持つ（600行程度の見込み）
  - ImGuiの終了順（DX12バックエンド→プラットフォーム関数の復元→Win32→コンテキスト破棄→SRVヒープ）は`EditorImGuiBackend`のデストラクターに書き、手で戻す`Finalize`の羅列はなくす。DR-09で初期化失敗が`Fatal`になり、途中までの片付けが要らなくなったため
- 論点2 値編集のウィジェット：**`InspectorUI`に一本化する**
  - Scriptの欄（`ScriptFieldValue`）とMaterialの欄（`MaterialPropertyValue`）のvisitorは、variantの各型を`InspectorUI`の関数に対応させるだけにする。足りない型（Scriptの`int64`／`uint64`／`double`、Materialの行列の行）は`InspectorUI`へ足す
  - Undoの単位の判定は`InspectorEditState`に揃え、MaterialEditorの`TrackDrag`をなくす
  - 3系統は別々に作った結果で、意図した違いではない。Scriptの欄はInputからDragに変わり、どの欄も同じ操作感になる
- 論点3 Inspector Builderの`void* ctx`：**ウィジェットに付く値は選ぶ呼び出しの引数で渡し、Builderの中で値を覚えたlambdaを`Property`に保存する**
  - 描画は`std::function<InspectorEditState(EntityHandle, const char*, T&, InspectorItemFlags)>`にする。例：`.Slider(min, max)`は`InspectorUI::SliderFloat(name, value, min, max, flags)`を呼ぶlambdaを保存するだけで、描画時に`Property::DrawUI`がそれを呼ぶ。`InspectorUI`の関数はctxの代わりに範囲や速さを引数で受け取る（論点2のScript・Materialからの直接呼び出しにも合う）
  - ウィジェットの種類に付く値（Sliderの範囲、DropAssetのAssetの種類など）は種類ごとに決まっているので、選ぶ呼び出しの引数にする。省略できる値は既定の引数にする（`.Drag(float speed = 0.1f)`。今の`DragSpeed`を置き換える）。ウィジェットを2回選んだときだけRejectする
  - プロパティ全体に付くもの（`ReadOnly`のフラグ、`Getter`／`Setter`、次の`Property`や`Header`へのつなぎ）はFluentのまま残す。`ReadOnly`は今も`m_flags`でctxとは別で、描画時に`flags`引数として渡る
  - なくなるもの：`void*`のctxと手書きの削除関数、`updateContext`（Entityは引数で渡す）、`m_widgetLocked`／`m_acceptsDragOptions`の状態機械、Quaternionの`static_cast`の特別扱い（約80〜120行）
  - 正本の反映先：[Inspector](Design/Editor/Inspector.md)の`void* ctx`と`unique_ptr<void, void(*)(void*)>`の契約

### DR-12 MathのSIMD/非SIMD構成とSDK提供範囲

**現状と根拠**

- [最低デバイス要件](Design/SystemRequirements.md)はSSE4.2で、非SIMD型はフォールバックではなく保存・境界・Game向けの型。
- 本番で使う非SIMDの演算は`Matrix4x4::Identity`程度で、`Matrix4x4.h`（478行）の行列生成・回転・`Inverse`は本番未使用。`Matrix4x4_SIMD::OrthographicOffCenterLH`は逆に非SIMD版へ委譲する。
- `Vector2_SIMD`（285行）・`Vector4_SIMD`（286行）・`Matrix3x3_SIMD`（320行）は本番参照0件（MathTestsのみ）。
- `Color.h`のRGB演算16関数・HSV変換など約300行、`Curve.h`（457行）、`Random.h`（97行）も本番参照0件。[API構成](Design/GameRuntime/APIArchitecture.md)は汎用機能として明記している。

**選択肢とトレードオフ**

- A：通常型はPODとLoad／Storeだけにし、演算はSIMD型へ集約（1,000行以上減、Scriptの書き心地が落ちる）。
- B：両方残し、未使用型だけ削除。
- C：単一の型で内部をSIMDにする。

**決定が必要なポイント**：Scriptに公開する演算、境界で使う型、SDKに含める汎用機能。

**決定（2026-12-20）**：**Curveだけを消し、ほかのUtilityの型は変更しない**

- SIMD型（未使用の`Vector2_SIMD`・`Vector4_SIMD`・`Matrix3x3_SIMD`を含む）、通常型、`Color`、`Random`は今のまま残す。依存する側がいない末端の汎用部品で、他のコードを複雑にしておらず、必要になったときに揃っていること自体に価値がある
- 消すかどうかの基準は「使われているか」ではなく、「他のコードを複雑にしているか」または「今の形では使えないか」とする（DR-05の名前登録はAssetSystemの中核を複雑にしていたため消した）
- `Curve.h`（`Curve<T>`・`CurveVector3`・`CurveColor`）とMathTests内のテストを消す。理由：時刻が0〜1に固定され実時間のカーブを直接書けない、入出力が独自のstream形式でYAML（`SERIALIZE_FIELDS`）に対応せずComponentやScriptのフィールドとして保存できない、Inspectorの編集UIがない、制御値が接線ではなく値の型、読み込みの`if (!is) false;`が`return`の抜けで失敗を無視する。必要になったら実時間のキー・YAMLの保存・編集UIとまとめて設計する
- 通常型を演算なしにする案（Scriptの書き心地が落ちる）と、1つの型の内部をSIMDにする案（保存形式と境界の型まで変わる）は採らない。`Transform`が`Matrix4x4_SIMD`のまま境界を越える点はDR-17で扱う
- 正本の反映先：[API構成](Design/GameRuntime/APIArchitecture.md)と`Docs/Implementation/Utility`のCurveの記述

### DR-13 include方針

**現状と根拠**

- `AGENTS.md`はinclude方針を未決とし、`CodingStandard.md`は同一プロジェクトをファイル名基準と定める。
- `Engine/Include/API`はGameCoreとSDK利用側からもincludeされる。GameCoreのinclude pathに`Engine/Include`はなく、GameCoreにも`Include/API`があるため、`"API/X.h"`形式にすると解決先が衝突する。
- GameCoreのガード名を規約どおりにすると`_MESH_RENDERER_H_`になり、Engineの`MeshRenderer.h`と衝突する。
- 生成ファイル（`*.generated.*`）のファイルヘッダーと`#pragma once`の扱いが規約にない。

**決定が必要なポイント**：共有ヘッダーのinclude形式（同一フォルダ相対・リポジトリルート基準）、ガード名の衝突回避規則、生成物の規約適用範囲。

**決定（2026-12-19）**

- 論点1 共有ヘッダーのinclude形式：**他のプロジェクト（GameCore・App・Tools・SDK利用側）から読まれるヘッダーは、同一プロジェクト内でもリポジトリルート基準で書く。それ以外は同一プロジェクトのinclude path基準でファイル名指定**
  - 正本の反映先：[CodingStandard](CodingStandard.md)のincludeパスに共有ヘッダーの規則を追記し、`AGENTS.md`の「include方針は未決」を外す
- 論点2 ガード名の衝突回避：**GameCoreの全ヘッダーをプロジェクト名接頭辞付きの`_GAME_CORE_<ファイル名>_H_`にする**（PCHは`_GAME_CORE_PCH_`）。Engineなど他のプロジェクトは現行規則のまま
  - 理由：GameCoreはScript SDKとして公開され、Engineの共有ヘッダーと同じ翻訳単位に入るため、同名ファイル（`MeshRenderer.h`など）のガードが衝突し得る
- 論点3 生成ファイル：**git管理外の生成ファイルは、ファイルヘッダー・ガード形式・include形式の対象外とする。ただし先頭に生成元と「編集しない」旨のコメントを1行必須とする**
  - GameCodeGeneratorの生成物に先頭コメントを追加する。Scriptの生成ヘッダーは別フォルダの同名Scriptでガード名が衝突し得るため`#pragma once`のままとする
  - APIGeneratorの`../`は直さない（撤去をDR-10で検討する）

### DR-14 Profilerの構造

**現状と根拠**

- `IProfilerModule`は純粋仮想を持たず、インターフェースではない。7つの派生クラスはコンストラクタでデータを渡すだけで、データテーブルで表せる。
- `ProfilerDetailsBuilder`の可変フィールドがpublic。
- ImPlotはコンテキストの生成と破棄だけで呼び出しが0件（Stage 1で依存を撤去予定）。

**既存設計書との関係**：[Profiler](Design/Profiler.md)。自作グラフの採用は確定済み。

**選択肢**：モジュール定義のデータテーブル化、Builderの公開範囲の縮小。

**決定（2026-12-20）**

- 論点1 モジュールの構造：**継承とインターフェースをやめ、グラフは定義の表、詳細タブは別に描く**
  - グラフは振る舞いが同じでデータ（名前・描き方・系列）だけが違うため、`PROFILER_GRAPHS`という定義の表にする。`ProfilerWindow`は表と同じ数の表示状態（表示・非表示、高さなど）の配列だけを持ち、ループで描く。グラフを足すときは系列の配列と表の1行だけで、ウィンドウのメンバーは増えない
  - 詳細タブは表にせず、今の`DrawDetails`のように順に描く。状態を持つCPU・GPU・ECSの表示はウィンドウのメンバー、Rendering・Memoryは自由関数にする。共通の`DrawDetails()`のインターフェースは、RenderingとCullingを1つのタブに並べる組み合わせや型ごとの状態があり、呼び出し側で名指しすることになるため作らない
  - グラフと詳細のつながりは、グラフの定義の`opensTab`（Breakdownで選んだら開くタブ）だけにする
  - **RenderingとCullingは同じタブに残す。** CullingのVisibleの数がRenderingのInstances・Draw Calls・Trianglesの量を決めるため、並べて見る方がボトルネックを判断しやすい。グラフの行はスケールが違うため別々のまま
- 論点2 `ProfilerDetailsBuilder`のpublicなフィールド：計算結果を`Result`構造体にまとめ、`const Result& GetResult() const`で読み取りだけを公開する（外からの書き込みはない）
- 論点3 ImPlot：Engine.vcxprojのビルド対象とinclude、Editorのコンテキストの作成・破棄、[Editor](Design/Editor.md)の記述から外す。`ThirdParty/`のImPlotのファイルを削除するかは、外部ライブラリーの削除に当たるため実装時に確認する

### DR-15 Serializeのモジュール構成

**現状と根拠**

- `SerializeFieldList`はコンパイル時にtupleでlambdaを連結するが、最終的には`std::function`の実行時ディスクリプタになる。
- `AssetData.h`（Prefab）が`SerializedEntity.h`に、`SerializedEntity.h`が`SceneSettings.h`に依存する。
- `EntitySerializer`・`PrefabLoader`が`ECSSystem::GetRegistry()`（static）に依存する。
- `ModelImporter`がComponent名（`"Hestia::Transform"`など）を直書きする。
- GameCoreがEngine内部の`Serialize/SerializeFields.h`をScript側へ持ち込む。

**選択肢**：実行時ディスクリプタへの一本化、Scene設定とEntityスナップショットの分離、Component名の登録情報からの取得。

**決定（2026-12-20）**

- 他のDRで片付いたもの：`SerializedEntity.h`→`SceneSettings.h`の依存はDR-06の`SceneSettings`撤去でなくなる（`SceneSnapshot::settings`も消える）。`EntitySerializer`・`PrefabLoader`の`ECSSystem::GetRegistry()`への依存は、DR-02（`static`窓口を残す）とDR-03（SerializeはECSの公開APIを使う）により変えない
- 論点1 `SerializeFields.h`と`SerializedValue`の置き場所（DR-03から先送り）：**`SerializedValue`を`Engine/Include/API/SerializedValue.h`へ分け、`SerializeFields.h`も`Engine/Include/API/`へ移す**
  - EngineのComponentとGameCoreのScript（GameCodeGeneratorの生成コードを含む）が同じコードとして組み込む共有の仕組みで、`SerializedValue`はDLL境界（`GameRuntimeAPI::WriteScriptField`）を越える。`ScriptFieldValue.h`と同じ扱い
  - DR-17の規則を「`Include/API/`は他の`Include/API/`とUtilityだけをincludeしてよい」に直す（数学型に依存するため）
- 論点2 `SerializeFieldList`：**`operator()`は記述子を`std::vector`へ追加して自分を返すだけにする**
  - 今は`()`のたびにlambdaを`std::tuple_cat`で連結した新しい型を作るが、最後は`ComponentRegistry`の登録時に`std::function`の`SerializeFieldDescriptor`の配列へ変換しており、コンパイル時に型を連結する意味がない。`SERIALIZE_FIELDS`の書き方は変わらない
- 論点3 Componentの保存名：**名前空間なしの型名にし、登録のマクロで型名から作る**
  - `REGISTER_COMPONENT(Transform)`のように型名の文字列化（`#Type`）で名前を作り、手書きの`"Hestia::Transform"`をなくす。Componentを登録できるのはEngineだけで型はすべて`Hestia`内のため衝突しない。重複はRegistryが今も登録失敗にする
  - `ModelImporter`の直書きの名前は、Registryから型で引く（例：`GetRegistry().NameOf<Transform>()`）
  - 保存名に命名が出るため、`CameraComponent`を`Camera`へ改名して他のComponent（`MeshRenderer`・`DirectionalLight`など）と揃える
  - 名前のハッシュから作る`ComponentTypeId`の値が変わる。IDをどこかに保存していないかは実装時に確認する。SceneとPrefabのファイルは書き換える（互換処理は入れない）
- 論点4 Sceneの読み込みが途中で失敗したときの扱い（「不具合の疑い」の`SceneSystem::CheckScene`）：**消す前に検証を済ませ、消した後は失敗しないようにする**
  - 今は`ClearSceneEntities`の後に`InstantiateScene`か`RestoreHierarchyScripts`が失敗すると、Worldが空か途中のまま`s_currentSceneGuid`が前のSceneに残り、保存で前のファイルを壊れたWorldで上書きする
  - `InstantiateScene`を準備と適用に分ける。準備はECSに触らずにComponent名とフィールドの値をRegistryと照合し（`SerializeFieldDescriptor::accepts`を使う）、失敗したら`Error`を出して今のSceneを残す。適用は検証済みのデータを作るだけにする
  - Scriptの付与で`Failed`になった場合は、今の`UnknownType`と同じく「付けられなかったScript」として保存データを残し、他の復元を続ける（DR-09のScriptの不具合は記録して続ける）。残る失敗（メモリー不足やEngineのバグ）は`Fatal`
  - 性能：増えるのは名前の検索と値の変換可否の判定で、読み込みのときだけ。まず単純な形で作り、実装時に読み込み時間を前後で計測する。差が目立つ場合だけ、準備で解決したComponentのIDと記述子へのポインターを適用へ渡して、名前の検索を1回にする
- 将来の方針メモ（決定ではない）：Game側からComponentをECSへ登録する仕組みを入れる場合、Game側の保存名は「接頭辞＋名前空間付きの名前」にする。Engineと同名の型や、Game内のモジュール間の同名を区別するため。接頭辞の区切りは、C++の識別子に現れない文字にする（例：`Game:MyGame::Health`）。`Game::`は本物の`Game`名前空間と区別できないため使わない

### DR-16 MaterialShaderParser

**現状と根拠**

- 1180行の手書きパーサ。型の別名（`Bool／bool`、`Float2／float2／Vector2`、`2D`など）はDSL形式の契約だが、同梱の`.matsh`が使うのは`Color／Float／Range／Texture2D`だけ。
- HLSLをトークン単位で書き換える`InsertInstanceId`（約100行）は壊れやすい。

**既存設計書との関係**：[MaterialShader](Design/MaterialShader.md)・[InstancedStruct](Design/Graphics/InstancedStruct.md)。

**決定が必要なポイント**：別名の整理（ファイル形式の変更）、インスタンスID転送方式。

**決定（2026-12-20）**

- 論点1 プロパティの型の別名：**変更しない（別名は残す）**
  - 別名はパーサーの分岐に`||`がいくつかあるだけで、他のコードを複雑にしておらず、今の形で使える（DR-12の基準）。パーサーが1180行あるのはDSL全体の手書き解析のためで、別名のためではない。HLSLやUnityに慣れた人がどの綴りで書いても通る方が親切
  - 綴りを揃えたくなったら、パーサーで制限せず、Editorの新規作成の雛形と同梱ファイルの書き方で揃える
- 論点2 `InsertInstanceId`：**当面は残し、エントリー関数の書き方の制約を正本に書く**
  - 制約：エントリー関数はPassのソースに直接定義し、マクロや`#if`で定義を作らない。字句だけで定義を1つに決められない書き方は、黙って誤らずエラーで止まる（同名の定義が複数あればエラー）
  - ラッパー関数を生成する方式は、PSへIDを渡すためにVSの出力構造体を書き換える必要があり、字句の解析が減らないため採らない
  - 検討メモ（決定ではない）：Unityのような完全マクロ方式への移行も検討の余地がある。懸念は、PSでインスタンスデータを使うとき、全3Dが自動でインスタンシングされる設計なのに、手書きのマクロが「インスタンシングを設定したシェーダー」のように見えること。「全部自動でインスタンシングされる」性質は残したい
  - 正本の反映先：[InstancedStruct](Design/Graphics/InstancedStruct.md)のID転送の節

### DR-17 Script向けヘッダーと境界型の置き場所

**現状と根拠**

- `GameCore/Include/H_Script.h`がグローバルスコープで`using namespace HestiaGame;`を行い、SandboxのScriptはこれに依存する。[C++ Script](Design/GameRuntime/CppScript.md)は既定の型を`HestiaGame`内とし、このusingを契約として記載していない。
- `ApplicationAPI.h`はDLL境界の共有型だが`Application/Include`にある（`AGENTS.md`は共有型を`Hestia`側に置くと定める）。
- GameCoreのAsset FacadeがEngineの生ポインタ`Hestia::Material*`を保持し、`Transform`は`Matrix4x4_SIMD`で受け渡す（[API構成](Design/GameRuntime/APIArchitecture.md)で整理予定）。

**決定が必要なポイント**：Script作者向けの名前空間の契約、共有型の配置。

**決定（2026-12-20）**

- 論点1 `H_Script.h`の`using namespace HestiaGame;`：**契約として[C++ Script](Design/GameRuntime/CppScript.md)に書く。** `H_Script.h`はScriptのファイルと生成ファイルだけがincludeする一括ヘッダーで、`HestiaGame`の名前を修飾なしで使えるようにする。名前がぶつかったら修飾して解決する。Engine側からはincludeしない
- 論点2 境界のテーブルの置き場所：**テーブルは実装する側の`<プロジェクト>/Include/API/`に置く**
  - `Application/Include/API/ApplicationAPI.h`（Engine→App）、`GameCore/Include/API/GameRuntimeAPI.h`（Engine→Game）、`Engine/Include/API/`は`EngineAPI.h`・`GameEngineAPI.h`と各API・共有の型（`EntityHandle`、`AssetTypes`など）
  - 規則：`Include/API/`には境界の型だけを置き、他のプロジェクトの`Include/API/`以外をincludeしない。フォルダ単位では双方向の依存になる（AppとEngineは今すでにそう）が、互いの内部（Engineの中身やGameCoreの`Runtime/`など）には触れない
  - ヘッダーだけの依存なので、リンク・ビルド順・実行時の接続（`GetGameRuntimeAPI`）・ABIの照合は変わらない。SDKはすでにGameCoreのヘッダーを含む
  - 今の`GameCore/Include/API/`（`GameAssets.h`などScript向けのFacade）は`GameCore/Include/Facade/`へ改名する（`ECSFacade/`はそのまま）
  - `DllAPI.h`の`HESTIA_GAME_API`はGameCore側の`Include/API/`へ分ける
- 論点3 Scriptに見える境界の型
  - `Transform`の`GetWorldMatrix`／`SetWorldMatrix`の公開面は通常型の`Matrix4x4`にし、変換はGameCoreのFacadeで行う。DLLのテーブルの中はSIMD型のままでよい。変換は128ビットのロード／ストア4回で、DLLの間接呼び出しとEngine側でのEntityの解決に比べて無視できる。位置と回転はすでに通常型で受け渡している。Script側で行列計算が多い場合は、1回だけSIMD型に読み込み、計算後に1回だけ戻す
  - AssetのFacadeが持つ`Hestia::Material*`は、Engineへ返すだけの不透明なポインターとして今のまま使う。DR-07のAssetのアンロードの導入時に、Handleだけを持つ形へ移す
- 正本の反映先：[API構成](Design/GameRuntime/APIArchitecture.md)の境界の配置、[Game.dll](Design/GameRuntime/GameDLL.md)、[SDK仕様](Design/SDK/Specification.md)、[C++ Script](Design/GameRuntime/CppScript.md)

### DR-18 Logキューの構成と待機

**現状と根拠**

- `LogSystem::Run`は受付中、待機なしで`TransferPending`／`Drain`／`Process`を繰り返す。`Log`配下にwait・sleep・condition_variableがない。Editor／Development構成で常時CPU 1コアを使う可能性がある（コード読解による推定、未計測）。
- 2面のpendingキュー・別キュー・件数のatomicという構成は、ログキューとしては過剰。
- `LogSystem::s_instance`は二重初期化の防止にしか使わず、`Logger::s_instance`と役割が重なる。

**選択肢**：condition_variableによる待機、単一のロック付きキューへの簡略化。

**決定が必要なポイント**：修正は挙動変更のため、計測と合わせて扱う。

**決定（2026-12-20）**：**ロック付きのキュー1つと、condition_variableで待機する専用スレッドにする**

- 空回りはコードから確実：`LogSystem::Run`は受付中に待機せず回り続ける（Logのコードにwait・sleep・condition_variableがない）。確認するならタスクマネージャーでLogスレッドの使用率を見る
- キュー：`std::vector<LogEntry>`1つと`std::mutex`・`std::condition_variable`。`Push`はロックして追加し`notify_one`する（容量超過は今と同じく捨てる）。ログスレッドは「空でない、または閉じた」まで待ち、ロックの中で作業用の配列と`swap`して取り出し、ロックの外でファイルへ書く。閉じていて空なら終わる。ダブルバッファ（`m_pending[2]`）・出力待ちキュー（`m_queue`）・`m_bufferedCount`の3段をなくす
- `Finalize`は閉じて`notify`し`join`するだけにする。残りの出し切りはログスレッドが行い、`Finalize`内の重複したループをなくす
- DR-09の`Fatal`の同期書き出し：自分の記録を積んだあと、ログスレッドがそこまで書き終えたことを上限時間付き（例：1秒）で待ってから、ダイアログを出して終了する。ログスレッド自身が`Fatal`を呼んだ場合は、待たずにその場で書く。ファイルへの書き込みは1つのスレッドに限る
- `LogSystem::s_instance`はなくす（DR-02により二重初期化はEngineの起動順で起きない。`assert`で足りる）
- JobSystemとの関係：キューの形は、取り出す側が専用スレッドでもフレーム末尾のJobでも同じ。ログはフレームが止まったとき（ハング・長い読み込み）、起動・終了中、`Fatal`でも書き出せることが重要なため、JobSystemの導入後も専用スレッドのままにするのが望ましい。取り出す側をJobへ変えるかは、JobSystemの設計時に改めて判断する

### DR-19テスト基盤

**現状と根拠**

- Test構成でEditorコマンドの.cppと`ProfilerDetailsBuilder.cpp`をビルドし、ECS／Scene側に`HESTIA_EDITOR || HESTIA_TEST`のAPIを要求する（DR-01）。
- `RunTests.ps1`はテストプロセスがクラッシュしてXMLがないと件数を0と報告する。
- `LogSystemTest`が`Results/LogSystem-*`を作ったまま残す。
- `Test/Support`・`Test/Data`は空のプレースホルダーで、`Test/README.md`の説明と実態が合わない。

**決定が必要なポイント**：Stage 3のテスト構成（Editorのテストを含めるか、Editor構成で別途テストするか）。

**決定（2026-12-20）**

- 論点1 Test構成：**「Editorの機能＋テスト」にする（`HESTIA_EDITOR`も有効にする）**。Editorのコマンド・Inspector・Profilerの詳細を含めてテストし、個別の.cppを拾う特別扱いと`HESTIA_EDITOR || HESTIA_TEST`の条件をなくす（DR-01論点2で前提は整った）。Development／Shippingはビルドとsmokeで確かめ、Editorにだけある`#if`の「無い側」はビルドで確かめる
- 論点2 Stage 3で直す不備
  - `RunTests.ps1`：テストプロセスがクラッシュしてXMLがない場合は、件数0ではなく失敗として報告する
  - `LogSystemTest`：テスト用の一時フォルダーを使い、終了時に消す（`Results/LogSystem-*`を残さない）
  - Test構成でも`HestiaPaths.txt`を生成する（Engineを作るテスト4件の失敗の原因）。Stage 3で変更：Engineの生成にはAppのWindowが要りテストから作れないため、4件を削除してsmokeで確かめることにし、生成は入れていない
  - `Test/Support`・`Test/Data`は使う予定がなければ消し、`Test/README.md`を実態に合わせる
  - DR-09の`Fatal`の経路はdeath test（`EXPECT_DEATH`）で書く
  - smoke：Development構成で期待しているログ「GameRuntime initialized」（Stage 1より前に削除済み）を実態に合わせ、Editor構成で`EditorIcon/`を配置する

### DR-20設計書の陳腐化と矛盾

- [GraphicsPerformanceNotes](GraphicsPerformanceNotes.md)が撤去済みの仕組み（TextureManager、文字列キーのmap、`Submit`）を前提にしている。
- [Editor](Design/Editor.md)の状態遷移表に、実装済みの`clearHierarchySelection`列とAssetBrowser行がない。
- [Inspector](Design/Editor/Inspector.md)と[DesignPrinciples](DesignPrinciples.md)の矛盾（DR-01）。
- [C++ Script](Design/GameRuntime/CppScript.md)は他Scriptを`GeneratedScript/Scripts/...`でincludeすると書くが、Sandboxは`Gameplay/...generated.h`を使う。
- [SkyDome](Design/SkyDome.md)と[Graphicsの実装仕様](Implementation/Graphics/README.md)が、Stage 1で削除した`DX12Backend::BeginDraw`／`Draw`／`EndDraw`の流れを前提に書かれている。現行は`RenderFrame`→`BeginFrameInternal`→`RecordView`→`EndFrameInternal`。

**Stage 1で保留した、Docsの記述と連動する削除候補**

本番での参照はないが、設計書・実装仕様書に契約や根拠リンクとして記載があるため、Docsの修正と同時に扱う。

| 候補 | 現状 | 連動するDocs |
| --- | --- | --- |
| `ECSSystem::SerializeEntity` | 呼び出し元なし。内部は`ECSWorld::SerializeEntity`を直接使う | [Componentのシリアライズ](Design/Serialize/ComponentSerialization.md) |
| `TransformProcess::GetParent`／`GetChildren`／`GetAllHierarchy`／`CollectRoots` | `GetParent`は宣言のみで定義なし。他は`EntityHierarchy`への1行転送で、呼び出し側は`EntityHierarchy`を直接使う | [Transform](Design/Transform.md)の「親子関係を読むときは`TransformProcess`を通す」 |
| `MoveTransform` | 参照なし（コメント上はTest用Process） | [InstancingBenchmark](Implementation/ECSProcess/InstancingBenchmark.md) |
| `DXMesh::vertexCount` | 書き込みのみで読まれない | [RenderWorld](Design/Graphics/RenderWorld.md)のコード例 |
| `RenderTarget`の`colorFormat`／`depthFormat`／`arraySize` | 既定値以外で生成されず、PSOは`R8G8B8A8`と`D24`固定。既定以外を与えるとPSOと食い違う | [RenderThread](Design/Graphics/RenderThread.md)の`RenderTarget`の2層管理 |
| `InspectorBuilder::DropAsset`の`editor`／`clearable`引数 | 全呼び出しが型だけを渡す | [Inspector](Design/Editor/Inspector.md)のアセット参照欄 |
| `MeshRenderer::RendererSettings` | 空の構造体で未使用 | [MeshRenderer](Implementation/ECSProcess/MeshRenderer.md) |
| `SkyRenderPass` | static関数1つのクラスで、呼び出しは`ForwardRenderPass`の1箇所だけ。Forward側の無名関数へ畳める（約40行、2ファイル減） | [Profiler](Design/Profiler.md)のGPU区間名、[SkyDome](Design/SkyDome.md)の記録順 |
| `TimeSystem`のstatic窓口の説明 | Stage 1のB3で、本番未使用のstatic Getter 6本を削除した（`TotalTime`だけ残る） | [Timeの実装仕様](Implementation/Time/README.md)に記述がないか確認する |

**決定（2026-12-20）**

- 設計書の陳腐化と矛盾（上の箇条）は、全DRの決定後に行う`Docs/Design/`の一括更新で直す
- 保留した削除候補
  - 消す：`ECSSystem::SerializeEntity`（DR-03でECSは保存形式を知らない）、`MoveTransform`、`DXMesh::vertexCount`、`MeshRenderer::RendererSettings`、`RenderTarget`の`colorFormat`／`depthFormat`／`arraySize`（既定以外はPSOと食い違い今の形では使えない。DR-07のRenderTexture導入時にPSOと一緒に作る）、`InspectorBuilder::DropAsset`の`editor`／`clearable`引数（DR-11論点3の作り直しで外す）
  - `SkyRenderPass`は`ForwardRenderPass`内の関数へ畳む（DR-06で汎用の背景Passになる）。ProfilerのGPU区間名「Sky」は「Background」に改名する
  - `TimeSystem`のstatic窓口の説明は、一括更新でTimeの実装仕様に残っていないか確認する
- 親子関係の入口：**読み取りは`EntityHierarchy`を唯一の入口にし、変更は空間ごとのProcess（3Dは`TransformProcess::SetParent`／`SetStatic`、UIは`UITransformProcess::SetParent`）にする**
  - 親子の構造は3DとUIの共通の土台で、付け替え時の座標の保ち方（3Dの`KeepWorld`、UIの矩形）とStaticの不変条件は空間ごとに違う。`EntityHierarchy`にモード付きの`SetParent`や`SetStatic`を持たせる案は、共通の土台が3DとUIの両方に依存する逆向きの形になるため採らない
  - `TransformProcess`の読み取りの転送（`GetChildren`・`GetAllHierarchy`・`CollectRoots`と、定義のない`GetParent`）は消す。`EntityHierarchy`の構造だけの付け替えは2つのProcessからだけ使い、外から直接呼ばない（座標の保持と不変条件を飛ばすため）
  - DR-03・DR-10の決定はそのまま。TransformのAPIのテーブルの`GetParent`／`GetChildren`だけは`EntityHierarchy`へ対応付ける。`EntityHierarchy::SetParent`が受け取る`ECSWorld&`は、DR-03に従いECSの公開APIで書き直す
  - 正本の反映先：[Transform](Design/Transform.md)の「親子関係を読むときは`TransformProcess`を通す」を「読み取りは`EntityHierarchy`、変更は空間ごとのProcess」に書き直す

### DR-21設計書に契約がある本番未使用API

**現状と根拠**

- `Material`の型別Set／Get 40関数（約300行）。本番で使うのは`DX12Resources.cpp`の`GetTexture(name)`だけで、残りはテストだけが使う。[MaterialShader](Design/MaterialShader.md)が「型別のSetter／Getterでアクセスする」と定める。
- `InstancePropertyBlock`の型別Setter 18本と`Remove(name)`（約40行）。本番は`SetProperty`だけを使い、型別Setterは`RenderWorldTests`だけが使う。[InstancedStruct](Design/Graphics/InstancedStruct.md)に契約として記載。
- `AssetSystem::Register(std::string_view, T*)`は生ポインタで所有権を受け取り、`Register<Texture>`は必ず失敗するのに`AssetAPI`テーブルに登録されている。GameCoreのFacadeは呼んでいない。

**既存設計書との関係**：[未決事項](OpenDecisions.md)の「GameからのMaterial作成・Property操作」。

**決定が必要なポイント**：Gameに公開するMaterial操作を決めた時点で、型別APIを残すか`SetProperty`に一本化するかを決める。

**決定（2026-12-20）**：**Engine側はvariantの1本にし、Scriptに見える部分は型別にしてGameのFacadeにだけ置く**

- Engine側：`Material`の型別のSet／Get（47関数）と、`InstancePropertyBlock`の型別のSetter 18本・`Remove(name)`を消す。残すのは`SetProperty`／`FindPropertyValue`（DR-01でEngine内に公開すると決めたもの）・`GetPropertyOr<T>`と、`InstancePropertyBlock`の`SetProperty`／`Remove(id)`／`Clear`／`IsEmpty`／`GetOverrides`（本番の経路）。Engine内では値をそのまま渡せばvariantへ暗黙に変換されるので、書き心地は変わらない。`DX12Resources`の`GetTexture(name)`は`GetPropertyOr<AssetHandle<Texture>>`に置き換える
- **GameのFacadeでScriptに見える部分は型別にする。** `HestiaGame::Material`はすでに型別（`SetFloat`・`SetFloat3`・`SetColor`・`SetTexture`など）。`HestiaGame::MeshRenderer`の`SetInstanceProperty(id／name, const MaterialPropertyValue&)`はvariantがScriptに見えているので、Materialと同じ命名の型別の関数（`SetInstanceFloat`・`SetInstanceFloat3`・`SetInstanceColor`など）に置き換える。`RemoveInstanceProperty`・`ClearInstanceProperties`は残す。DLLのテーブルの中はvariantのままでよい（DR-01の「Game側にvariantを露出させない」と一致）
- [未決事項](OpenDecisions.md)の「GameからのMaterial作成・Property操作」は決めない。ここで決めたのはEngine内のAPIの形と、すでにGameに公開している操作の見せ方だけ
- 正本の反映先：[MaterialShader](Design/MaterialShader.md)の「型別のSetter／Getter」、[InstancedStruct](Design/Graphics/InstancedStruct.md)の`InstancePropertyBlock`の契約、[Asset Facade](Design/Asset/AssetFacade.md)とMeshRendererのFacadeの記述。型別APIを使うテスト（MaterialTests・RenderWorldTestsなど）はStage 3で直す

## Stage 1で見送った整理候補

設計変更は不要だが、挙動の同一性を静的に確かめきれない、設計書に名前が書かれている、またはStage 2で書き直す範囲と重なるため見送った候補。Stage 2の書き直しで一緒に扱う。

| 候補 | 見送った理由 | 関連 |
| --- | --- | --- |
| `DX12Resources::UploadContextPool`の`GetFreeIndex`と`GetResetCommandList`を1関数にまとめる | Fence値を払い出す順序が失敗時に変わる | DR-06 |
| `ForwardRenderPass::Sort`と`ShadowPass::Sort`のバッチ化ループの共通化 | 結合条件が異なり、共通化すると条件を渡す抽象が増える | DR-08 |
| `RenderWorld`のStatic再パック（`UpsertStatic`と`CollectVisible`）の共通化 | 未着手の[WorldBounds移行](../.agents/handoff/WorldBoundsECS.md)と同じ範囲 | DR-08 |
| `BeginFrameInternal`の`MAX_DRAW_COUNT`再検査（提出側と`>`・`>=`が不一致） | 境界値の挙動が変わる | DR-08 |
| `EntityAPI`の文字列検証、`ECSWorld::SetName`／`SetTag`、名前・タグ検索の走査の共通化 | 正味の削減が数行で、テンプレートなど新しい抽象が増える | DR-03・DR-10 |
| `LogAPI`／`AssetAPI`の`Initialize`引数とEngineの初期化フラグ | API表の作り方の統一と一体 | DR-10 |
| `DuplicateEntitiesCmd`と`PasteEntitiesCmd`の統合 | [Hierarchy](Design/Editor/Hierarchy.md)がコマンド名と挙動を契約として定める | DR-11 |
| `EditorCommandHistory::EnqueueMaterialEdit`の汎用化（friend撤去） | 履歴が具象コマンドを知る構造の見直しと一体 | DR-11 |
| Profilerのタイムライン描画（`GpuModule::DrawTimeline`と`ProfilerCpuDetails::DrawTimeline`）の共通化 | ImGuiの操作感をGUIなしで確かめられない | DR-14 |
| `InspectorWindow`の`DrawScriptVector`と`InspectorUI`のセル配置の共通化、Hierarchyのドロップ処理の重複 | 値編集ウィジェット3系統の一本化と一体 | DR-11 |
| `GameCodeGenerator`の`WriteChanged`を`WinFileSystem::WriteFile`へ委譲 | 親フォルダの作成とエラー通知の経路が変わる | DR-04 |
| SIMD型の`Storage` unionの共通化 | Math構成の判断で未使用型ごと消える可能性がある | DR-12 |
| `ProfilerConfig.h`で、各所にある`HESTIA_TEST`との論理和をまとめる | Test構成でTimestampを実行時に有効化する構造と等価にならない | DR-19 |
| GameCoreのガード名（`_HESTIA_GAME_*`）の規約化 | 規約どおりだとEngineのガード名と衝突する | DR-13 |
| `Engine/Include/API`などGameCore・App・Toolsから読まれるヘッダーのinclude形式 | include方針が未決 | DR-13 |

## 動作上の不具合の疑い

Stage 1の調査とコメント追加の過程で、コード読解から見つけた疑い。挙動が変わるため、リファクタとは分けて修正する。実行や計測で確かめていないものは「未確認」とする。

| 箇所 | 内容 | 影響と頻度 | 関連 |
| --- | --- | --- | --- |
| `LogSystem::Run` | 受付中に待機せずループする。Editor／Development構成でCPU 1コアを使い続ける可能性（未計測） | 常時、性能 | DR-18 |
| `SceneSystem::CheckScene` | `ClearSceneEntities`の後に`InstantiateScene`か`RestoreHierarchyScripts`が失敗すると、Worldが空か途中のまま`s_currentSceneGuid`と`s_settings`は旧Sceneに残る。続けて保存すると旧Sceneのファイルを壊れたWorldで上書きする | 中、Scriptの付与失敗などで起き得る | DR-03・DR-15 |
| `DX12Presentation::EnsureShadowMap`・`EnsureColorTarget` | 作成途中の失敗で確保済みのDSV・RTVスロットを返さない。`EnsureShadowMap`は毎フレーム再試行するためDSVが枯渇し、毎フレームMessageBoxを出す | 低、SRVヒープ枯渇など | DR-07 |
| `DX12Resources::UploadTextureResource` | `desc.mipLevels`でTextureとSRVを作るが、転送するのはsubresource 0だけ。`mipLevels > 1`ではmip 1以降が未初期化 | 低、現行のLoaderがmip 1以外を渡すかは未確認 | DR-06 |
| PSOと描画先のフォーマット | `DX12MaterialPipeline`はRTVを`R8G8B8A8_UNORM`、DSVを`D24_UNORM_S8_UINT`に固定する。`RenderTarget`に既定以外のフォーマットを渡すと不一致になる | 現状は既定以外の利用なし | DR-08、Docs連動の保留候補 |
| `GraphicsSystem::ResizeScreen`・`RenderTarget::Resize` | レンダースレッド起動後は再作成を待たずに`true`を返すため、`@return`の「反映失敗でfalse」と食い違う | 契約の記述 | DR-06 |
| `Editor::ProcessFileActions` | ビルド中やPlay中に未保存のMaterialがある状態で終了確認の「Save」を選ぶと、`Save()`が何もせず、表示なしで終了が中止される | 低 | DR-11 |
| `Application::Run`の固定更新 | `FixedUpdate`の回数に上限がなく、長い停止の後に大量に回る。`SetFixedDeltaTime`は値を検証せず、0以下で無限ループになる | 低、デバッガ停止の後など | 未決事項「GameからApplicationへの操作」 |
| `Profiler::Shutdown` | `thread_local`の`g_context`は呼び出したスレッドの分しか外れない。同じRenderスレッドでShutdownとInitializeを跨ぐと解放済みのContextを指す | 「Render Thread停止後」の契約内なら起きない | DR-14 |
| `AssetAccess::MaterialOperations`（GameCore） | `s_api`をnull確認せずに参照する。`Unbind`後に保持していたMaterial Facadeを使うとnull参照 | 低 | DR-02 |
| `AssetLoader<Material>::Load` | Property名をハッシュで引き、名前の一致を確かめない。ハッシュが衝突する別名を受理し得る | 極めて低 | DR-16 |
| Sceneの`skyMaterial`省略 | 省略したSceneを読むと既定MaterialのGUIDが`s_settings`に入り、次の保存で明示GUIDとして書かれる | 低、ファイル差分 | DR-15 |
| `DXMaterialShaderCompiler` | `static DXCCompiler`はスレッドセーフでない（並行呼び出しの有無は未確認）。ShadingModelの検査は全Passに効くが、メッセージは「Forward Pass」 | 低 | DR-16 |
| ProfilerのGPUの凡例 | Editorの画面で、GPUの行の凡例の値がすべて`nan ms`になっている（グラフ自体は描かれている）。選択中のフレームにGPUの計測値がないときの0÷0などが疑われる。コードは未確認（2026-12-20のスクリーンショットで観測） | 表示のみ | DR-14 |

## 推奨する検討順

1. DR-01（Editor依存）とDR-13（include方針）：下位Systemの境界とTest構成の前提になる。
2. DR-02（s_instance）とDR-03（ECSSystem）：DR-01の結果でECSの公開APIが決まる。
3. DR-04（Engineホスト）とDR-10（APIテーブル）：DR-01・DR-02の後にEngineの所有構造を確定する。
4. DR-05・DR-06・DR-07（AssetとCPU／GPU境界）：アンロード要件と合わせて決める。
5. DR-08（Graphics内部）：DR-06・DR-07の後。
6. DR-09（例外方針）：DR-10と同時に境界の契約として決める。
7. DR-11・DR-14（Editor内部・Profiler）：DR-01の後。
8. DR-12・DR-17・DR-21（SDK公開範囲）：SDK契約としてまとめて決める。
9. DR-15・DR-16・DR-18・DR-19・DR-20：独立して決められる。DR-18は挙動に影響するため早めに計測する。

**検討の状況（2026-12-20）**：DR-01〜DR-21の決定がすべて揃った。次は決定を`Docs/Design/`などの正本へ一括で反映し、その後に実装を変更する。「動作上の不具合の疑い」の扱いは次のとおり。

- 決定で解消・修正方針が決まったもの：`LogSystem::Run`（DR-18）、`SceneSystem::CheckScene`（DR-15論点4）、作成途中の失敗でスロットを返さない（DR-09でDX12の失敗は`Fatal`）、PSOと描画先のフォーマット（DR-20で`RenderTarget`のフォーマット指定を削除）、`ResizeScreen`の`@return`（DR-06論点1で常にコマンド経路になるため契約を書き直す）、`AssetAccess::MaterialOperations`のnull参照（DR-02の`Detail::Engine()`のassert）、Sceneの`skyMaterial`省略（DR-06で`SceneSettings`を撤去）
- 実装時に個別に直すもの：`UploadTextureResource`のmip、`Editor::ProcessFileActions`の終了中止、`Profiler::Shutdown`の`thread_local`（契約の明記）、`AssetLoader<Material>::Load`のハッシュ衝突、`DXMaterialShaderCompiler`のスレッド安全性とメッセージ、ProfilerのGPUの凡例の`nan`
- 未決事項に関わるため決めないもの：`Application::Run`の固定更新の上限（[未決事項](OpenDecisions.md)の「GameからApplicationへの操作」）

**実装の状況（2026-12-20）**：上の2つのうち、「決定で解消・修正方針が決まったもの」と「実装時に個別に直すもの」は、Stage 2の実装ですべて対応した。`Application::Run`の固定更新だけが未決事項に残る。

## 保留中のテストRed台帳

Stage 1・Stage 2でRedまたはビルドエラーになった有効なテストを記録し、Stage 3でまとめて解消する。Stage 1開始前から失敗していたテストも区別して記録する。

**Stage 3の結果（2026-12-20）**：下の表のRedはすべて解消した。`RunTests.ps1`で173件がPassし、smoke（Editor・Development・Shippingの全ケース）、`RunGameCodeGeneratorTests.ps1`、`RunTransformFacadeConsumer.ps1`もPassした。表の「Stage 3での扱い」から変えたものは次のとおり。

- Engineを丸ごと生成するテスト（`EngineAPI`の生成・再生成の2件、`TimeIntegration.EngineCallbacksUpdateOwnedClock`、`LogSystemTest.EngineConnectsLoggerAndDestroyFlushesBeforeDisconnecting`）は削除し、Engineの生成から終了まではsmokeで確かめる。Windowを渡す`ApplicationAPI`はAppだけが組み立てるため、テストからは作れない。
- `assert`の前提違反を試すテストは、`EXPECT_DEBUG_DEATH`にせず削除した。表に漏れていた`EngineAPI.CreateRejectsNullApplicationAPI`も同じ扱いにした。
- `DX12GpuTimestampSmokeTests.DrawsWithZeroTimestampFrequency`は削除した。Test構成がEditorを含むためGPU計測は常に有効になり、Timestampを切るテスト用の分岐を撤去した。Timestampなしの経路は、Development・Shippingのビルドとsmokeで通る。
- `TransformCacheProcess`の行の「`ConfigureChunkSize`で指定する」は誤りだった（private）。既定の容量のまま、Chunkをまたぐ数のEntityを作って確かめる。
- Facadeの単体確認で、`GameCore/Include/ECSFacade/Transform.h`がヘッダー単体ではリンクできない不具合（B5で混入）が見つかったため直した。

| テスト | 種別 | 原因 | Stage 3での扱い |
| --- | --- | --- | --- |
| `SceneStartup.GeneratesCubesWithSharedInstancedMaterialWithoutRendering` | Fail（SEH 0xc0000005、Stage 1開始前から） | 単独実行ではPass。`AssetGraphicsFixture`の後に実行したときだけ再現する。Fixtureが`TearDown`で`CoUninitialize`した後も、DirectXTexがプロセス全体で保持するWICファクトリを使い回してAVになる可能性が高い（テスト間のCOM状態汚染、faulting addressは未採取）。SEH後にC++デストラクタが走らず、`TimeSystem`などの`s_instance`が残って後続テストがabortする | B3で削除済み。同じCOM状態の汚染は他のテストでも起こり得るため、COM初期化をgtestのEnvironmentで1回にする修正はStage 3で行う |
| `EngineAPI.CreatedEngineAcceptsCallbacksAndCanBeDestroyed`・`EngineAPI.EngineCanBeRecreatedAfterDestruction` | Fail（Stage 1開始前から） | `Engine.cpp`の`ReadRootPaths`が必須になった一方、`HestiaPaths.txt`を生成する`Props/Hestia_RuntimePaths.targets`をTest構成が取り込んでいない。生成しても既定の`ApplicationAPI`はWindowを持たず、Graphics初期化で失敗する見込み（未検証） | 書き直し。Engine生成テストの契約（Window・パス・Graphics）をStage 2の結果に合わせて決める |
| `TimeIntegration.EngineCallbacksUpdateOwnedClock` | Fail（Stage 1開始前から） | 同上 | 書き直し |
| `LogSystemTest.EngineConnectsLoggerAndDestroyFlushesBeforeDisconnecting` | Fail（Stage 1開始前から） | 同上。加えてテストは`current_path()/Logs`を走査するが、Engineは`../Logs`に書く | 書き直し |
| `LogSystemTest.FinalizeAfterConcurrentProducersSavesEveryAcceptedRecord` | Fail（Stage 1開始前から） | 期待値の誤り。1レコードはヘッダー行と本文行の2行で、256レコードはすべて一意に出力されている（本番の不具合ではない） | 書き直し。期待値を`256 * 2`にする |
| `Test/RunGameCodeGeneratorTests.ps1` | Fail（Stage 1のB2から） | 旧形式`SCRIPT_TYPE HestiaGame::Spin`（空白区切り）の受け付けを削除した。`SCRIPT_TYPE(HestiaGame::Spin)`に置き換えた複製では、残りの検証項目がすべてPassすることを確認済み | 書き直し。入力を`SCRIPT_TYPE(Type)`形式にする |
| `ECSFixture`の20件（`TagChangesSignatureWithoutAllocatingAColumn`ほか）、`ProfilerEcsStatsTests.CountsCommittedChangesAndResetsEventsAfterSubmission`、補助`CreateDuringProcess`・`CancelPendingDuringProcess` | ビルドエラー（Stage 1のB3から） | テスト専用だった`ECSWorld::CreateEntity()`（引数なし。空間型の検証を通らない）と、`ECSWorld`コンストラクタの`chunkByteSize`引数を削除した | 書き直し。`CreateEntity(componentTypes)`か`ECSSystem`経由の生成へ移す。ECSの公開APIはDR-03の結果に合わせる |
| `TransformCacheProcess.QueriesOnlyWorldMatricesAcrossChunks` | ビルドエラー（B3から） | 同上（`chunkByteSize`引数と引数なし`CreateEntity`） | 書き直し。Chunk容量は`ConfigureChunkSize`で指定する |
| `TimeSystem`の5件（`AccumulatesScaledAndUnscaledFrameTime`ほか）、`TimeIntegration.EngineCallbacksUpdateOwnedClock` | ビルドエラー（B3から） | 本番で使われていなかった`TimeSystem`のstatic Getter 6本（`DeltaTime`ほか、`TotalTime`以外）を削除した | 書き直し。`TimeAPI`またはインスタンスの`TimeData`から検証する |
| `ProfilerDetailsBuilderTests`の3件 | ビルドエラー（B3から） | 内部処理の`ResetTimeline`・`AppendTimelineFrame`・スレッド指定の`Sort`をprivateにした | 書き直し。`PrepareTimeline`・`UpdateTimelineView`・`Sort(column, ascending)`の公開契約で検証する |
| `SceneSerialization`の3件、`GameRuntimeTests.SceneSaveCanReloadImmediatelyAndReplacesTheWorld` | ビルドエラー（B3から） | テスト専用だった`EntityYamlReader::LoadScene`を削除した | 書き直し。`LoadSceneSnapshot`の`roots`で検証する |
| `Test/Smoke/RunGameDllSmoke.ps1`のEditor 3ケースとDevelopmentの`normal`・`core-probe` | Fail（Stage 1開始前から） | Developmentは期待するログ`GameRuntime initialized`・`GameRuntime finalized`がEngineから削除済み（`a2aa0ec`）。Appはゲームを実行して正常終了している。Editorは実行フォルダへ`EditorIcon/`をコピーしないため、AssetBrowserのアイコン読み込みでEngine初期化に失敗する。A2以降、この失敗は`Fatal`のダイアログで止まるため、スクリプトのタイムアウトまで待つ。Development・Shippingの`missing-dll`・`missing-export`も、終了コード`-1`の期待に対し、A2以降は`Fatal`のダイアログで止まり、閉じると終了コード`1`になる（Fatalの本文はログに残る） | 書き直し。期待ログと実行ファイル一式をStage 2後の契約に合わせる |
| `LogStorageTest`の6件（`CapacityCoversEveryQueueAndTransfersKeepAcceptanceOrder`ほか）、`MaterialShaderLoaderTest`のFixture | ビルドエラー（Stage 2のA1から） | DR-18で`LogStorage`（2面のpending・出力待ちqueue・`TransferPending`／`Drain`）を`LogSystem`内のロック付きキュー1つへ畳み、`Logger`をインスタンスのない`static`窓口（`Logger::Connect`）にした | 書き直し。記録の受け取りは`LogSystem::Initialize(settings)`で一時ファイルへ出してファイルの内容で確かめるか、Stage 3で検証用の接続方法を決める |
| `LogSystemTest.InvalidSettingsAndOpenFailureLeaveSystemReusable`・`DoubleInitializeDoesNotChangeActiveOutputAndOtherSystemCannotRegister`・`LoggerRegistrationFailureRollsBackThreadAndOutput` | ビルドエラー（A1から） | `LogSettings::drainCount`を削除し、`storageCapacity`を`queueCapacity`へ改名した。不正な設定と二重初期化は`assert`、出力先を開けない場合は`Fatal`になり、巻き戻しの契約はなくなった | 削除または書き直し。開けない出力先の`Fatal`はdeath testで確かめる |
| `LogSystemTest.FinalizeSavesAllRecordsInOrderAndAppendsWithoutLosingCallSite` | ビルドエラー（A1から）。直してもプロセスが終了する | 設定の改名に加え、`Logger::Fatal`が`[[noreturn]]`でプロセスを終了するようになった | 書き直し。`Fatal`の記録はdeath testの子プロセスでファイルに書かれることを確かめる |
| `AssetTests`・`AssetGraphicsTests`・`ECSTests`・`GameRuntimeTests`・`RenderWorldTests`・`TransformTests`で、`AssetDB`／`AssetSystem`／`ECSSystem`／`ECSWorld`の`Initialize`を`ASSERT_TRUE`／`EXPECT_TRUE`で包む箇所 | ビルドエラー（Stage 2のA2から） | DR-09で回復しない初期化を`void`にした（失敗は`Fatal`、前提は`assert`） | 書き直し。戻り値の確認を外し、そのまま呼ぶ |
| `AssetDB.RejectsUnknownMetadataVersionBeforeCreatingMissingMetadata`・`AssetDB.RejectsInvalidMetadataAndDuplicateGuids` | ビルドエラー（A2から）。直しても期待が逆 | `.meta`の不正・GUIDの重複は初期化の失敗ではなく、その項目（重複は重複したすべて）を除いて`Error`を記録し続けるようにした。不足分の`.meta`も他の項目の不正に関係なく作る | 書き直し。除かれた項目が`FindByGuid`／`FindByPath`で見つからないことと、正しい項目は登録されることを確かめる |
| `AssetSystem.RejectsNullGraphicsAndSecondActiveInstance`・`ECSSystem.InitializesDefaultsAndCanFinalizeMoreThanOnce` | ビルドエラー（A2から） | null Graphics・二重の稼働・不正なChunk容量は`assert`の契約違反になった | 削除するか、`EXPECT_DEBUG_DEATH`で`assert`を確かめる |
| `AssetGraphicsFixture`（`GraphicsSystem::Initialize`を`ASSERT_TRUE`で包む）、`DX12GpuTimestampSmokeTests`のFixture（`ASSERT_TRUE(backend->WaitForGPU())`） | ビルドエラー（Stage 2のA3から） | DR-09でGraphicsの初期化と`WaitForGPU`を`void`にした（D3D12／DXGIの失敗は`CheckDX12Result`で`Fatal`） | 書き直し。戻り値の確認を外す |
| `ECSFixture.ConstructionFailureLeavesSourceEntityUnchanged`・`ECSFixture.ProcessExceptionStopsCurrentRun` | Fail（Stage 2のA4から。ECSFixtureはStage 1のB3からビルドエラー） | DR-09でECSの例外境界（Componentの構築失敗の巻き戻し、Processの例外の記録とRunの中断）を撤去した。例外は`std::set_terminate`の報告で終了する | 削除。必要ならdeath testで「例外で終了する」ことだけを確かめる |
| `TimeTests`のTimeAPIの1件、`LogSystemTest`のFixture（`LogAPI::Initialize`）、`GameRuntimeTests`のFixture（`SceneAPI::Get`・`InputSystem::GetAPI`）、`AssetAPI`を`Initialize`で接続するFixture（`AssetGraphicsFixture`・`GameRuntimeTests`） | ビルドエラー（Stage 2のB2から） | DR-10でAPIテーブルを状態を持たない構造体にし、`Create<名前>API()`で組み立てるようにした（`Initialize`／`Finalize`・`SceneAPI::Get`・`InputSystem::GetAPI`を削除）。`TimeSystem::SetTimeScale`はstaticの窓口になった | 書き直し。`CreateTimeAPI(time)`などで作ったテーブルを使う（テストは`HESTIA_ENGINE_INTERNAL`を定義して宣言を見る） |
| `AssetAPI.UnboundGameFacadeFailsSafely`ほか、GameCoreのFacadeを`Bind`／`Unbind`で接続するテストと、未接続のFacadeが既定値を返すことを確かめるテスト | ビルドエラーまたはFail（Stage 2のB3から） | DR-02でFacadeの`s_api`と`Bind`／`Unbind`を撤去し、接続を`Detail::EngineConnection`（`GameRuntime::Create`で接続）1つにした。Runtimeの寿命外の呼び出しは`assert`の契約違反。GraphicsSystemとAssetSystemのstatic窓口も未初期化を`assert`にした（未初期化のGraphicsでAssetを使うテストはassertで止まる） | 書き直し。Facadeは`GameRuntime::Create`で作ったRuntimeの生存中に使う。未初期化の契約を試すテストは削除する |
| `TransformAPIImpl`・`MeshRendererAPIImpl::CreateAPI`・`MeshRenderer::SetInstanceProperty`などを直接呼ぶテスト（`AssetTests`・`GameRuntimeTests`・`RenderWorldTests`・`TransformTests`） | ビルドエラー（Stage 2のB4から） | DR-10論点4でProcess APIの本体を`TransformProcess`／`MeshRendererProcess`の公開関数へ移し、`<名前>API.cpp`は`Create<名前>API()`の対応付けだけにした。`TransformProcess::GetChildren`は生存中の子の`vector`を返す（リンクの借用は`EntityHierarchy::GetChildren`） | 書き直し。`TransformProcess::`／`MeshRendererProcess::`の関数を呼ぶ |
| `Test/Smoke/TransformFacadeConsumer.cpp`（`RunTransformFacadeConsumer.ps1`）と、GameCoreの`MeshRenderer::SetInstanceProperty`を呼ぶテスト | ビルドエラー（Stage 2のB5から） | DR-17・DR-21でScriptから見える面を通常型と型別にした（`Transform::GetWorldMatrix`／`SetWorldMatrix`は`Matrix4x4`、MeshRendererは`SetInstanceFloat`・`SetInstanceColor`など） | 書き直し。`Matrix4x4`と型別の関数を使う |
| `Test/Smoke/RunGameDllSmoke.ps1`のDevelopment `core-probe` | Fail（Stage 2のB3から。A4までは通っていた） | プローブはTest構成の古い`Game.lib`（B1より前の版）をリンクする。新しいヘッダーのFacadeが読む`Detail::EngineConnection`を古い`GameRuntime::Create`が接続しないため、Release構成でnull参照になって止まる。本番のGame.dll（normal）は動いている | Test構成をビルドし直してから実行する（Stage 3でTest構成をGreenにする） |
| `ECSFixture`・`TransformTests`・`GameRuntimeTests`などで`HasTag`／`AddTag`／`RemoveTag`・`IsStatic`／`SetStatic`・`GetEntity`・`Get*EditorProcess*`／`*EditorComponents`・`CreateCanvas`／`CreateUI`を使うテスト | ビルドエラー（Stage 2のC2から） | DR-03でECSの公開操作を汎用名にした（Tagは`HasComponent`／`AddComponent`／`RemoveComponent`、`GetEntity`はprivateにして`IsLive`／`IsActive`、Editor向けの名前は`GetProcesses`・`AddProcess(entity, process)`・`CaptureComponents`など）。Staticの波及は`TransformProcess::SetStatic`（変更一覧を返す）、UIの生成は`UITransformProcess::Create*`へ移した | 書き直し。新しい名前と置き場所を使う |
| `ECSSystem::SaveEntity`・`InstantiateScene`・`Instantiate`（Prefab）・`QueryScriptAttachments`・`BindScriptAttachmentQuery`・`SerializeEntity`を使うテスト（`SceneSerialization`・`AssetTests`のPrefab・`GameRuntimeTests`など） | ビルドエラー（Stage 2のC3から） | DR-03で保存・Prefab展開・Scene展開をECSから`Serialize/EntitySnapshot`（`Capture`・`Instantiate`）へ移した。`ECSWorld::SerializeEntity`も撤去 | 書き直し。`EntitySnapshot::`の関数を使う |
| `AssetTests`・`ECSTests`・`TransformTests`のうち、保存名`"Hestia::Transform"`などの文字列や`SerializeFieldList<>`を使うテスト | 失敗・ビルドエラー（Stage 2のC5から） | DR-15で保存名を名前空間なしの型名（`Transform`・`Camera`など、`REGISTER_COMPONENT(Type)`の`#Type`）にし、`SerializeFieldList`をテンプレートでない記述子の配列にした。`ComponentTypeId`の値も変わる | 書き直し。保存名は`GetRegistry()->NameOf<T>()`か型名の文字列を使う |
| Sceneの切り替えの失敗を確かめるテスト（Scriptの付与の`Failed`で切り替え全体が失敗する前提のもの） | 失敗の見込み（Stage 2のC6から） | DR-15論点4でSceneの読み込みを準備（`EntitySnapshot::Validate`）と適用に分けた。`Failed`のScriptは「付けられなかったScript」として残して続け、適用の失敗は`Fatal`にした | 書き直し。検証の失敗は今のSceneが残ること、`Failed`は`GetMissingScriptGuids`に残ることを確かめる |
| `AssetTests`・`AssetGraphicsTests`・`MaterialTests`など、`AssetSystem::Register`・`AssetSystem::Initialize(graphics, ...)`・`AssetLoader<T>`・`AssetStorage`の名前の索引・`AssetAPI`の`mesh`などのメンバーを使うテスト | ビルドエラー（Stage 2のD1から） | DR-05で型ごとの読み込みを`AssetTraits<T>`（`Load`は登録せずに`unique_ptr`を返す、`OnRegistered`）へ移し、名前での登録と`m_graphics`を撤去した。組み込みMeshはAssetDBの仮想項目（名前`Cube`など）になり、`AssetAPI`の表は`AssetTypeList`から作る（`GetOperations<T>()`） | 書き直し。組み込みMeshは`Load<Mesh>("Cube")`、テスト用のAssetはファイルとして置く |
| `MaterialTests`・`RenderWorldTests`など、`Material`の型別`Set*`／`Get*`や`InstancePropertyBlock`の型別Setter・`Remove(name)`を使うテスト、`MathTests`のCurveのテスト | ビルドエラー（Stage 2のD2から） | DR-21でEngine側のMaterialとInstancePropertyBlockをvariantの1本（`SetProperty`・`FindPropertyValue`・`GetPropertyOr<T>`）にした。DR-12で`Curve.h`を消した | 書き直し。`SetProperty(id, 値)`と`GetPropertyOr<T>(id)`を使う。Curveのテストは消す（DR-12の決定） |
| `GraphicsSystem`を起動前に直接使うテスト（`StartRenderThread`の前に`UploadMesh`／`UploadTexture`／`SetMissingMaterial`／`NotifyRenderTargetResized`の即時の反映を確かめるもの、`Render`の暗黙の起動に頼るもの） | 失敗の見込み（Stage 2のE2から） | DR-06論点1でレンダースレッドの起動をGraphicsと外部初期化の直後へ移し、起動前の直接実行の経路をなくした。転送・Resize・代替Materialの設定はすべてフレーム先頭のコマンドになる | 書き直し。`StartRenderThread`の後に要求し、`Render`か`Flush`の後で結果を確かめる |
| `CameraClearMode::Sky`・`SceneSettings`・`SceneSystem::SetSkyTexture`／`SetSkyMaterial`／`GetSettings`・`SkyRenderPass`・`GpuBreakdownCategory::Sky`・`AssetSystem::Save(roots, path, settings)`・`SettingsWindow`・`PerFrameConstants::skyTextureIndex`を使うテスト、Sceneの`settings`の節を読み書きするテスト | ビルドエラー・失敗（Stage 2のE3から） | DR-06論点2でSkyをCameraの背景Material（`Camera::backgroundMaterial`、`CameraClearMode::Material`）にし、`SceneSettings`と設定パネルを撤去した。背景の記録は`ForwardRenderPass`内の関数になり、GPU区間名は`Background` | 書き直し。背景は`CameraSubmission::backgroundMaterial`で渡し、空の画像は`Sky.matsh`の`_SkyTexture`に設定する |
| `GraphicsSystem::EnqueueUpsertStatic`／`EnqueueRemoveStatic`／`EnqueueClearStatic`・`UpsertStaticRenderableCommand`など、`DX12Backend::RemoveStatic`／`ClearStatic`・`UpsertStatic`（公開）を使うテスト | ビルドエラー（Stage 2のE5から） | DR-08論点4でStaticの同期を1フレーム1つの`SyncStaticRenderablesCommand`（`StaticRenderableChanges`）にまとめた。論点2でカスケード影と光源定数の計算を`ShadowPass::BuildLightConstants`へ移した | 書き直し。`GraphicsSystem::SyncStaticRenderables`と`DX12Backend::SyncStatic`を使う。光源定数は`BuildLightConstants`をGPUなしで単体テストできる |
| `MoveTransform`・`MeshRenderer::RendererSettings`・`DXMesh::vertexCount`・`RenderTarget`の形式の引数と`GetColorFormat`／`GetDepthFormat`／`GetArraySize`・`TransformProcess::GetParent`を使うテスト | ビルドエラー（Stage 2のE5から） | DR-20の削除候補を消した。`RenderTarget`の形式はPSOと同じ既定の形式に固定。TransformAPIの`GetParent`は`EntityHierarchy::GetParent`へ対応付けた | 書き直し。テスト用の回転Processが要るならテスト側に置く |
| `SceneSystem::CaptureEntityHierarchies`／`InstantiateEntityHierarchies`／`GetMissingScriptGuids`・`ComponentInfo::capture`／`copyConstruct`を`HESTIA_TEST`の分岐の前提で使うテスト、`GraphicsSystem::GetGameCamera`／`GetGameClearMode`を使うテスト | ビルドの前提の変化（Stage 2のF3から） | DR-01論点2・3で、Editor・Test構成に限っていた汎用APIを全構成に公開し、ゲームカメラは`GetGameCameraSubmission`の1つにした。Inspectorの定義はEditor構成でだけビルドする`Engine/Source/Editor/Inspectors/`へ移した | 書き直し。Test構成でEditorの.cppをビルドする特例（DR-19）と合わせて見直す |
| `DX12GpuTimestampSmokeTests`の3件（`RecordsOnHardware`ほか） | ビルドエラー（Stage 1のB4から） | `DX12Object.h`のグローバル`using Microsoft::WRL::ComPtr;`を`namespace Hestia`内へ移した。テストは名前空間外で`ComPtr`を非修飾で使っている | 書き直し。`Microsoft::WRL::ComPtr`と修飾するか、テスト側でusingする。WARP強制のフックは残している |

## Stage 1で削除したテスト

| テスト | 削除したバッチ | 理由 |
| --- | --- | --- |
| `DX12BackendIntegration.DrawsForwardSubMeshWithDefaultNormalTangentStream` | B2 | 削除した互換経路`DX12Backend::BeginDraw`／`Draw`／`EndDraw`と`GetCommandList`専用 |
| `DX12BackendIntegration.DrawsFallbackBindingsGrowsStreamsAndReportsNoDeviceErrors` | B2 | 同上。`RenderFrame`経由の検証はStage 3で必要に応じて作り直す |
| `TimeSystemGuard`（テスト補助） | B2 | 上の2件だけが使っていた |
| `ApplicationTests.cpp`（3件） | B3 | setterとgetterを往復するだけ。あわせてAppの`Test`構成を撤去した |
| `EngineAPI.ExposesEveryLifecycleAndUpdateFunction` | B3 | 関数テーブルが非nullかを見るだけ |
| `ECSFixture.CreationFillsActiveChunkBeforeReusingFreedRows` | B3 | Chunk内の行配置という実装詳細に結合 |
| `MathTests.MathStandardWrappersReturnExpectedValues` | B3 | std関数のラッパーを確かめるだけ |
| `AssetHandle.DefaultIsInvalidAndGenerationDoesNotDefineValidity` | B3 | 自明な既定値の確認 |
| `SceneStartup.GeneratesCubesWithSharedInstancedMaterialWithoutRendering` | B3 | Sandboxの内容（Cube数・固定GUID・フィールド名）に強く結合。COM状態の汚染でSEHになっていた（台帳を参照） |
| `TransformTests.InvalidGetHasADebugAssertion` | B3 | `Test/Smoke/RunTransformFacadeConsumer.ps1`の`--assert`と重複。ヘッダー単体のコンパイル確認も兼ねるSmoke側を残した |
