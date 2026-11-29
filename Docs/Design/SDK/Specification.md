# 開発用 SDK の初回分割仕様

実装予定の契約。初回の外部ゲームの確認構成は `Debug_Editor|x64`。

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
│   ├── Build/
│   └── Library/
└── LEIR/
    ├── LEIR.sln
    ├── Directory.Build.props
    ├── Game.vcxproj
    ├── Game.vcxproj.filters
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

## SDK 参照とビルド

| 区分 | `Debug_Editor`・x64 の参照先または内容 |
| --- | --- |
| ヘッダー | `H_Script.h`、Facade、コード生成が使う `GameSetup.h` と `World.h`、共有型と推移的な依存。`ECSProcessAPI.generated.h` を含む。既存の include パスを解決できるようにする |
| ゲームの静的リンク | Hestia の `Build/lib/x64/Debug_Editor/GameCore.lib` と `Library/Debug/Utility.lib`。現行設定がゲームのリンクに要求する `DirectXTex_Debug.lib` も Hestia の依存物から解決する |
| 実行時の同期 | Hestia の `Build/bin/x64/Debug_Editor/` から `App.exe`、`Engine.dll`、`dxcompiler.dll`、`dxil.dll`、`assimp-vc145-mt.dll`。デバッグに使う App・Engine の PDB も同期する |
| コード生成ツール | Hestia の `Tools/MetaTool/MetaTool.exe` と `Tools/GameCodeGenerator/GameCodeGenerator.exe`。現行の `Release`・x64 ビルドを使用する |

- LEIR は Game プロジェクトを持ち、Hestia の `.vcxproj` は `ProjectReference` に含めない。`Game.dll` は `Engine.lib` をリンクせず、`GetGameRuntimeAPI` を export する。Sandbox も実行用 DLL 名は `Game.dll` とし、LEIR には LEIR が生成した DLL を配置する。
- ゲームに使う SDK ヘッダー・ライブラリ・ランタイムは同じ Hestia リビジョンから揃える。対象は v145・x64・現行の `Debug_Editor` 設定で、ゲームの CRT は `/MDd` を使う。
- ゲームのビルド時に SDK の必須成果物を検査する。欠けている場合は対象のファイルと Hestia 側で必要なビルド構成を表示し、ビルドを失敗させる。
- 生成をコンパイル前に実行し、ヘッダーの変更は再コンパイル、静的ライブラリの変更は再リンクに反映する。実行用ファイルは変更のあるものをゲーム出力先へ同期する。Game の再コンパイルが不要な場合も、起動前のビルドで SDK の更新を取り込む。

## Script の生成と保存監視

`Game.vcxproj` に登録され、ゲームの `Assets/` 配下にある `.cpp` を登録順で生成対象にする。MSBuild の単発生成と保存監視は、同じゲームルート、対象プロジェクト、構成とプラットフォーム、SDK ツールを参照する。Generator から起動する MetaTool も SDK 側の実行ファイルを使い、走査と `.meta` の補完はゲーム側の `Assets/` で行う。

生成ソース、キャッシュ、GUID の取り扱いは [C++ Script の設計](../GameRuntime/CppScript.md) に従う。元の `.cpp` は IntelliSense の解析対象とし、Script 区切りマクロを補う `CppScriptIntelliSense.h` は Hestia 側から参照できる位置に置く。実際のコンパイルにはゲーム側の生成 `.cpp` を使う。保存監視はゲーム側の `.vcxproj` と実際に読み込む Script ビルド設定から対象を取得し、コード生成までを担当する。

## 起動とアセット

1. Visual Studio は Game プロジェクトをビルドし、ゲームの実行用出力にある `App.exe` を起動する。デバッガの作業ディレクトリは実行用出力先とする。
2. 起動引数 `--assets-root "<ゲームの Assets の絶対パス>"` を App に渡す。App はルートを起動情報として Engine に渡し、Engine は `AssetSystem::Initialize` に指定する。Sandbox の起動でも自身の `Assets/` を渡す。引数を使わない既存の起動経路では現行の既定ルートを使用する。
3. Engine は指定された単一ルートを索引化し、同じ実行用出力先の `Game.dll` をロードして Script を登録した後、そのルートの `Scenes/Startup.scene` を復元する。ルートが無効、または起動 Scene の読み込みに失敗した場合は、対象パスと原因を報告して起動を失敗させる。

Scene・Prefab・Material のファイル参照は従来どおり `.meta` の GUID と Asset ルート相対パスを使う。Scene の保存や不足した `.meta` の作成は、起動したゲームの `Assets/` に対して行う。 [AssetDB](../Asset/AssetDB.md) ・ [Scene の保存と起動](../SceneSystem.md)
