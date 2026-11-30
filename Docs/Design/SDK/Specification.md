# 開発用 SDK の初回分割仕様

Hestia の開発用 SDK を参照するゲームのビルド契約。対象プラットフォームは x64。

[SDK の設計](Design.md) ・ [移行手順](Migration.md)

## リポジトリとパス

```text
Development/
├── Hestia/
│   ├── Hestia.sln
│   ├── Application/
│   ├── Engine/
│   ├── GameCore/
│   ├── Utility/
│   ├── Props/
│   ├── Tools/
│   ├── Test/
│   ├── Sandbox/
│   │   ├── Sandbox.vcxproj
│   │   └── Assets/
│   └── Build/
└── LEIR/
    ├── Leir.slnx
    ├── Directory.Build.props
    ├── Game/
    │   ├── Game.vcxproj
    │   └── Game.vcxproj.filters
    ├── Assets/
    ├── GeneratedScript/
    ├── Cache/
    └── Build/
```

| 設定 | 解決方法 |
| --- | --- |
| `GameRepositoryRoot` | LEIR の `Directory.Build.props` があるディレクトリ |
| `HestiaRoot` | 開発用 SDK として参照する Hestia のルート。隣接配置ではゲームルートから `../Hestia` を解決する |
| ゲームのアセットルート | `<GameRepositoryRoot>/Assets` |
| 生成ソースと生成キャッシュ | ゲームルートの `GeneratedScript/` と `Cache/GameCodeGenerator/` |
| ゲームの実行ファイルと DLL の配置 | ゲームルートの `Build/bin/<Platform>/<Configuration>/` |
| ゲームの中間出力 | ゲームルートの `Build/obj/<Platform>/<Configuration>/<ProjectName>/` |

ゲームルートと SDK ルートは MSBuild のプロジェクト評価時に解決し、Solution を開く場所やシェルの作業ディレクトリに依存させない。`GeneratedScript/`、`Cache/`、`Build/` はゲーム側の Git 管理対象から外す。

Hestia の内部プロジェクトは `Hestia_Internal.props`、ゲームは `Hestia_SDK.props` を入口にする。両者は `Hestia_Paths.props` と `Hestia_Configuration.props` を共有する。ゲームの出力・中間生成物はゲーム側のルートに置き、ランタイムの同期は `Hestia_SDK.targets` が担当する。

## SDK 参照とビルド

| 構成 | 編集メニュー | 開発診断・ファイルログ | コンパイル |
| --- | --- | --- | --- |
| `Editor` | 有効 | 有効 | 最適化、`/MD`、PDB |
| `Development` | 無効 | 有効 | 最適化、`/MD`、PDB |
| `Shipping` | 無効 | 無効 | 最適化、`/MD`、PDB |
| `Test`（Hestia のみ） | 無効 | 有効 | `/MDd`、テスト用静的リンク |

構成に応じて `HESTIA_EDITOR`、`HESTIA_DEVELOPMENT`、`HESTIA_TEST` を `0` または `1` に定義する。Shipping でも実行時の検証、終了処理、エラー時の戻り値を維持する。Hestia の内部ビルドと SDK からのビルドは、パスと構成の共通 props を取り込む。Utility は実行用に Release、Test 用に Debug を使う。

| 区分 | 各実行構成の参照先または内容 |
| --- | --- |
| ヘッダー | `H_Script.h`、Facade、コード生成が使う `GameSetup.h` と `World.h`、共有型と推移的な依存。`ECSProcessAPI.generated.h` を含む。既存の include パスを解決できるようにする |
| ゲームの静的リンク | Hestia の `Build/lib/x64/<構成>/GameCore.lib`、`Build/lib/x64/Release/Utility.lib`、`ThirdParty` の Release 版 DirectXTex |
| 実行時の同期 | Hestia の `Build/bin/x64/<構成>/` から `App.exe`、`Engine.dll`、`dxcompiler.dll`、`dxil.dll`、`assimp-vc145-mt.dll`。デバッグに使う App・Engine の PDB も同期する |
| コード生成ツール | Hestia の `Tools/MetaTool/MetaTool.exe` と `Tools/GameCodeGenerator/GameCodeGenerator.exe`。現行の `Release`・x64 ビルドを使用する |

- LEIR は Game プロジェクトを持ち、Hestia の `.vcxproj` は `ProjectReference` に含めない。`Game.dll` は `Engine.lib` をリンクせず、`GetGameRuntimeAPI` を export する。Sandbox も実行用 DLL 名は `Game.dll` とし、LEIR には LEIR が生成した DLL を配置する。
- ゲームに使う SDK ヘッダー・ライブラリ・ランタイムは同じ Hestia リビジョンから揃える。対象は v145・x64 で、対応する実行構成の成果物を参照する。
- ゲームのビルド時に SDK の必須成果物を検査する。欠けている場合は対象のファイルと Hestia 側で必要なビルド構成を表示し、ビルドを失敗させる。
- 生成をコンパイル前に実行し、ヘッダーの変更は再コンパイル、静的ライブラリの変更は再リンクに反映する。実行用ファイルは変更のあるものをゲーム出力先へ同期する。Game の再コンパイルが不要な場合も、起動前のビルドで SDK の更新を取り込む。

## Script の生成

`Game.vcxproj` に登録され、ゲームの `Assets/` 配下にある `.cpp` を登録順で生成対象にする。MSBuild の単発生成では SDK の GameCodeGenerator と MetaTool を使い、走査と `.meta` の補完はゲーム側の `Assets/` で行う。

生成ソース、キャッシュ、GUID の取り扱いは [C++ Script の設計](../GameRuntime/CppScript.md) に従う。元の `.cpp` は IntelliSense の解析対象とし、Script 区切りマクロを補う `CppScriptIntelliSense.h` は Hestia 側から参照できる位置に置く。実際のコンパイルにはゲーム側の生成 `.cpp` を使う。保存監視を接続する際は、単発生成と同じゲームルート、対象プロジェクト、構成、SDK ツールを使う。

## 起動とアセット

1. Visual Studio は Game プロジェクトをビルドし、ゲームの実行用出力にある `App.exe` を起動する。Leir のデバッガの作業ディレクトリは `Game/` とする。
2. Engine は作業ディレクトリから `../Assets` を参照する。Sandbox の作業ディレクトリは自身の `Assets/` に設定する。
3. Engine は指定された単一ルートを索引化し、同じ実行用出力先の `Game.dll` をロードして Script を登録した後、そのルートの `Scenes/Startup.scene` を復元する。ルートが無効、または起動 Scene の読み込みに失敗した場合は、対象パスと原因を報告して起動を失敗させる。

Scene・Prefab・Material のファイル参照は従来どおり `.meta` の GUID と Asset ルート相対パスを使う。Scene の保存や不足した `.meta` の作成は、起動したゲームの `Assets/` に対して行う。 [AssetDB](../Asset/AssetDB.md) ・ [Scene の保存と起動](../SceneSystem.md)
