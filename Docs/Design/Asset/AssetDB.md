# AssetDBの設計

AssetDBはゲームとSDKのAssetルートを走査し、ファイルのGUIDとルート相対パスの索引を作る。AssetのGUIDは対応する .meta に保存する。組み込みMeshは、物理ファイルを持たない仮想的な項目として同じ索引に入れる。

[AssetSystemの設計](../AssetSystem.md) ・ [AssetメタデータとMetaTool](MetaTool.md) ・ [モデルの分割インポート](ModelImportProposal.md)

## .metaの形式

対応拡張子と .meta の形式は [AssetメタデータとMetaTool](MetaTool.md) に定める。FBX、OBJ、glTF、GLBはインポート元の素材とし、Importerが展開するMesh、Material、Prefabを個別に登録する。

## 起動時の索引作成

AssetDB::InitializeはゲームのAssetルートとSDKの読み取り専用Assetルートを走査する。ゲームのMesh、Material、Prefabと、SDKの全Assetには .meta を必須とする。ゲームのその他の対応ファイルは .meta がなければ発行する。必須の .meta がない場合、型やGUIDが不正な場合、ルート間を含め相対パスまたはGUIDが重複した場合は、ファイル内容の検証の失敗として回復する。該当する項目を索引から除外し、パスと理由を`Error`で記録して走査を続ける。重複では、どちらが正しいかを決められないため、重複したすべての項目を除外する。除外した項目を参照するAssetは、参照先の欠落として扱われる。Assetルートが存在しない・読めないなど、走査そのものができない場合だけを初期化の失敗とし、失敗した場所で理由を付けて`Logger::Fatal`で終了する。 [走査と作成の順序](MetaTool.md#走査と作成の順序)

走査の後、組み込みMeshの仮想項目（固定GUIDと`Cube`などの名前、型は`Mesh`）を索引へ加える。仮想項目の名前はルート相対パスと同じ重複検査の対象にする。名前とGUIDの対応表は`AssetTraits<Mesh>::Load`の形状の選択と共有する。 [組み込みMesh](../AssetSystem.md#組み込みmesh)

AssetInfoはGUID、型、所属ルートを示すフラグ、ルート相対パスを持つ。FindByGuidとFindByPathは同じAssetInfoを返す。SourcePathは所属ルートと相対パスから物理パスを組み立てる。仮想項目は物理パスを持たず、FindByGuidとFindByPathでファイルと同じに解決される。

## Asset参照とクラスの責務

| 要素 | 責務 |
| --- | --- |
| AssetGuid | ファイルや組み込みMeshの永続参照を保持する。 |
| AssetSystem / AssetAPI | パスとGUIDをDBで同じ項目に解決し、`AssetTraits<T>::Load`が作ったCPU Assetを登録して型付きHandleを返す。 |
| `AssetTraits<T>` | DBで解決した読み込み元（`AssetSource`）からCPU Assetを作って返す。登録はしない。 |
| AssetStorage | ファイル由来のAssetと組み込みMeshをGUIDだけで索引化し、CPU Assetを所有する。名前の索引は持たない。 |
| Prefab / Scene | 保存時はGUIDを記録し、復元時に型付きHandleへ解決する。MeshやMaterialが欠けた参照は未設定として復元する。 |
| Graphics | HandleのIndexからGPU資源を取得し、Generationを照合する。 |

YAMLのAsset参照は {guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572} として保存する。組み込みMeshもDBの仮想項目として固定GUIDで解決する。 [組み込みMesh](../AssetSystem.md#組み込みmesh)

## 追加・移動・改名

Importerと新規保存は、Asset本体と .meta を揃えてからRegisterFileで索引へ追加する。エクスプローラーなどで移動・改名する場合は、本体と .meta をセットで移す。次回の走査で新しいパスを反映し、既存のGUIDで解決する。コードからパスを指定している箇所は新しいパスに揃える。
