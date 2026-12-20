# Hestiaの自動テスト

`RunTests.ps1`は`Test|x64`でEngineとGameをstatic libraryとしてビルドし、GoogleTestの実行ファイルを起動します。通常実行は`./Test/RunTests.ps1`、ビルドのみの場合は`./Test/RunTests.ps1 -BuildOnly`、テストを絞る場合は`./Test/RunTests.ps1 -Filter 'SuiteName.TestName'`を使います。

## Test構成と確認範囲

Test構成は「Editorの機能＋テスト」の構成で、`HESTIA_TEST`に加えて`HESTIA_EDITOR`も有効にします。Editorのコマンド、Inspector、Profilerの詳細表示も、Editor構成と同じソースをビルドしてテストします。Test構成のために個別の.cppを拾う特別扱いや、`HESTIA_EDITOR || HESTIA_TEST`の条件は置きません。Engineの生成にはAppのWindowが要り、Windowを渡す`ApplicationAPI`はAppだけが組み立てるため、Engineを丸ごと生成するテストは置きません。Engineの生成から終了までは`Smoke/`のsmokeで確かめます。

| 構成 | 確認方法 |
|---|---|
| Test | `RunTests.ps1`によるGoogleTest。Editorの機能を含む |
| Editor | `Smoke/`のsmoke |
| Development / Shipping | ビルドと`Smoke/`のsmoke。Editorにだけある`#if`の「無い側」は、これらのビルドで確かめる |

## テストを書くときの方針

- テストのために仕様を変えません。Test構成専用の分岐は`Logger::Fatal`のダイアログの抑止のような表示の抑止に限り、終了などの挙動は他の構成と同じにします。
- `Fatal`で終了する経路は、GoogleTestのdeath test（`EXPECT_EXIT`）で確かめます。
- `assert`で止める前提違反（null引数、二重初期化、未初期化での呼び出しなど）はテストしません。`assert`は開発中に誤用を見つけるための検査で、守るべき振る舞いではないためです。
- Textureの読み込みが使うCOMは、テストプロセスで1回だけ初期化します（`EngineTests.cpp`の`ComEnvironment`）。Fixtureごとに初期化と解除を繰り返しません。
- ファイルを書き出すテストはテスト用の一時フォルダーを使い、終了時に削除します。`Results/`などに生成物を残しません。

## ディレクトリ

| 場所 | 用途 |
|---|---|
| `Hestia_Tests/` | GoogleTestの実行ファイルを作るVisual Studioプロジェクトとテストコード |
| `Hestia_Tests/Assets/` | テストが読み込むAsset |
| `ThirdParty/GoogleTest/` | 固定したGoogleTestのソースとライセンス |
| `Smoke/` | Game.dllを読み込んだAppの起動確認（`RunGameDllSmoke.ps1`）と、Transform Facadeのヘッダーを単体で使う確認（`RunTransformFacadeConsumer.ps1`） |
| `RunGameCodeGeneratorTests.ps1` | MetaToolとGameCodeGeneratorの生成結果の確認 |
| `Build/` | Test構成のビルド生成物 |
| `Results/` | 実行ごとの結果とログ |
| `Test_Common.props` | Test構成の出力先などの共通設定 |

共通Fixtureやテスト入力データの専用フォルダーは置きません。必要になった時点で追加し、この表へ記載します。

## smoke

`Smoke/RunGameDllSmoke.ps1`はEditor、Development、Shippingの各構成でAppを起動し、終了コードとログを確かめます。Editor構成では実行フォルダーへ`EditorIcon/`を配置してから起動します。正常に起動する場合は、終了コード0と、ログにErrorとFatalの記録がないことを確かめます。Game.dllを読めない場合は、`Logger::Fatal`のダイアログを閉じた後の終了コード1と、ログに残るFatalの本文を確かめます。結果は`Results/GameDll-<実行ID>/`に保存します。

## 実行結果

`Results/<実行ID>/Summary.md`に実行全体の結果と、成功を含むテスト名・対象関数・結果の一覧を保存します。`Failures.md`には失敗したテストだけを抽出し、XMLの`<failure>`または`<error>`のメッセージ全文を記録します。メッセージにはファイル名・行番号やアサーションの詳細が含まれます。対象関数はGoogleTestの`RecordProperty("target", ...)`から取得します。

| ファイル | 用途 |
|---|---|
| `Summary.md` | 人が読む実行結果とテスト別一覧 |
| `Failures.md` | 失敗テストとエラーメッセージだけの一覧 |
| `run-summary.json` | 実行全体の件数、終了コード、ログパスなどの機械処理用データ |
| `msbuild-console.log` | ビルドの概要 |
| `msbuild.log` | ビルド診断の詳細 |
| `msbuild.binlog` | MSBuildの構造化ログ |
| `gtest-console.log` | テスト結果の表示 |
| `gtest_stdout.log` / `gtest_stderr.log` | テスト実行ファイルの標準出力と標準エラー |
| `gtest-results.xml` | GoogleTestの機械処理用結果。テスト別一覧の元データ |

BuildOnlyやビルド失敗などでテストを実行しなかった場合、GoogleTestのログやXMLは生成されません。テストが0件の場合は失敗として終了します。テスト実行ファイルがクラッシュしてXMLが生成されなかった場合も、件数0ではなく失敗として報告します。
