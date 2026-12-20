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

### DR-02 s_instanceとstatic窓口

**現状と根拠**

- `s_instance`：`ECSSystem`・`AssetSystem`・`GraphicsSystem`・`Logger`・`LogSystem`・`TimeSystem`・`Application`の7箇所。
- s_instance以外のstatic状態：`InputSystem`（s_メンバ9個）、`SceneSystem`（全static）、`Material::s_dirtyMaterials`、GameCoreの`World::s_runtime`とFacadeの`s_api` 5個。
- `ECSSystem`だけでnull確認が44箇所、同文のエラーログが8箇所ある。GameCoreのFacadeはnullの扱いがTime（assertのみ）・Logger（毎回確認）・Scene（ポインタのみ）で異なる。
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

### DR-07生ポインタキーとDescriptor回収

**現状と根拠**

- `DX12Presentation`の`m_targets`／`m_shadowMaps`（`const RenderTarget*`キー）、`DX12Resources::m_gpuMaterials`（`const Material*`キー）、`DX12Pipelines`のPSOキャッシュ（`const MaterialShaderPass*`キー）。いずれも削除経路がない。
- Descriptorは積み増しのみ（RTV／DSV各64、SRV 65,536）。ShadowMapは1ビューでDSVを5つ使うため、ビュー生成の累計約12で枯渇する。
- `AssetStorage::Slot.generation`は常に1で、解放APIがない。`ViewStatsOverlay`も`const RenderTarget*`を`uintptr_t`キーに使う。

**既存設計書との関係**：[DesignPrinciples](DesignPrinciples.md#asset)の「不変実体のポインタ運用と将来のアンロード」どおりの意図した段階導入。[未決事項](OpenDecisions.md)のAssetの拡張に該当する。

**設計変更が必要な理由**：アンロードや動的ビューを入れた時点でABAと枯渇が起きる。

**選択肢**：`AssetHandle<Material>.index`を使ったvector化、DescriptorのフリーリストとGPU完了待ちの遅延破棄。

**決定が必要なポイント**：導入の契機（アンロード機能か、動的ビューか）。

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

### DR-09例外とエラー通知の方針

**現状と根拠**

- try／catch：ECS・Log約8箇所（`ECSWorld::Run`でProcessの例外を記録など）、GameCore 5箇所、YAML読み込み3箇所（rymlのコールバックからthrow）。
- GameRuntimeの`Create`はnothrowだが、`RegisterScript`の`make_unique`／`emplace`は例外を投げ得て、`extern "C"`テーブル経由でEngineへ伝播し得る（OOM時のみ）。
- `CheckDX12Result`と`DX12Descriptors`がレンダースレッドからMessageBoxを出す。モーダル表示中はメインスレッドが待ちになり得る。
- `Logger`のFatalはTest構成でMessageBoxを抑止する分岐を持つ。

**選択肢**：境界（DLL関数テーブル・スレッド入口）で一括捕捉する方針、エラー型（`std::expected`等）への移行、Fatal通知のコールバック化。

**決定が必要なポイント**：例外を許す層、エラー通知の担当スレッド。

### DR-10境界APIテーブルの作り方

**現状と根拠**

- TimeAPI（inlineクラス）、LogAPI／AssetAPI（Initialize／Finalizeを持つクラス）、SceneAPI（`static Get`）、InputAPI（`InputSystem::GetAPI`）、EntityAPI（ECSSystemのメソッドをEntityAPI.cppに置く）、Transform（24関数を3回列挙）、MeshRenderer（lambda）の7通り。
- `Tools/APIGenerator`（90行）は対象2件のためにUtilityのビルドから起動され、生成ヘッダーは`../`の相対includeを使う。
- `LogAPI`に`Fatal`がなく、[API構成](Design/GameRuntime/APIArchitecture.md)の記述と食い違う。
- GameCoreの`Transform.h`（214行）は1行転送の列。

**選択肢**：1つの作り方への統一、APIGeneratorを撤去して手書きの`ECSProcessAPI`（約25行）にする。

**削減効果**：Engineの初期化フラグと定型コード、生成器90行とビルドターゲット。

### DR-11 Editor本体とInspectorの構造

**現状と根拠**

- `Editor.cpp` 1260行に、ImGui DX12バックエンド・SRVヒープ・Viewportスナップショット（約400行）、Fileメニューと保存ダイアログ（約200行）、ツールバー・ショートカット・Hierarchy操作が同居する。`Finalize`は手作業のリセット羅列。
- 値編集ウィジェットがInspectorUI（540行）、InspectorWindowのScript欄（約200行）、MaterialEditorの`DrawMaterialProperty`（約80行）の3系統。
- Inspector Builderは型消去したctx（`void*`と手作りデリータ）、ウィジェットロックの状態機械を持つが、利用者はProcess 7箇所だけ。

**既存設計書との関係**：[Inspector](Design/Editor/Inspector.md)が`void* ctx`と`unique_ptr<void, void(*)(void*)>`を契約として定める。

**選択肢**：`EditorImGuiBackend`（`IOverlayHook`実装）と保存フローの分離、ウィジェットのInspectorUIへの一本化（約150〜200行減）、ctxを`std::function`のクロージャへ置き換え（約80〜120行減）。

**決定が必要なポイント**：DR-01のInspector定義の所在と一緒に決める。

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

### DR-13 include方針

**現状と根拠**

- `AGENTS.md`はinclude方針を未決とし、`CodingStandard.md`は同一プロジェクトをファイル名基準と定める。
- `Engine/Include/API`はGameCoreとSDK利用側からもincludeされる。GameCoreのinclude pathに`Engine/Include`はなく、GameCoreにも`Include/API`があるため、`"API/X.h"`形式にすると解決先が衝突する。
- GameCoreのガード名を規約どおりにすると`_MESH_RENDERER_H_`になり、Engineの`MeshRenderer.h`と衝突する。
- 生成ファイル（`*.generated.*`）のファイルヘッダーと`#pragma once`の扱いが規約にない。

**決定が必要なポイント**：共有ヘッダーのinclude形式（同一フォルダ相対・リポジトリルート基準）、ガード名の衝突回避規則、生成物の規約適用範囲。

### DR-14 Profilerの構造

**現状と根拠**

- `IProfilerModule`は純粋仮想を持たず、インターフェースではない。7つの派生クラスはコンストラクタでデータを渡すだけで、データテーブルで表せる。
- `ProfilerDetailsBuilder`の可変フィールドがpublic。
- ImPlotはコンテキストの生成と破棄だけで呼び出しが0件（Stage 1で依存を撤去予定）。

**既存設計書との関係**：[Profiler](Design/Profiler.md)。自作グラフの採用は確定済み。

**選択肢**：モジュール定義のデータテーブル化、Builderの公開範囲の縮小。

### DR-15 Serializeのモジュール構成

**現状と根拠**

- `SerializeFieldList`はコンパイル時にtupleでlambdaを連結するが、最終的には`std::function`の実行時ディスクリプタになる。
- `AssetData.h`（Prefab）が`SerializedEntity.h`に、`SerializedEntity.h`が`SceneSettings.h`に依存する。
- `EntitySerializer`・`PrefabLoader`が`ECSSystem::GetRegistry()`（static）に依存する。
- `ModelImporter`がComponent名（`"Hestia::Transform"`など）を直書きする。
- GameCoreがEngine内部の`Serialize/SerializeFields.h`をScript側へ持ち込む。

**選択肢**：実行時ディスクリプタへの一本化、Scene設定とEntityスナップショットの分離、Component名の登録情報からの取得。

### DR-16 MaterialShaderParser

**現状と根拠**

- 1180行の手書きパーサ。型の別名（`Bool／bool`、`Float2／float2／Vector2`、`2D`など）はDSL形式の契約だが、同梱の`.matsh`が使うのは`Color／Float／Range／Texture2D`だけ。
- HLSLをトークン単位で書き換える`InsertInstanceId`（約100行）は壊れやすい。

**既存設計書との関係**：[MaterialShader](Design/MaterialShader.md)・[InstancedStruct](Design/Graphics/InstancedStruct.md)。

**決定が必要なポイント**：別名の整理（ファイル形式の変更）、インスタンスID転送方式。

### DR-17 Script向けヘッダーと境界型の置き場所

**現状と根拠**

- `GameCore/Include/H_Script.h`がグローバルスコープで`using namespace HestiaGame;`を行い、SandboxのScriptはこれに依存する。[C++ Script](Design/GameRuntime/CppScript.md)は既定の型を`HestiaGame`内とし、このusingを契約として記載していない。
- `ApplicationAPI.h`はDLL境界の共有型だが`Application/Include`にある（`AGENTS.md`は共有型を`Hestia`側に置くと定める）。
- GameCoreのAsset FacadeがEngineの生ポインタ`Hestia::Material*`を保持し、`Transform`は`Matrix4x4_SIMD`で受け渡す（[API構成](Design/GameRuntime/APIArchitecture.md)で整理予定）。

**決定が必要なポイント**：Script作者向けの名前空間の契約、共有型の配置。

### DR-18 Logキューの構成と待機

**現状と根拠**

- `LogSystem::Run`は受付中、待機なしで`TransferPending`／`Drain`／`Process`を繰り返す。`Log`配下にwait・sleep・condition_variableがない。Editor／Development構成で常時CPU 1コアを使う可能性がある（コード読解による推定、未計測）。
- 2面のpendingキュー・別キュー・件数のatomicという構成は、ログキューとしては過剰。
- `LogSystem::s_instance`は二重初期化の防止にしか使わず、`Logger::s_instance`と役割が重なる。

**選択肢**：condition_variableによる待機、単一のロック付きキューへの簡略化。

**決定が必要なポイント**：修正は挙動変更のため、計測と合わせて扱う。

### DR-19テスト基盤

**現状と根拠**

- Test構成でEditorコマンドの.cppと`ProfilerDetailsBuilder.cpp`をビルドし、ECS／Scene側に`HESTIA_EDITOR || HESTIA_TEST`のAPIを要求する（DR-01）。
- `RunTests.ps1`はテストプロセスがクラッシュしてXMLがないと件数を0と報告する。
- `LogSystemTest`が`Results/LogSystem-*`を作ったまま残す。
- `Test/Support`・`Test/Data`は空のプレースホルダーで、`Test/README.md`の説明と実態が合わない。

**決定が必要なポイント**：Stage 3のテスト構成（Editorのテストを含めるか、Editor構成で別途テストするか）。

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

### DR-21設計書に契約がある本番未使用API

**現状と根拠**

- `Material`の型別Set／Get 40関数（約300行）。本番で使うのは`DX12Resources.cpp`の`GetTexture(name)`だけで、残りはテストだけが使う。[MaterialShader](Design/MaterialShader.md)が「型別のSetter／Getterでアクセスする」と定める。
- `InstancePropertyBlock`の型別Setter 18本と`Remove(name)`（約40行）。本番は`SetProperty`だけを使い、型別Setterは`RenderWorldTests`だけが使う。[InstancedStruct](Design/Graphics/InstancedStruct.md)に契約として記載。
- `AssetSystem::Register(std::string_view, T*)`は生ポインタで所有権を受け取り、`Register<Texture>`は必ず失敗するのに`AssetAPI`テーブルに登録されている。GameCoreのFacadeは呼んでいない。

**既存設計書との関係**：[未決事項](OpenDecisions.md)の「GameからのMaterial作成・Property操作」。

**決定が必要なポイント**：Gameに公開するMaterial操作を決めた時点で、型別APIを残すか`SetProperty`に一本化するかを決める。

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

## 保留中のテストRed台帳

Stage 1・Stage 2でRedまたはビルドエラーになった有効なテストを記録し、Stage 3でまとめて解消する。Stage 1開始前から失敗していたテストも区別して記録する。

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
| `Test/Smoke/RunGameDllSmoke.ps1`のEditor 3ケースとDevelopmentの`normal`・`core-probe` | Fail（Stage 1開始前から） | Developmentは期待するログ`GameRuntime initialized`・`GameRuntime finalized`がEngineから削除済み（`a2aa0ec`）。Appはゲームを実行して正常終了している。Editorは実行フォルダへ`EditorIcon/`をコピーしないため、AssetBrowserのアイコン読み込みでEngine初期化に失敗する | 書き直し。期待ログと実行ファイル一式をStage 2後の契約に合わせる |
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
