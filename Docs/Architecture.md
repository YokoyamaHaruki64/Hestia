# Hestia の全体設計

## 責務と所有

| 実行単位 | 所有するもの | 責務 |
| --- | --- | --- |
| Application.exe | Window、フレームタイマー、Engine.dll のロード状態と `EngineHandle` | メッセージ処理と時間計測から固定更新・通常フレームを駆動する |
| Engine.dll | Engine 実体、各 System、境界 API、Game.dll のロード状態と Runtime Handle、Editor（Editor構成のみ） | ECS・描画を動かし、GameRuntime に API と更新タイミングを渡す |
| Game.dll | GameRuntime、型ごとの Script Storage、ゲーム状態 | C++ のゲームコードを実行し、Facade で Engine を操作する |

Engine は `ApplicationAPI` を値で保持する。Window の HWND は必要時に取得し、Window の寿命は Application が管理する。Engine と GameRuntime は各 DLL 内で生成・破棄し、呼び出し側は不透明 Handle と非所有の関数テーブルを使う。

Editor構成では、Engine（Engine.dllの最上位のホスト）がEditorを生成して所有し、フレームを中継する。Gameのビルド管理（MSBuildの探索・起動・完了確認・最新判定）は`GameBuildController`、Edit／Playの遷移とSceneの退避・復元の手順は`EditorSession`として、Editorモジュールに置く。Engineが持つのはGame.dllのロード・アンロード・差し替えと、`SceneSystem`を通したSceneの保存・復元という汎用の操作だけで、これらをEditorへ非所有の参照として渡す。Game.dllとRuntime Handleの所有者はEngineのままとする。 [Edit／Playの設計](Design/EditorPlayMode.md)

## DLL の接続

Application は `GetEngineAPI`、Engine は `GetGameRuntimeAPI` を動的に取得する。GameRuntime の生成時に Engine が `GameEngineAPI` を渡す。Game は Time、Entity、公開 Process、Log、Asset の API を借り、`HestiaGame` Facade から利用する。System 実体と Entity の解決は Engine が所有する。

Editor・Game 構成では App、Engine.dll、Game.dll を同じ出力先に置く。Game は Engine.lib に、Engine は Game.lib にリンクしない。両 DLL は Utility.lib を利用する。Game は共通 Runtime を静的 GameCore.lib として取り込み、具象 Script と Setup を加えて Game.dll を生成する。Test 構成ではテスト exe が GameCore を含む静的 Game.lib をリンクし、同じ Runtime API を直接呼ぶ。共有境界型は `Hestia`、Script 用 Facade は `HestiaGame` に置く。 [Game.dll](Design/GameRuntime/GameDLL.md) ・ [API 構成](Design/GameRuntime/APIArchitecture.md)

境界のテーブルは、それを実装する側のプロジェクトの`Include/API/`に置く。EngineがApplicationを呼ぶ`ApplicationAPI`は`Application/Include/API/`、EngineがGameを呼ぶ`GameRuntimeAPI`は`GameCore/Include/API/`、`EngineAPI`・`GameEngineAPI`と各API・共有の型（`EntityHandle`・`AssetTypes`など）は`Engine/Include/API/`に置く。Game.dllの公開に使う`HESTIA_GAME_API`もGameCoreの`Include/API/`に置く。フォルダ単位では`Include/API/`どうしが双方向に参照し合うが、ヘッダーだけの依存であり、リンクの向き・ビルド順・実行時の接続には影響しない。

GameCoreは`GameRuntime::Create`で、`GameEngineAPI`の必須の表と関数がそろっているかを一度だけ検証し、欠けていれば生成に失敗する（Engineはこれを起動時の失敗として`Fatal`で終了する）。検証済みの表は`Detail::EngineConnection`の1か所だけに借用として保持し、接続と解除は`Create`と`Finalize`の2か所だけで行う。Facadeは各表をここから取り、Runtimeの寿命外からのFacadeの呼び出しは契約違反とする。

## SDK 化の計画

Hestia とゲームのリポジトリ・Solution を分ける。ゲームは `Editor`、`Development`、`Shipping` の各 x64 構成に対応する Hestia のビルド済み成果物を参照し、既存の DLL 接続で実行する。 [SDK 利用ガイド](SDK/README.md) ・ [SDK の設計](Design/SDK/Design.md) ・ [SDK の仕様](Design/SDK/Specification.md) ・ [移行手順](Design/SDK/Migration.md)

## System の分担

| System | 契約 |
| --- | --- |
| Time | Application が渡す経過秒を保持し、倍率を scaled 時間に反映する |
| Input | Window のキー通知を押下状態とフレーム中の遷移として保持し、Game に公開する。マウスの入力とカーソル制御は同じ System に追加する。 [InputSystem の設計](Design/InputSystem.md) |
| ECS | 単一 World の Entity と Component を所有し、Component 構成に基づき Process を実行する |
| Scene | Engineから受けた保存・切り替え要求をフレーム末尾で処理する。 [SceneSystemの設計](Design/SceneSystem.md) |
| Asset | Asset参照の解決とCPU Assetの寿命を管理する。GPU資源はGraphicsが所有する。 [AssetSystem設計](Design/AssetSystem.md) ・ [AssetDB設計](Design/Asset/AssetDB.md) |
| Graphics | ECS の描画提出を受け、Backend で記録して表示する |
| Job | Engine内部の処理をワーカースレッドで並列に実行し、登録単位の`JobHandle`で完了を管理する。ECSと描画には依存しない。 [JobSystemの設計](Design/JobSystem.md) |
| Log | Engine と Game のログを受け、System 終了中も利用できる |

System ごとに必要な初期化・終了処理を持つ。System間は各Systemの`static`窓口で参照し、窓口を使えるのはEngineがそのSystemを初期化してから終了するまでの間に限る。この寿命はEngineの起動・終了の順序で保証するため、窓口の中では`assert`だけで確かめる。Game に公開する操作は境界 API に置き、ログ付きの実行時確認はDLL境界（API表とGameCoreのFacade）だけで行う。Worldは1つだけとし、複数Worldには対応しない。 [ECS](Design/ECS.md) ・ [実装仕様書](Implementation/README.md)

## フォルダ構成

ECSの中核、Componentのデータ、Processを別のフォルダに分け、Componentのデータを読むだけのSerialize・Inspector・SceneがProcessとSystemを引き込まないようにする。DLL境界の型は各プロジェクトの`Include/API/`に集める。

| 場所 | 置くもの | 規則 |
| --- | --- | --- |
| `<プロジェクト>/Include/API/` | そのプロジェクトが実装する境界のテーブルと、DLL境界を越える型だけ | includeしてよいのは他のプロジェクトを含む`Include/API/`とUtilityだけ。互いの内部（Engineの各System、GameCoreの`Runtime/`など）には触れない |
| Engineの`ECS/` | ECSの中核 | Rendering・Transform・UIなどの機能、保存形式、Prefab、Scriptを知らない |
| Engineの`ECSComponents/<機能>/` | Componentのデータと`SERIALIZE_FIELDS`だけ | includeしてよいのはECSの中核・Math・Assetの型・Graphicsの境界の型（`RenderSubmission.h`）まで |
| Engineの`ECSProcess/<機能>/` | Processとその操作関数（`TransformProcess`・`EntityHierarchy`・`StaticRenderSync`など） | Systemに依存してよい |
| Engineの`Editor/` | Editor本体、`GameBuildController`・`EditorSession`、Processが宣言する`BuildInspector`の定義 | Editor構成でだけビルドする |
| `GameCore/Include/Facade/`・`GameCore/Include/ECSFacade/` | Script向けの`HestiaGame`のFacade | Script作者が使う公開面 |

- Engineのフォルダは`Include/`と`Source/`の直下に同じ名前で置く。機能を足すときは`ECSComponents/`と`ECSProcess/`の両方に同じ名前のサブフォルダ（`Rendering/`・`Transform/`・`UI/`など）を作る。
- Graphicsが使うカメラの型（`CameraConstants`・`CameraProjection`・`CameraClearMode`）はGraphicsに置き、Componentから参照する。
- 例外として、`Transform`の`SERIALIZE_FIELDS`のアクセサーは`TransformProcess`の関数を参照してよい。ワールド空間の値の設定が親から伝わるなど、値の設定に他のEntityとの関係が必須な特殊なComponentであるため。
- includeの書式（リポジトリルート基準かファイル名指定か）は[コーディング規約](CodingStandard.md#include-パス)に従う。

## 起動・更新・終了

1. Application は Window とタイマーを準備し、Engine.dll をロードして Engine を生成する。Engine は各 System と境界 API の後に Game.dll と GameRuntime を起動し、Script の型登録が完了してから起動 Scene を復元する。Engineの初期化の失敗（各Systemの初期化、Game.dllのロードとテーブルの検証、起動Sceneの読み込みを含む）からは回復せず、失敗した場所で理由を付けて`Logger::Fatal`を呼び、後始末をせずにプロセスを終了する。 [エラー処理の方針](DesignPrinciples.md#エラー処理)
2. Application はメッセージを処理し、実経過時間の蓄積に応じて固定更新を呼び、通常フレームを一度実行する。
3. Engine は Time を先に更新する。固定更新は ECS の後に GameRuntime。通常更新は FrameBegin、ECS Update、GameRuntime Update、ECS LateUpdate、GameRuntime LateUpdate、ECS PreRender、描画の順に進む。PreRender で Transform が World 行列を確定し、MeshRenderer が描画データを提出する。
4. 描画後、GameRuntime の EndFrame で破棄予約 Entity の Script を除き、保留 Script 変更を反映する。ECS が Entity 実体を破棄した後、SceneSystem は保存要求、切り替え要求の順に処理する。
5. Engine は Script の終了処理、`GameRuntime`の`Finalize`によるEngineとの接続の解除、GameRuntime 破棄、Game.dll アンロードを済ませてから各 System を終了する。Graphics が借りる CPU Asset は Graphics の終了後に解放する。Application は Engine.dll をアンロードし、Window を終了する。

設計方針と判断基準は[DesignPrinciples](DesignPrinciples.md)、最低デバイス要件は[SystemRequirements](Design/SystemRequirements.md)、現行の挙動は[実装仕様書](Implementation/README.md)、未決事項は[OpenDecisions](OpenDecisions.md)を参照する。
