# Hestia と LEIR の分割・移行手順

[SDK の設計](Design.md) ・ [初回分割の仕様](Specification.md)

## 1. Hestia 側の分割

1. Hestia の変更状況を確認し、現行 `Assets/` を Sandbox の確認に必要なファイル、LEIR 固有ファイル、将来の標準アセット候補に整理する。起動 Scene が参照する Script・Material・Shader まで追い、対応する `.meta` を控える。
2. `Hestia.sln` に Sandbox を置く。現行 Game のうち検証に必要なコードとアセットを `Sandbox/` に集め、`DebugCubeGenerator` と回転 Script、起動 Scene、描画用の依存アセットを揃える。現在の `Game.vcxproj` とルートの `Assets/` を指すテスト・スモーク・IDE 項目の参照を洗い出す。Sandbox 用の参照は新しい配置へ切り替える。
3. Engine のプロジェクト参照から Game を外す。Hestia の起動時に App・Engine・Sandbox の DLL が揃うよう、起動側のビルド順を設定する。`Test` 構成は引き続き Hestia 内の静的 Game と検証用アセットで実行できるようにする。
4. [初回分割の仕様](Specification.md) に沿って、ゲームルートとツールの参照先を分け、引数でゲームの Asset ルートを受け取れるようにする。コード生成・保存監視、リンク、起動設定に必要な箇所を更新する。
5. MetaTool と GameCodeGenerator の `Release|x64` を用意してから、`Hestia.sln` の `Editor|x64` をビルドする。Sandbox の起動 Scene と Script の実行を確認する。

既存の起動 Scene 復元テストと DLL スモークを、移行時に参照先を確認する起点とする。 [GameRuntime テスト](../../../Test/Hestia_Tests/Source/GameRuntimeTests.cpp) ・ [DLL スモーク](../../../Test/Smoke/RunGameDllSmoke.ps1)

## 2. LEIR のローカルリポジトリを作成

1. Hestia の隣に LEIR の開発用ルートを用意し、ローカル Git リポジトリとして初期化する。既に LEIR の作業用フォルダがある場合は、その用途と既存の Git 管理範囲を確認してから置き場所を決める。
2. `Leir.slnx`、`Game/Game.vcxproj` と `.filters`、`Directory.Build.props` を置く。最初の起動は `Editor|x64` で行い、`HestiaRoot` は `../Hestia`、ゲームルートは Leir に設定する。Git の除外には `GeneratedScript/`、`Cache/`、`Build/` を含める。
3. LEIR 側に固有の起動 Scene と Script を 1 組置く。Scene に Script の型 GUID を記録し、`OnStart` のログなどで LEIR の Script が動いたことを確認できるようにする。生成前に Script を Game プロジェクトへ登録する。
4. Hestia をビルド済みの状態で `LEIR.sln` だけをビルドし、Game プロジェクトから起動する。SDK 側の App、Engine、依存 DLL と、LEIR が生成した `Game.dll` が同じ実行用出力先にあることを確認する。

## 3. 本体を移す前の確認

| 確認項目 | 完了条件 |
| --- | --- |
| ビルドの独立性 | Hestia 側は LEIR の配置なしで Engine と Sandbox をビルドできる。LEIR のビルド記録には Hestia の `.vcxproj` のビルドが現れない |
| Script 生成 | LEIR の Script を変更すると、単発生成と保存監視の両方が LEIR の `GeneratedScript/` に反映する。元の `.cpp` を IDE で解析でき、ビルドで生成 `.cpp` が使われる |
| 起動と編集 | LEIR の `Scenes/Startup.scene` が復元され、その Script が実行される。Editor で別名保存した Scene と `.meta` が LEIR の `Assets/` に作成される |
| SDK 更新 | Hestia を更新して再ビルドすると LEIR の実行用バイナリが更新される。ゲームのリンク入力が変わった場合は Game が再リンクされる |
| 欠落時の診断 | 必須成果物がない SDK 参照でゲームをビルドすると、不足したファイルと必要な構成が分かる |
| Hestia 側の回帰 | Sandbox が起動し、既存の `Test` と DLL スモークが Hestia のファイルだけで通る |

Hestia のビルドは [検証バッチ](../../../Tools/Verify/README.md)、C++ テストは既存の `Test/RunTests.ps1` を用いる。LEIR の確認は `LEIR.sln` のビルド・デバッグ起動で行う。

## 4. LEIR 本体を移す

1. ゲーム固有の Script、Scene、Prefab、モデル、Material、Shader と、それぞれが必要とする関連ファイルを LEIR の `Assets/` へ移す。初回の単一ルートで必要な共通 Shader なども、実行時の参照を解決できる位置に揃える。
2. 各アセットと `.meta` を一組として扱い、相対ディレクトリ、GUID、モデルの SubAsset ID を維持する。Hestia 側に残る Sandbox とテストの参照を確認してから、移管済みのゲーム固有ファイルを Hestia 側の管理から外す。旧配置を参照する設計書・実装仕様書のリンクも移行時に確認する。
3. 開発時の LEIR の `FieldGenerator` は、`HESTIA_GAME_REPOSITORY_ROOT` に `Assets` を結合してフィールドの JSON を開く。モデルは `World::Instantiate` で Prefab として展開し、ルートに配置 TRS を設定する。子をたどって展開済みの MeshRenderer を取得し、既存のスロット対応で配置ごとの Material を設定する。主要 Scene の復元、Script の実行、モデル・Material・Shader の解決を確認する。 [SDK の設計](Design.md#ゲームと-sdk-のアセットルート) ・ [Transform](../Transform.md)

分割と LEIR 本体の動作を確認した後に、ビルド構成と共通 props の再編を進める。

## 5. 標準アセットを SDK と共用する

1. Hestia の標準シェーダーを対応する `.meta` とともに `BuiltinAssets/Shaders/` へ移す。
2. Sandbox と LEIR の重複コピーを外し、LEIR 固有のシェーダーが共有 HLSL を SDK 側から読み込むようにする。
3. Sandbox と LEIR のビルドで生成した `HestiaPaths.txt` を使って起動し、ゲームの起動 Scene と共有シェーダーの読み込みを確認する。相対ルートは実行ファイルに隣接する検証用の配置で確認する。

ゲーム配布用のパッケージングは後続作業とする。
