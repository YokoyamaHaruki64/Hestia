# エンジン・ゲーム並行開発環境

> 作成: 2026-11-29  
> 状態: 設計方針（未実装）  
> 基本仕様: [SDK構成・ゲーム開発環境](./SDKArchitecture.md)

## 1. 基本方針

エンジンとゲームを並行開発する場合、Hestiaリポジトリ自体を開発用SDKとして利用する。

SDKの生成、配布、インストールは行わず、リポジトリ内のヘッダー、ツール、ビルド成果物、標準アセットを直接参照する。

通常のSDK利用環境との差異は、SDKの参照先に限定する。

## 2. リポジトリ配置

Hestiaとゲームプロジェクトを同一の親ディレクトリに配置する。

LEIRでは以下の構成とする。

```text
Development/
├── Hestia/
│   ├── Hestia.sln
│   ├── Directory.Build.props
│   ├── Application/
│   ├── Engine/
│   ├── Common/
│   ├── GameCore/
│   ├── Sandbox/
│   ├── Test/
│   ├── Tools/
│   ├── Props/
│   ├── BuiltinAssets/
│   └── Build/
│
└── LEIR/
    ├── LEIR.sln
    ├── Directory.Build.props
    ├── Game.vcxproj
    ├── Game.vcxproj.filters
    ├── Assets/
    ├── ProjectSettings/
    ├── GeneratedScript/
    └── Build/
```

親ディレクトリの絶対パスは固定しない。

Hestiaには動作検証用のSandboxを残し、LEIR固有のコードとアセットはLEIRリポジトリで管理する。

## 3. SDK参照設定

ゲームプロジェクトのDirectory.Build.propsでHestiaRootを変更する。

### LEIR/Directory.Build.props

```xml
<Project>
    <PropertyGroup>
        <GameRepositoryRoot>$(MSBuildThisFileDirectory)</GameRepositoryRoot>
        <HestiaRoot>$([MSBuild]::NormalizePath('$(GameRepositoryRoot)', '..', 'Hestia'))</HestiaRoot>
    </PropertyGroup>
</Project>
```

通常のSDK利用環境との違いはHestiaRootの定義のみとする。

専用のオーバーライド用propsは設けない。

開発用SDKと配布用SDKは、共通のprops・targetsによって参照可能な配置規約を持つ。

## 4. ビルド・開発フロー

Hestia.slnとゲーム用Solutionは独立してビルドする。

ゲーム側からエンジンのビルドは行わない。

### エンジン変更時

1. Hestiaを変更する。
2. Hestia.slnで使用する構成をビルドする。
3. ゲーム用Solutionでビルド・実行する。

ゲーム側では更新されたSDK成果物を差分同期し、必要に応じてGame.dllを再ビルドする。

### ゲーム変更時

ゲーム用Solutionのみでビルド・実行する。

Editor・Development・Shippingの構成切り替え、コード生成、起動設定は通常のSDK利用環境と共通とする。

## 5. 複数PCでの開発

LEIRでは全PCでHestiaとLEIRの両リポジトリを取得し、並行開発環境を構築する。

各PCで同じ相対ディレクトリ構成を使用し、Directory.Build.propsを共有する。

エンジンはdevブランチを利用し、各PCで必要な構成をビルドする。

## 6. LEIRの外部アセット管理

大容量アセットおよび制作元データはGoogle Driveで管理する。

対応する.metaファイルもアセットと同じ場所で管理し、GUIDを維持する。

ゲーム固有のScript、Scene、PrefabなどはLEIRリポジトリで管理する。

BuiltinAssetsはHestia側で管理する。
