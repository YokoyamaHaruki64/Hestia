# Hestia SDK 利用ガイド

ゲームの C++ Script から使える操作を、System ごとにまとめる。Script では [`H_Script.h`](../../GameCore/Include/H_Script.h) をインクルードし、`HestiaGame` の Facade と公開型を使う。

## SDK の準備

- ゲームプロジェクトの `HestiaRoot` に、SDK として使う Hestia のチェックアウトを指定する。LEIR の既定は隣接する `Hestia/`。
- ヘッダー、生成済みヘッダー、静的ライブラリ、開発ツール、ランタイムを同じ Hestia リビジョンで揃える。ゲームと同じ `Editor`、`Development`、`Shipping` の x64 成果物を使う。
- ゲームの `Game.vcxproj` は `Hestia_SDK.props` と `Hestia_SDK.targets` を取り込む。ビルドすると、開発用の `HestiaPaths.txt` と起動ファイルがゲームの出力先に揃う。

必要な成果物と配置は [SDK のビルド仕様](../Design/SDK/Specification.md#sdk-参照とビルド)、Script の追加方法は [C++ Script](Script.md) を参照する。利用する SDK と同じチェックアウトのガイドを読む。

## Script から使える System

| System | Script から行える操作 |
| --- | --- |
| [Time](Time.md) | 通常・固定更新の時間と経過時間の取得、時間倍率の設定 |
| [Input](Input.md) | キーボードとマウスの入力取得、カーソルの範囲・表示設定 |
| [Log](Log.md) | 呼び出し位置を含むログの記録 |
| [Asset](Asset.md) | パス・GUID での取得、Material の Shader とプロパティの操作 |
| [Scene](Scene.md) | 現在の Scene の参照、Scene 切り替えの予約 |
| [ECS](ECS/README.md) | Entity の生成・検索・状態変更、公開 Process の追加・取得 |

ECS の公開 Process は [Transform](ECS/Transform.md) と [MeshRenderer](ECS/MeshRenderer.md)。GameRuntime が管理する Script の付け外しや参照の使い方は [C++ Script](Script.md) にまとめる。
