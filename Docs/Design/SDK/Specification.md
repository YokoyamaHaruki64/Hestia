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
│   ├── BuiltinAssets/
│   ├── Sandbox/
│   │   ├── Game/
│   │   │   └── Game.vcxproj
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
| SDK の共通アセットルート | `<HestiaRoot>/BuiltinAssets` |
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

構成に応じて `HESTIA_EDITOR`、`HESTIA_DEVELOPMENT`、`HESTIA_TEST` を `0` または `1` に定義する。Shippingでも、ファイル内容や入力の検証と、回復しない失敗での`Fatal`による終了は維持する。契約違反は`assert`だけで扱い、Shippingでは確認しない。Hestia の内部ビルドと SDK からのビルドは、パスと構成の共通 props を取り込む。Utility は実行用に Release、Test 用に Debug を使う。

| 区分 | 各実行構成の参照先または内容 |
| --- | --- |
| ヘッダー | `H_Script.h`、`GameCore/Include/Facade/`と`GameCore/Include/ECSFacade/`のFacade、コード生成が使う`GameSetup.h`と`World.h`、`Engine/Include/API/`と`GameCore/Include/API/`の境界の型と推移的な依存。手書きの`ECSProcessAPI.h`と、生成コードが使う`SerializeFields.h`・`SerializedValue.h`は`Engine/Include/API/`に含む。共有ヘッダーはリポジトリルート基準でincludeするため、Hestiaのルートをinclude pathに含める |
| ゲームの静的リンク | Hestia の `Build/lib/x64/<構成>/GameCore.lib`、`Build/lib/x64/Release/Utility.lib`、`ThirdParty` の Release 版 DirectXTex |
| 実行時の同期 | Hestia の `Build/bin/x64/<構成>/` から `App.exe`、`Engine.dll`、`dxcompiler.dll`、`dxil.dll`。Editor構成では `assimp-vc145-mt.dll` も同期する。デバッグに使う App・Engine の PDB も同期する |
| コード生成ツール | Hestia の `Tools/MetaTool/MetaTool.exe` と `Tools/GameCodeGenerator/GameCodeGenerator.exe`。現行の `Release`・x64 ビルドを使用する |

- LEIR は Game プロジェクトを持ち、Hestia の `.vcxproj` は `ProjectReference` に含めない。`Game.dll` は `Engine.lib` をリンクせず、`GetGameRuntimeAPI` を export する。Sandbox も実行用 DLL 名は `Game.dll` とし、LEIR には LEIR が生成した DLL を配置する。
- ゲームに使う SDK ヘッダー・ライブラリ・ランタイムは同じ Hestia リビジョンから揃える。対象は v145・x64 で、対応する実行構成の成果物を参照する。
- ゲームのビルド時に SDK の必須成果物を検査する。欠けている場合は対象のファイルと Hestia 側で必要なビルド構成を表示し、ビルドを失敗させる。
- Editor 構成は `Game_raw.dll` にリンクし、起動前のビルドで `Game.dll` を配置する。Editor 内の Compile／Play では raw DLL だけを更新し、Engine が読み込み中の DLL を差し替える。 [Edit／Play](../EditorPlayMode.md#gamedll-の差し替え)
- 生成をコンパイル前に実行し、ヘッダーの変更は再コンパイル、静的ライブラリの変更は再リンクに反映する。実行用ファイルは変更のあるものをゲーム出力先へ同期する。Game の再コンパイルが不要な場合も、起動前のビルドで SDK の更新を取り込む。

## Script の生成

`Game.vcxproj` に登録され、ゲームの `Assets/` 配下にある `.cpp` を登録順で生成対象にする。MSBuild の単発生成では SDK の GameCodeGenerator と MetaTool を使い、走査と `.meta` の補完はゲーム側の `Assets/` で行う。

生成ソース、キャッシュ、GUID の取り扱いは [C++ Script の設計](../GameRuntime/CppScript.md) に従う。元の `.cpp` は IntelliSense の解析対象とし、Script 区切りマクロを補う `CppScriptIntelliSense.h` は Hestia 側から参照できる位置に置く。実際のコンパイルにはゲーム側の生成 `.cpp` を使う。保存監視を接続する際は、単発生成と同じゲームルート、対象プロジェクト、構成、SDK ツールを使う。

## 起動とアセット

1. 開発ビルドは `App.exe` の出力先に `HestiaPaths.txt` を生成する。UTF-8 の2行で、1行目はゲームのリポジトリルート、2行目は SDK ルートとする。各行は空でないパスを1つ含む。Sandbox ではゲームのリポジトリルートに `<HestiaRoot>/Sandbox` を使う。
2. Engine は `App.exe` と同じディレクトリにある設定を開く。絶対パスはそのまま使い、相対パスは設定ファイルのあるディレクトリから解決する。配布先で実行ファイルと `Assets/`、`BuiltinAssets/` を並べる場合は両行を `.` とする。
3. Engine はゲームの `Assets/` と SDK の `BuiltinAssets/` を索引化し、同じ実行用出力先の `Game.dll` をロードして Script を登録した後、ゲーム側の `Scenes/Startup.scene` を復元する。設定、アセットルート、索引、`Game.dll`、起動Sceneのいずれかに不備があれば、理由を付けて`Fatal`で終了する。 [Game.dll の起動・更新・終了](../GameRuntime/GameDLL.md#起動更新終了)

ゲーム独自のシェーダーは、`#include "Shaders/Common.hlsl"` のように `BuiltinAssets/` 基準で共有 HLSL を参照できる。

Scene・Prefab・Material のファイル参照は従来どおり `.meta` の GUID と Asset ルート相対パスを使う。Scene の保存や不足した `.meta` の作成は、起動したゲームの `Assets/` に対して行う。 [AssetDB](../Asset/AssetDB.md) ・ [Scene の保存と起動](../SceneSystem.md)
