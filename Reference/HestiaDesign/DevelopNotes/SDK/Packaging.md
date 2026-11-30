# ゲームパッケージング

> 作成: 2026-11-29  
> 状態: 設計方針（未実装）  
> 基本仕様: [SDK構成・ゲーム開発環境](./SDKArchitecture.md)

## 1. 基本方針

パッケージングはShipping構成のビルドとは独立した処理とする。

パッケージング処理はEngineから分離し、独立した開発ツールとして実装する。

```text
Tools/
├── MetaTool/
├── GameCodeGenerator/
└── PackageTool/
```

PackageToolはゲームのビルドから配布パッケージの生成までを一括して行う。

Engineは配布されたアセットの読み込みを担当し、パッケージング処理自体は持たない。

## 2. PackageToolの責務

- ゲームプロジェクトおよびSDKの参照先の解決
- MSBuildによるShipping構成のゲームビルド
- SDK成果物およびゲーム成果物の収集
- 配布用アセットの生成・収集
- 開発専用ファイルの除外
- 配布パッケージの生成

アセットの変換・圧縮・最適化など、配布用アセットを生成する処理もPackageTool側の責務とする。

EngineとPackageToolで共通して必要となるアセット形式の定義やシリアライズ処理は、共通コードとして管理する。

## 3. ビルド処理

SDKにはShipping構成のエンジン成果物を事前に用意する。

PackageToolは内部からMSBuildを実行し、ゲームプロジェクトをShipping構成でビルドする。

エンジン自体のビルドは行わない。

通常のゲームビルドと同様に、SDKのライブラリ参照、Scriptコード生成、成果物同期を行う。

## 4. パッケージング処理

```text
PackageTool
    │
    ├── プロジェクト・SDKの参照先解決
    ├── Shipping構成のゲームビルド
    ├── バイナリの収集
    ├── アセット処理
    └── 配布パッケージの生成
```

開発用SDKと配布用SDKで共通のパッケージング処理を使用する。

## 5. 配布パッケージ

配布パッケージには、ゲームの実行に必要な成果物のみを格納する。

```text
Package/
├── Application.exe
├── Engine.dll
├── Game.dll
├── 外部依存DLL
├── BuiltinAssets/
└── Assets/
```

配布パッケージはSDKおよび開発ツールに依存しない。

PDBは配布パッケージとは別に保管する。

アセットルートは実行ファイルの配置先を基準として解決し、開発環境の絶対パスには依存しない。

## 6. 呼び出し方式

PackageToolは独立した実行ファイルとして提供する。

```text
Editor ──────┐
MSBuild ─────┼── PackageTool.exe
CLI・CI ─────┘
```

EditorやビルドシステムはPackageToolを外部プロセスとして起動する。

呼び出し元にはパッケージング処理を実装せず、PackageToolに処理を集約する。

MSBuildからPackageToolを起動する場合は、通常のBuildとは独立したターゲットとする。
