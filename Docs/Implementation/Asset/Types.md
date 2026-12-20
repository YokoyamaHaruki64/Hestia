# Assetの型

[処理・構造](README.md)

| 型 | データ・役割 | 定義 |
| --- | --- | --- |
| `AssetHandle<T>` | 型、index、generationによる非所有識別子。IsValidは無効indexとの比較で、Storage内の実在確認ではない | [AssetTypes.h](../../../Engine/Include/API/AssetTypes.h) |
| `AssetGuid` | ファイルまたは組み込みMeshの永続GUID | 同上 |
| `AssetType` | 元ファイルの拡張子から Texture・MaterialShader・Material・Model・Prefab・Scene・Script を選ぶ | [AssetMetadata.h](../../../Engine/Include/Asset/AssetMetadata.h) ・ [AssetMetadata.cpp](../../../Engine/Source/Asset/AssetMetadata.cpp) |
| `Prefab` | Handle、名前、子を値として持つルートの `SerializedEntity` | [AssetData.h](../../../Engine/Include/Asset/AssetData.h) |
| `PositionVertex` | float3の位置 | 同上 |
| `NormalTangentVertex` | float3法線とfloat4接線 | 同上 |
| `PrimaryTexCoordVertex` | float2の第一UV | 同上 |
| `ColorVertex` | float4頂点色 | 同上 |
| `VertexStream` | Position、NormalTangent、PrimaryTexCoord、ColorとCount。CPU/GPU双方のStream順 | 同上 |
| `Mesh` | 自身のHandle、各Stream、uint32のindex列、SubMeshを所有。IsValidで登録条件を確認 | 同上 |
| `SubMesh` | 共通index列内の開始位置・個数とMaterialSlot | 同上 |
| `TextureFormat` | RGBA8Unorm / RGBA8Srgb | 同上 |
| `TextureDesc` | width、height、mipLevels、format。既定寸法0のため既定値は無効 | 同上 |
| `Texture` | HandleとTextureDesc。デコードした画素は登録後のGPU転送の依頼まで`pendingPixels`に持ち、依頼で手放す。DX12 Resourceは保持しない | 同上 |
| `AssetInfo` | GUID・種別・相対パスと所属ルート。`isVirtual`は物理ファイルを持たない仮想項目（組み込みMesh。パスは名前） | [AssetMetadata.h](../../../Engine/Include/Asset/AssetMetadata.h) |
| `AssetDB` | 共通メタデータ処理で得た GUID と相対パスの索引を持ち、新規保存した Asset を登録する | [AssetDB.h](../../../Engine/Include/Asset/AssetDB.h) |
| `AssetStorage<T>` | `AssetGuid` の索引を持ち、CPU実体を所有する。GetでIndexとGenerationを照合。`AssetStorageSet<AssetTypeList>`が型ごとに1つ持つ | [AssetStorage.h](../../../Engine/Include/Asset/AssetStorage.h) |
| `AssetStorage<T>::Slot` | `unique_ptr`、Generation、保存用の `AssetGuid` を保持する内部要素 | 同上 |
| `AssetTraits<T>` / `AssetSource` | 型ごとの`Load`（CPU Assetを作って返す。登録はしない）と任意の`OnRegistered`。`AssetSource`はAssetDBの項目・物理パス・SDKルート | [AssetTraits.h](../../../Engine/Include/Asset/AssetTraits.h) ・ [MeshLoader.cpp](../../../Engine/Source/Asset/MeshLoader.cpp) ・ [TextureLoader.cpp](../../../Engine/Source/Asset/TextureLoader.cpp) ・ [MaterialShaderLoader.cpp](../../../Engine/Source/Asset/MaterialShaderLoader.cpp) ・ [MaterialSerialization.cpp](../../../Engine/Source/Asset/MaterialSerialization.cpp) ・ [PrefabLoader.cpp](../../../Engine/Source/Serialize/PrefabLoader.cpp) |
| `Serializer<T>` / `YamlWriter` | 型別の変換で所有付き YAML ツリーを作り、共通処理でファイルを反映する | [Serializer.h](../../../Engine/Include/Serialize/Serializer.h) ・ [YamlFile.h](../../../Engine/Include/Serialize/YamlFile.h) |
| `MaterialShader` / `Material` | Shaderが共通のProperty定義とPassを持ち、Materialが型付きの値を持つ | [MaterialShaderの実装仕様](../Graphics/MaterialShader.md) |
| `AssetSystem` | DBとStorageを所有する統括。型で分岐せず、`AssetTraits<T>`で読み込んで登録する。static入口を現在instanceへ接続する | [AssetSystem.h](../../../Engine/Include/Asset/AssetSystem.h) |
| `AssetAPI` | AssetSystem の操作を Asset 型ごとの関数ポインタとして公開する DLL API。型ごとの表（`AssetOperations<T>`）は`AssetTypeList`から作り、`GetOperations<T>()`で選ぶ | [AssetAPI.h](../../../Engine/Include/API/AssetAPI.h) |
| `HestiaGame::Assets` | `Detail::Engine()`の`AssetAPI`から型別のテーブルを選ぶ。解決できなければ空の Facade を返す。GameRuntime の生存中だけ使い、寿命の外からの呼び出しは契約違反（`assert`） | [GameAssets.h](../../../GameCore/Include/Facade/GameAssets.h) |
