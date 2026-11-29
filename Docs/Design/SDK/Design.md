# Hestia SDK の設計

Hestia と LEIR の開発環境を分割する計画。実装前。

[初回分割の仕様](Specification.md) ・ [移行手順](Migration.md)

## 目的

Hestia の変更とゲームの変更を別のリポジトリ、Solution、ビルドで扱う。Hestia のチェックアウトとそのビルド成果物を開発用 SDK として使い、LEIR は公開ヘッダー・静的ライブラリ・開発ツールを参照して `Game.dll` をビルドする。Hestia のビルドは LEIR のチェックアウトを要求せず、LEIR のビルドから Hestia のプロジェクトを起動しない。

## 所有と依存

| 所有者 | 管理するもの |
| --- | --- |
| Hestia | `Hestia.sln`、App、Engine、GameCore、Utility、開発ツール、エンジンのビルド設定、Sandbox、テスト |
| LEIR | `LEIR.sln`、`Game.vcxproj`、ゲーム固有のコードとアセット、その `.meta`、ゲーム側のビルド・起動設定 |

App は `Engine.dll` をロードし、Engine は App と同じディレクトリの `Game.dll` をロードする。GameCore と Utility はゲーム側の静的リンク入力に含める。ゲームのソースは既存の `HestiaGame` Facade と公開型を使い、DLL の接続は既存の `GetEngineAPI` と `GetGameRuntimeAPI` を使う。 [Game.dll](../GameRuntime/GameDLL.md) ・ [Game 向け API](../GameRuntime/APIArchitecture.md)

Sandbox は Hestia の起動・描画・Script 検証用 Game を所有する。Engine のビルドから Sandbox への依存を外し、Hestia 側の起動操作で App・Engine・Sandbox を揃える。`Test` で必要な静的 `Game.lib` と検証用アセットも Hestia 側で完結させる。

## 並行開発

- Hestia と LEIR は同じ親ディレクトリに置ける。LEIR は SDK を指す `HestiaRoot` を持ち、親ディレクトリの絶対パスは共有設定に書かない。
- エンジンを変更したら、Hestia の対象構成をビルドしてから LEIR のビルド・起動を行う。変更されたヘッダー・ライブラリはゲーム側のコンパイル・リンクに反映し、実行ファイルとランタイム DLL は LEIR の出力先に同期する。
- ゲームを変更したら、LEIR の Solution でビルド・起動する。Script の生成物・キャッシュ、中間ファイル、実行用のバイナリは LEIR 内に置く。
- 複数 PC で同じ相対配置を使えば、LEIR の参照設定を共有できる。エンジンとゲームの組み合わせを再現するときは、両リポジトリのリビジョンと構成を確認する。

## 導入順

1. Solution とフォルダの所有を分け、現行の `Debug_Editor|x64` で Sandbox と外部ゲームを起動できるようにする。この段階で必要な props の変更は、既存の構成を別リポジトリから参照するためのパス、リンク、コード生成、同期、起動設定に限る。
2. 外部ゲームで経路を確認した後、LEIR の本体を移す。移行中はゲームごとに単一の `Assets/` を使い、そのゲームが必要とするアセットと `.meta` を同じルートに揃える。
3. 分割後の実際の設定をもとに、`Editor / Development / Shipping` への再編と props の責務分割を設計する。CRT・最適化・PDB・診断機能・`Test` への影響は構成の再編時に決める。

標準アセットを SDK の `BuiltinAssets/` として共用する段階で、複数ルートのパス・GUID 解決、Scene 保存先、メタデータの書き込み先を定める。ゲーム配布用のパッケージングは、ゲームをビルドして起動する工程から独立した後続作業とする。 [AssetDB](../Asset/AssetDB.md) ・ [起動 Scene](../SceneSystem.md#起動scene)
