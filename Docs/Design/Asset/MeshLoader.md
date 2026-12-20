# Meshの読み込み

`AssetTraits<Mesh>::Load`は`.mesh`ファイルをバイナリのMesh Serializerで読み、`Mesh::IsValid()`で検証したCPU Meshを返す。登録はAssetSystemが行い、登録直後に`AssetTraits<Mesh>::OnRegistered`がGraphicsSystemのstatic窓口（`GraphicsSystem::UploadMesh`）でGPU転送を依頼する。GPU Uploadだけが失敗した場合もCPU MeshとHandleは保持する。読み込みや検証に失敗した場合は`nullptr`を返し、呼び出し側は無効なHandleを受け取る。 [読み込みと登録](../AssetSystem.md#読み込みと登録) [Meshバイナリの形式](ModelImportProposal.md#mesh-バイナリ-v1)

Meshはパス指定の Assets::Load<Mesh>("Models/Chair/Leg.mesh") とGUID指定の両方で読み込める。組み込みMeshもAssetDBの仮想項目として固定GUIDと名前で解決し、同じ経路で読み込む。形状は`AssetTraits<Mesh>::Load`が生成する。 [AssetDBの設計](AssetDB.md) ・ [組み込みMesh](../AssetSystem.md#組み込みmesh)

## インポート時の座標と頂点属性

外部モデルの解析と変換はEditorのModelImporterが担当する。三角形化し、左手系・面の向き・UVの原点を既存の描画規約に合わせる。FBXは単位情報に従ってメートルに揃え、glTFはメートル、OBJは1単位を1 mとする。Meshの頂点はノードのローカル座標で保持し、配置はPrefabのLocal Transformで表す。

位置を必須とし、法線、接線、UV0、頂点色0があれば対応するStreamへ格納する。Mesh全体にない任意Streamは空にし、一部の aiMesh で欠ける場合は既定値で補う。接線の第4成分には法線・接線・従法線の向きから求めた符号を入れる。 [モデルの分割インポート](ModelImportProposal.md) ・ [MeshLoader](../../../Engine/Source/Asset/MeshLoader.cpp)
