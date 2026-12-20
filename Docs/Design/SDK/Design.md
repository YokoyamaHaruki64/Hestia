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

1. Solution とフォルダの所有を分け、Sandbox と外部ゲームを独立して起動できるようにする。
2. 外部ゲームで経路を確認した後、LEIR の本体を移す。移行中はゲームごとに単一の `Assets/` を使い、そのゲームが必要とするアセットと `.meta` を同じルートに揃える。
3. パス、共通設定、構成別設定、SDK ファイルの同期を分ける。`Editor`、`Development`、`Shipping` と Hestia 専用の `Test` を [SDK の仕様](Specification.md) に従って構成する。

## ゲームと SDK のアセットルート

- `Hestia_Paths.props` は `GameRepositoryRoot` と `HestiaRoot` を、該当プロジェクトで利用できる C++ のワイド文字列マクロ `HESTIA_GAME_REPOSITORY_ROOT` と `HESTIA_SDK_ROOT` に展開する。
- Engine は実行ファイルに隣接する `HestiaPaths.txt` からゲームと SDK のルートを読み、`Assets` と `BuiltinAssets` をそれぞれ結合する。開発ビルドは各ルートの絶対パスを生成する。配布時は同じ設定に配布先で解決できる相対パスを記録する。 [起動とアセット](Specification.md#起動とアセット)
- AssetDB は両ルートを一つの相対パス・GUID 索引として公開する。重複を検出すると、重複したすべての項目を索引から除外し、両方のファイルを`Error`で報告して起動を続ける。Scene の読み込みと保存、および実行時の `.meta` の作成・更新先はゲーム側に限定する。 [AssetDB](../Asset/AssetDB.md)
- SDK が管理する標準シェーダーとその `.meta` は `BuiltinAssets/Shaders/` に置く。DXC はソースのディレクトリの後に、AssetDB と同じ `BuiltinAssets` をインクルードパスとして検索する。

ゲーム配布用のパッケージングは後続作業とする。
