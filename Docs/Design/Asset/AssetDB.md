# AssetDBの設計

AssetDBはゲームとSDKのAssetルートを走査し、ファイルのGUIDとルート相対パスの索引を作る。AssetのGUIDは対応する .meta に保存する。

[AssetSystemの設計](../AssetSystem.md) ・ [AssetメタデータとMetaTool](MetaTool.md) ・ [モデルの分割インポート](ModelImportProposal.md)

## .metaの形式

対応拡張子と .meta の形式は [AssetメタデータとMetaTool](MetaTool.md) に定める。FBX、OBJ、glTF、GLBはインポート元の素材とし、Importerが展開するMesh、Material、Prefabを個別に登録する。

## 起動時の索引作成

AssetDB::InitializeはゲームのAssetルートとSDKの読み取り専用Assetルートを走査する。ゲームのMesh、Material、Prefabと、SDKの全Assetには .meta を必須とする。ゲームのその他の対応ファイルは .meta がなければ発行する。型やGUIDが不正な場合と、ルート間を含め相対パスまたはGUIDが重複した場合は、対象を記録して初期化を失敗させる。 [走査と作成の順序](MetaTool.md#走査と作成の順序)

AssetInfoはGUID、型、所属ルートを示すフラグ、ルート相対パスを持つ。FindByGuidとFindByPathは同じAssetInfoを返す。SourcePathは所属ルートと相対パスから物理パスを組み立てる。

## Asset参照とクラスの責務

| 要素 | 責務 |
| --- | --- |
| AssetGuid | ファイルや組み込みMeshの永続参照を保持する。 |
| AssetSystem / AssetAPI | パスとGUIDを同じLoaderへ渡し、型付きHandleを返す。 |
| 型別Loader | DBで解決した正規Assetのファイルを読み、CPU Assetを登録する。 |
| AssetStorage | ファイル由来のAssetと組み込みMeshをGUIDで索引化し、CPU Assetを所有する。手動登録には名前の索引を使う。 |
| Prefab / Scene | 保存時はGUIDを記録し、復元時に型付きHandleへ解決する。MeshやMaterialが欠けた参照は未設定として復元する。 |
| Graphics | HandleのIndexからGPU資源を取得し、Generationを照合する。 |

YAMLのAsset参照は {guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572} として保存する。組み込みMeshはAssetSystemが固定GUIDで解決する。 [組み込みMesh](../AssetSystem.md#組み込みmesh)

## 追加・移動・改名

Importerと新規保存は、Asset本体と .meta を揃えてからRegisterFileで索引へ追加する。エクスプローラーなどで移動・改名する場合は、本体と .meta をセットで移す。次回の走査で新しいパスを反映し、既存のGUIDで解決する。コードからパスを指定している箇所は新しいパスに揃える。
