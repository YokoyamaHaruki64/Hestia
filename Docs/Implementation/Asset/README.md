# Assetの処理・構造

[全体索引](../README.md) / [型](Types.md) / [Assetの設計](../../Design/AssetSystem.md) / [MaterialShader と Forward 描画](../Graphics/MaterialShader.md)

[AssetDBの設計](../../Design/Asset/AssetDB.md) ・ [Prefabの保存と展開](../ECS/README.md#prefabの保存と展開)

[AssetSystem.cpp](../../../Engine/Source/Asset/AssetSystem.cpp) ・ [AssetLoader.cpp](../../../Engine/Source/Asset/AssetLoader.cpp) ・ [AssetDB.cpp](../../../Engine/Source/Asset/AssetDB.cpp) ・ [AssetData.h](../../../Engine/Include/Asset/AssetData.h)

## 所有とAsset参照の解決

AssetSystemはAssetDBと型別のLoader・Storageを所有し、GraphicsSystemを借用する。単一インスタンスでMesh、Texture、MaterialShader、Material、Prefabを保持する。Graphicsが未初期化の場合もCPU側は利用できる。

AssetDB は初期化時にゲームの `Assets/` と SDK の `BuiltinAssets/` を再帰走査し、相対パスと GUID を共通の索引に登録する。各索引項目は所属ルートを保持する。ゲーム側では型に応じて不足する .meta を作り、Mesh・Material・Prefab には既存の .meta を求める。必須の `.meta` の不足（SDK 側はすべて必須）、型や GUID の不正、ルート間を含む相対パスや GUID の重複は、その項目（重複は重複したすべて）を索引から除いて `Error` を記録し、走査を続ける。ルートを走査できない場合だけ `Logger::Fatal` で終了する。本体のない `.meta` は警告して索引から外す。拡張子の対応と `.meta` の読み書きは、Engine・MetaTool・GameCodeGenerator が共有する `AssetMetadata.cpp` にある。エンジンが保存した新規ファイルはその場で登録し、ディスク上の追加や改名は起動時に取り込む。 [拡張子とメタデータの契約](../../Design/Asset/MetaTool.md)

ファイルのパスはAssetルートからの相対パスで指定する。たとえば `Load<Texture>("Textures/Icon.png")`。パス指定はDBでGUID に解決する。 `Load<T>(AssetGuid)` も同じ型別キャッシュを使い、ロード済みなら同じHandleを返す。ロード後は型付きHandleのIndexとGenerationでCPU・GPU資源を引く。手動登録には名前の索引を使う。

組み込みMeshは`Cube`、`Plane`、`Quad`、`Sphere`。名前を固定GUIDの AssetGuid に解決してロードする。形状ごとの生成関数は初回Load時に呼び、通常のMesh登録・GPU Upload経路を通す。Scene・Prefabはこの参照で復元できる。寸法・分割数は[Asset設計](../../Design/AssetSystem.md#組み込みmesh)を参照。

## YAML Asset の保存

`AssetSystem::Save` は Material の Handle、Scene の複数ルート、Prefab のルートと名前をそれぞれ受け取る。共通処理がパスを確定し、型別の `Serializer<T>` が `ryml::Tree` を組み立て、`YamlWriter` が同じディレクトリの一時ファイルから書き出しを確定する。新規保存ではGUIDを先に発行し、本体と .meta が揃った後に `AssetDB::RegisterFile()` を呼び、成功時は Asset ルートからの相対パスを返す。 [保存の入口](../../../Engine/Source/Asset/AssetSystem.cpp) ・ [型別 Serializer](../../../Engine/Include/Serialize/Serializer.h) ・ [YAML の読み書き](../../../Engine/Source/Serialize/YamlFile.cpp)

明示パスはゲームの `Assets/` 内かつ対象型の拡張子を条件とする。既存ファイルへの上書きでは GUID を維持する。元ファイルも指定先もない場合はゲーム側のルート直下に作り、使用済みの候補には連番を付ける。Scene・Prefab は `EntitySerializer.cpp` で階層の変換を共有する。 [保存先の契約](../../Design/AssetSystem.md#yaml-asset-の保存)

新規 Prefab は登録直後にロードできる。ロード済みの Prefab を別のスナップショットで上書きした場合、ファイルは更新され、ロード済みの実体は AssetSystem の再初期化まで保持される。

## 単独 Material の保存と読み込み

`.material` は `version: 2`、Shader の `AssetGuid`、Property 名をキーにした値を持つ。Loader は Shader から型と既定値を得て、Texture 参照を解決してから、検証済みの Material を登録する。パスと `{guid}` で同じ Storage の実体を引く。保存は Shader の既定値との差分を出し、単独ファイルの Handle でパスを省略した場合は元のファイルを上書きする。 [MaterialSerialization.cpp](../../../Engine/Source/Asset/MaterialSerialization.cpp) ・ [Material の保存形式](../../Design/Asset/MaterialSerialization.md)

## モデルの分割インポート

EditorのFileメニューからModelImporterを呼ぶ。Assimpでノード階層を読み、Local TRSを持つPrefab、描画ノード単位のMesh、使用するMaterialを展開する。各AssetのGUIDを確定してから、PrefabのMeshRendererへSlot順に参照を保存する。Importerが本体と .meta を書き、AssetDBへ登録する。 [ModelImporter.cpp](../../../Engine/Source/Asset/ModelImporter.cpp) ・ [分割インポートの設計](../../Design/Asset/ModelImportProposal.md)

ランタイムでは型別Loaderが各ファイルを読む。Meshはバイナリを検証してCPUデータを復元し、AssetSystemの登録後処理がGPUへアップロードする。Prefab・Scene展開時の未解決参照は空として扱う。描画パスは空のSlotにMissingMaterialを使い、Meshが空のEntityは描画を省く。再保存では空の参照を `null` にする。Assimpのリンクと配布はEditorとTestに限定する。 [MeshLoader.cpp](../../../Engine/Source/Asset/MeshLoader.cpp) ・ [MeshRendererAPI.cpp](../../../Engine/Source/API/ECSProcess/MeshRendererAPI.cpp) ・ [ForwardRenderPass.cpp](../../../Engine/Source/Graphics/ForwardRenderPass.cpp)

## 登録と転送

MeshのRegisterは生ポインタの所有権を呼び出し時点で受け取り、unique_ptrで管理する。失敗時も所有権を消費する。空名、衝突、不正Meshなどを拒否し、CPU登録後にGPUへ転送する。GPU転送失敗でもCPU AssetとHandleを保持する。Textureの手動Registerは拒否する。

Texture LoaderはDirectXTexのWIC読込で単一2D画像をデコードする。配列・複数Mip等を拒否し、RGBA8 UNORMまたはsRGBへ変換する。CPU Textureを先に登録し、同じHandleでGraphicsへ画素を転送する。画素はCPU Assetに恒久保持せず、Loader内の一時画像からUpload Resourceへコピーする。

MaterialShaderは `.matsh` を読み込んでCPU Assetとして登録する。Material は単独ファイル、モデルからの生成、Shader を設定した手動登録の各経路で Storage に入る。Propertyの配置や両者の寿命については[MaterialShaderの実装仕様](../Graphics/MaterialShader.md)を参照。

## 検証と寿命

Meshは位置とindexが必須。任意属性は空または位置と同数とし、index範囲と各Bufferのuint32サイズ内への収まりを検査する。SubMeshの範囲は共通index列に収まる必要があり、未指定時は全indexをMaterialSlot 0として扱う。TextureDescは正の寸法、1Mip、対応する二つのformatを条件とする。

Getの戻り値は非所有ポインタで、AssetSystem.Finalizeまで有効。個別unloadやslot再利用を公開する実装はない。FinalizeはCPU側のStorage/DB/Loaderを解放し、GraphicsのGPU StorageはGraphics自身が終了時に解放する。有効なCPU HandleだけではGPU登録を保証しない。

### 検証記録

- 2026-11-20にEngine `Debug_Editor|x64` ビルドとAssetDB・AssetStorage・Prefabのテスト6件が成功。 [AssetTests.cpp](../../../Test/Hestia_Tests/Source/AssetTests.cpp)
- 2026-11-25に `Test|x64` で、相対パスによるAssetロードを使う描画統合テスト2件が成功。 [AssetGraphicsTests.cpp](../../../Test/Hestia_Tests/Source/AssetGraphicsTests.cpp)
- 2026-11-25にMaterial SubAsset追加後のEngine `Debug_Editor|x64` ビルドと、AssetDB・Prefabの既存テスト3件が成功した。一時OBJでは、2ノードのMaterial共有と、PrefabをYAMLに保存してAssetSystemを再初期化した後の参照復元を確認した。
- 同日の `Y-Bot.fbx` 検証では182ノード、Mesh 2件、Material 2件を展開した。隠しウィンドウでDX12に55,320三角形を提出し、ピクセルシェーダーの実行を確認した。Debug Layerのエラーは0件。見た目の確認は未実施。
- 2026-11-26に、単独 Material の差分保存・再読込・上書き時の GUID 維持、AssetSystem 再初期化後の組み込み Cube の Scene 復元を確認した。App の `Debug_Editor|x64` ビルドと組み込み Mesh 変更後の関連テスト9件が通過した。 [AssetTests.cpp](../../../Test/Hestia_Tests/Source/AssetTests.cpp)
