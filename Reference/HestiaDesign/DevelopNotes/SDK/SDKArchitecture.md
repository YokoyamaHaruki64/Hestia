# SDK構成・ゲーム開発環境

> 作成: 2026-11-29  
> 状態: 設計方針（未実装）  
> 関連: [並行開発環境](./ParallelDevelopment.md) / [パッケージング](./Packaging.md)

## 1. 基本方針

エンジンとゲームのリポジトリ、Solution、ビルド環境を分離する。

ゲームプロジェクトはHestiaをSDKとして参照し、Game.dllをビルドする。ゲーム側からエンジン自体のビルドは行わない。

SDKはビルド済みのエンジン成果物、公開ヘッダー、ライブラリ、開発ツール、標準アセット、ビルド設定を提供する。

## 2. ゲームプロジェクト構成

```text
GameProject/
├── GameProject.sln
├── Directory.Build.props
├── Game.vcxproj
├── Game.vcxproj.filters
├── Assets/
├── ProjectSettings/
├── GeneratedScript/
└── Build/
```

ゲーム側は単一のGameプロジェクトを基本とする。ゲーム全体で共通する設定は `Directory.Build.props` で管理する。

## 3. ビルド構成

従来のDebug／ReleaseとEditor／Gameの組み合わせを廃止し、用途別のビルド構成に変更する。

| 構成 | Hestia | ゲーム | 用途 |
| --- | --- | --- | --- |
| Editor | ○ | ○ | ゲーム制作・編集 |
| Development | ○ | ○ | ゲーム開発・動作検証 |
| Shipping | ○ | ○ | ゲーム配布 |
| Test | ○ | ― | エンジンのテスト |

Editor・Development・Shippingでは、最適化、Release CRT（/MD）、デバッグ情報生成を共通で使用する。

DevelopmentはShippingに開発・診断機能を追加した構成とし、EditorはDevelopmentに編集機能を追加した構成とする。

| 機能 | Editor | Development | Shipping |
| --- | --- | --- | --- |
| 最適化 | ○ | ○ | ○ |
| PDB生成 | ○ | ○ | ○ |
| ImGui | ○ | × | × |
| ネイティブメニュー | ○ | × | × |
| Scene編集機能 | ○ | × | × |
| ログファイル出力 | ○ | ○ | × |
| 開発・診断機能 | ○ | ○ | × |

Shippingでも、実行時に必要なエラー処理や安全性の検証は維持する。

### 構成マクロ

| マクロ | Editor | Development | Shipping | Test |
| --- | --- | --- | --- | --- |
| HESTIA_EDITOR | 1 | 0 | 0 | 0 |
| HESTIA_DEVELOPMENT | 1 | 1 | 0 | 1 |
| HESTIA_TEST | 0 | 0 | 0 | 1 |

構成マクロはMSBuildのプロパティから定義し、エンジンとゲームで共用する。0も定義するため、判定には `#if` を使用する。

## 4. ビルド設定

propsは構成別ではなく、責務別に分離する。

```text
Props/
├── Hestia_Internal.props
├── Hestia_SDK.props
├── Hestia_Paths.props
├── Hestia_Configuration.props
├── Hestia_Common.props
├── Hestia_SDK.targets
└── GameScripts.props
```

| ファイル | 責務 |
| --- | --- |
| Hestia_Internal.props | エンジン内部向け設定の入口 |
| Hestia_SDK.props | ゲーム開発向け設定の入口・SDK参照・起動設定 |
| Hestia_Paths.props | 参照パス・出力先の定義 |
| Hestia_Configuration.props | 構成別設定・マクロの定義 |
| Hestia_Common.props | 共通コンパイル・リンク設定 |
| Hestia_SDK.targets | SDK成果物の差分同期 |
| GameScripts.props | Scriptコード生成 |

エンジン内部とゲームプロジェクトは、それぞれ対応する入口propsを読み込む。

```text
Hestia_Internal.props
├── Hestia_Paths.props
├── Hestia_Configuration.props
└── Hestia_Common.props

Hestia_SDK.props
├── Hestia_Paths.props
├── Hestia_Configuration.props
├── Hestia_Common.props
└── GameScripts.props
```

ゲームプロジェクトでは、追加でHestia_SDK.targetsを読み込む。

全構成で同じpropsを使用し、構成別の設定はprops内部の条件分岐によって適用する。

## 5. ルートパス

各リポジトリ直下のDirectory.Build.propsでルートパスを定義する。

### エンジン側

```xml
<Project>
    <PropertyGroup>
        <HestiaRoot>$(MSBuildThisFileDirectory)</HestiaRoot>
    </PropertyGroup>
</Project>
```

### ゲーム側

```xml
<Project>
    <PropertyGroup>
        <GameRepositoryRoot>$(MSBuildThisFileDirectory)</GameRepositoryRoot>
        <HestiaRoot>$(LOCALAPPDATA)\Hestia\SDK\dev</HestiaRoot>
    </PropertyGroup>
</Project>
```

Directory.Build.propsは各リポジトリが所有し、SDK共通のビルド設定は含めない。

各プロジェクトは、定義されたHestiaRootを使用して入口propsを読み込む。

SDK内部の参照パス、アセットパス、出力先はHestia_Paths.propsで構築する。

SDKの参照先とゲーム自身の出力先は分離する。中間生成物は構成・プラットフォーム・プロジェクトごとに分離する。

## 6. SDK成果物

SDKはEditor・Development・Shippingの各構成に対応する成果物を提供する。

| 成果物 | 利用方法 |
| --- | --- |
| 公開ヘッダー | 直接参照 |
| GameCore.lib | Game.dllへリンク |
| Common.lib | Game.dllへリンク |
| Application.exe | ゲーム出力先へコピー |
| Engine.dll | ゲーム出力先へコピー |
| 外部依存DLL | ゲーム出力先へコピー |
| PDB | デバッグ用にコピー |
| MetaTool | 直接実行 |
| GameCodeGenerator | 直接実行 |
| BuiltinAssets | 直接参照 |

選択されたビルド構成に対応するSDK成果物を使用し、ヘッダー・ライブラリ・バイナリ間の整合性を維持する。

成果物のコピーはMSBuildによる差分同期とする。Hestia_SDK.targetsで標準のCopyタスクを利用し、変更のないファイルのコピーを省略する。

## 7. ビルド・起動

Gameプロジェクトをスタートアッププロジェクトとし、Visual Studioからビルド・実行を行う。

ビルド・実行時は以下の処理を行う。

1. SDK成果物を差分同期する。
2. Scriptのコード生成を行う。
3. Game.dllをビルドする。
4. ゲーム出力先のApplication.exeを起動する。

| 構成 | 起動環境 |
| --- | --- |
| Editor | 編集機能付きゲーム |
| Development | 開発・診断機能付きゲーム |
| Shipping | 配布相当のゲーム |

ビルド・起動に必要な共通設定はSDK側で管理する。

## 8. アセット管理

エンジン標準アセットとゲーム固有アセットを分離する。

- BuiltinAssets：SDKが提供する標準アセット
- Assets：ゲームプロジェクトが管理する固有アセット

AssetSystem・AssetDBは複数のアセットルートに対応する。

開発時はSDKのBuiltinAssetsとゲームプロジェクトのAssetsを直接参照する。

アセットルートは実行時の初期化情報として扱い、Engine.dllに開発環境固有の絶対パスを埋め込まない。
