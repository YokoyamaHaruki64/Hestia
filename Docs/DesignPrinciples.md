# 設計方針と判断基準

設計や実装で判断に迷ったときに立ち戻るHestia全体のコア設計方針を定める。全体構成は[全体設計](Architecture.md)、未決事項は[未決事項](OpenDecisions.md)を参照する。

## 共通

- **責務と依存の一方向性**：下位Systemは上位の用途やUIを知らない。公開APIは呼び出し側が必要とする最小限に絞る。
- **所有・寿命・破棄順の明示**：所有者と非所有参照を明確に分け、終了時は参照側→所有側の順で解放する。
- **段階的導入と実測前提**：最適化や並列化は推測で行わず、計測結果と機能要件に基づき検証可能な単位で段階的に導入する。
- **static窓口と寿命の保証**：System間は各Systemの`static`窓口で参照する。寿命はEngineの起動・終了の順序で保証し、窓口の利用は`Initialize`から`Finalize`までの間に限る契約とする。窓口の中では`assert`だけで確かめ、未初期化の確認とエラーログを各所に散らさない。ログ付きの実行時確認はDLL境界（API表とGameCoreのFacade）だけで行う。Worldは1つだけとし、複数Worldには対応しない。
- **削除の基準**：使われていないことだけを理由に消さない。消すのは、他のコードを複雑にしているもの、または今の形では使えないもの。依存する側がなく他のコードを複雑にしていない末端の汎用部品は、必要になったときに揃っていること自体に価値があるため残してよい。

## エラー処理

- **回復しない**：初期化の失敗と契約違反からは回復しない。すべての異常系を仕様でカバーせず、仕様外の挙動はエラーとして出してよい。回復しない失敗は`Fatal`でエラーウィンドウを出して終了し、契約違反は`assert`で扱う（下の線引きを参照）。
- **`Logger::Fatal`は戻らない**（`[[noreturn]]`）：記録を同期でファイルへ書き出し、ダイアログを出し、デバッガーが接続されていれば停止し、後始末をせずにプロセスを終了する。後始末をしないのは、レンダースレッドの動作中やD3Dのオブジェクトが壊れた状態で、デストラクターやDLLの終了処理を走らせないため。ダイアログは呼び出したスレッドで出してそのまま終了するため、メインスレッドへ通知を中継する仕組みは持たない。
- **失敗した場所でFatalを呼ぶ**：回復しない初期化は、失敗した場所で理由を付けて`Fatal`を呼び、関数は`void`にする。`bool`を上へ返す連鎖、初期化済みフラグ、途中までの後始末は持たない。DX12の呼び出しの確認やDescriptorの上限の確認も`Fatal`へ揃え、個別に`MessageBox`を出さない。
- **3つの扱いの線引き**
  - `Fatal`：Engine・各Systemの初期化の失敗、起動時のGame.dllのロードの失敗・テーブルの不備・起動Sceneの読み込みの失敗（Editorも起動時は同じ）、D3D12／DXGIの呼び出しの失敗（生成・Signal・Resize・Presentを含む）、Descriptorヒープの上限超過（固定の設計値）
  - 回復する（`Error`を記録し、その操作を失敗として返す）：Editorでのゲームビルドの失敗とGame.dllの差し替え・再ロードの失敗（Editに留まる）、Scene・Asset・Materialの保存の失敗、ファイル内容の検証の失敗（YAMLの解析エラーやAssetの欠落など。無効なHandleや既定値で続ける）、ユーザーやScriptからの入力の検証の失敗
  - 契約違反：`assert`だけで扱い、Shipping構成では確かめない（仕様外の挙動）。DLL境界の実行時確認は上の「static窓口と寿命の保証」のとおり
- **例外をエラーの通知に使わない**：Engine自身の処理では例外を捕まえない。実際に起こり得るのはメモリー不足かEngineのバグで、どちらも回復しないため。例外を捕まえるのは次の2つの境界だけとする。
  - Scriptの境界：Scriptのコールバックとコンストラクターの例外は、Scriptの不具合として`Error`を記録して続ける。Scriptの不具合でEditorごと終了させない。Scriptでのアクセス違反（SEH）は拾わず、仕様外の挙動として受け入れる
  - 例外を投げる外部ライブラリーの境界：rymlの例外はYAMLの解析の入口1か所で`bool`へ変換する。`std::filesystem`は`std::error_code`を受け取る版の関数を使い、例外を発生させない
- **未処理の例外**：`std::set_terminate`で、`Fatal`と同じ表示とログで終了させる。
- **テストのために仕様を変えない**：Test構成でダイアログを抑止する分岐は置いてよいが、終了するという挙動は変えない。`Fatal`の経路を試すテストはGoogleTestのdeath test（`EXPECT_DEATH`）で書く。

## DLL境界・GameRuntime

- **相互非リンク**：`Application.exe`、`Engine.dll`、`Game.dll`は相互にリンクせず、不透明Handleと非所有の関数テーブルで接続する。
- **境界型とFacadeの分離**：Engine内部型とDLL境界で共有する型は`Hestia`に置き、Script向けの操作Facadeは`HestiaGame`に分離する。
- **境界のテーブルの置き場所**：境界のテーブルはそれを実装する側の`<プロジェクト>/Include/API/`に置き、`Include/API/`には境界の型だけを置く。`Include/API/`がincludeしてよいのは他のプロジェクトを含む`Include/API/`とUtilityだけで、互いの内部には触れない。配置は[全体設計](Architecture.md#フォルダ構成)を参照する。
- **接続の検証は一度だけ**：GameCoreは`GameRuntime::Create`で必須のAPI表と関数を一度だけ検証し、欠けていれば生成に失敗する。Facadeは検証済みの接続から表を取り（`assert`付き）、呼び出しのたびにEngineとの接続の有無を確かめない。Runtimeの寿命外からのFacadeの呼び出しは契約違反とする。

## ECS

- **連続配置とHandle参照**：ComponentはArchetype / Chunkの連続配列で保持し、長期参照は`EntityHandle`を使う。Componentポインタの借用は構造変更のない区間に限る。
- **構造変更の遅延反映**：Process実行中のEntity生成・Component構成変更・破棄は予約に留め、走査後またはフレーム末尾の同期点でまとめて反映する。
- **データと処理のフォルダ分離**：Componentのデータ（`ECSComponents/<機能>/`）とProcess（`ECSProcess/<機能>/`）を別のフォルダに置き、データだけを読むSerialize・Inspector・SceneがProcessとSystemを引き込まないようにする。ECSの中核（`ECS/`）は個々の機能を知らない。規則と例外は[全体設計](Architecture.md#フォルダ構成)を参照する。

## Asset

- **CPUとGPUの所有分離**：CPU Assetは`AssetSystem`、GPU資源は`GraphicsSystem`側が所有する。Assetの長期参照には型付きHandle（Index / Generation）を使う。
- **不変実体のポインタ運用と段階的なアンロード**：`Finalize()`までアドレスが不変な実体は解決済みポインタで直接運用し、GPU側の対応表やキャッシュもそのポインタをキーにしてよい（MaterialとPSOは、並べ替えのキーと共用するためHandleの`index`で引く）。回収の仕組みは、それを必要とする機能と同時に入れる。削除経路のない段階でフリーリストや遅延解放を作っても試験できないため。
  - Assetのアンロードを導入するとき：Handleの`generation`の更新、GPU側の対応表とPSOキャッシュの削除経路、GPUの完了（Fence）を待つ遅延破棄をまとめて入れる。GameのFacadeが不透明なポインタとして持つAssetも、Handleだけを持つ形へ移す。
  - RenderTexture（動的な描画先）を導入するとき：RTV・DSV・SRVのフリーリスト、Fenceの完了を待つ遅延解放、描画先とShadowMapの対応表のHandleキー化と削除経路を入れる。

## Graphics

- **依存の向き**：GraphicsはEditor・ImGui・ゲーム固有概念を知らない。Editor側が`GraphicsSystem`の汎用口（オフスクリーンビュー管理・Presentコマンド投入）を使う。
- **入力と出力の分離**：用途名（Editor / Game）ではなく、カメラの入力と出力先（RenderTarget / 将来のRenderTexture）、および`SetPresentTarget`と`IOverlayHook`の組み合わせで描画を組み立てる。
- **参照解決の境界**：メインスレッドはGUID・名前・Scene設定等の参照をCPU Asset（不変ポインタ）まで解決して渡し、GPUオブジェクト（`DXMesh`・`DXTexture`・`DXMaterial`・Bindless移行後はSRVインデックス）への最終解決はレンダースレッドで行う。
- **スレッド境界と出力系統**：スレッド境界は`GraphicsSystem`（メインスレッド窓口）と`DX12Backend`（レンダースレッド専有）の間に置く。Direct QueueとメインSwapChainは1系統に統一し、RenderDoc / PIXでの1フレーム計測とフレームペーシングの単純さを優先する（別Queueの追加はCopy Queueなどハードウェアエンジンが異なる用途に限る）。
- **可変データと同期（`Flush()`）**：描画中に変わり得るデータ（Material等）はレンダースレッド専有のスナップショットで同期し、メイン側の可変実体を直接読まない。`Flush()`はリサイズ・終了・ウィンドウ構造変更などの低頻度イベント専用とし、通常フレームでは呼ばない。
- **最低要件と段階刷新**：[最低デバイス要件](Design/SystemRequirements.md)（Feature Level 12_0・Shader Model 6.6・Resource Binding Tier 3・SSE4.2）を基準に、Phase 1（レンダースレッド分離）→Phase 2（Bindless）→Phase 3（`RenderWorld` SoA＋カリング）→Phase 4（必要時のCopy Queue）の順で進める。描画の内容の刷新は[Hybrid Rendering Pipeline](Design/Graphics/HybridPipeline.md#実装の段階)の段階に従う。

## Editor

- **利用側としての徹頭徹尾**：Editorは`Engine`・`GraphicsSystem`・ECS・`AssetSystem`の利用側に徹し、下位SystemへEditor固有の型や分岐を持ち込まない。Engine（Engine.dllの最上位のホスト）がEditorを生成することは、下位Systemへの持ち込みに当たらない。
- **Inspectorの宣言だけの例外**：Processのヘッダーには、`#if HESTIA_EDITOR`の中に`InspectorBuilder`・`InspectorLayout`の前方宣言と`BuildInspector`の宣言だけを置いてよい（Editorのヘッダーはincludeしない）。定義と専用の描画補助はEditor側の.cppに置き、Editor構成でだけビルドする。Processの登録情報が持つInspectorの関数ポインタも`#if HESTIA_EDITOR`で囲んでよい。 [Inspectorの設計](Design/Editor/Inspector.md)
- **Editorが使う操作は汎用APIにする**：Componentの退避・除去・復元、Entity階層のスナップショット、Process一覧、Staticの切り替えと親の付け替え、未登録Scriptの照会のように、Editorが必要とするECS・Transform・Sceneの操作は、Editorの名前を持たない汎用APIとして全構成に公開する。上のInspectorの例外を除き、Editorだけのための`friend`や`#if HESTIA_EDITOR`の口を下位Systemに作らない。Inputの`SetEditorCapture`だけは、[未決事項](OpenDecisions.md)のゲーム入力の抑止規則が決まった時点で名前と意味を決め直す。
- **コマンドによる遅延反映**：Worldを変更する操作はコマンド経由で記録し、パネル走査が終わった同期点でまとめて反映する。
- **外部ライブラリの無改造統合**：ImGui本体などの外部ライブラリは原則無改造のまま維持し、コールバック差し替えやラッパーでエンジンへ統合する。

## 関連リンク

- [全体設計](Architecture.md)
- [未決事項](OpenDecisions.md)
- [最低デバイス要件](Design/SystemRequirements.md)
- [レンダースレッドの設計](Design/Graphics/RenderThread.md)
- [Bindless移行の設計](Design/Graphics/Bindless.md)
- [RenderWorldとカリングの設計](Design/Graphics/RenderWorld.md)
- [自由定義InstancedStructと自動インスタンシングの設計](Design/Graphics/InstancedStruct.md)
- [ECSの設計](Design/ECS.md)
- [AssetSystemの設計](Design/AssetSystem.md)
- [Editorの設計](Design/Editor.md)
