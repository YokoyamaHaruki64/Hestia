# モデルの分割インポート

外部モデルを Editor でインポートし、独立した Mesh・Material・Prefab を作る。各ファイルは自身の GUID を持つ正規の Asset となり、元モデルを取り除いた後も個別にロード・保存・移動できる。新しい開発ブランチでこの方式に切り替える。

## 全体の流れ

1. **フォルダを作る。** Editor が元モデルを選び、Importer を呼ぶ。Importer は元ファイルの隣に同名フォルダを作る。
2. **解析・変換する。** Asset とメタデータをメモリ上に作り、GUID を確定して参照を組み立てる。
3. **検証して書き出す。** 出力パスを検証し、Asset 本体と .meta を書く。
4. **AssetDB に登録する。** Importer が生成ファイルを登録し、成否を Editor に返す。
5. **参照する。** ランタイムは型別 Loader で各ファイルをロードする。Asset Browser は同じ AssetDB から一覧を得る。

## 1. インポートを開始する

Edit 中の File メニューの **Import Model** から、既存のファイル選択処理でゲームの `Assets/` 内の FBX、OBJ、glTF、GLB を選ぶ。Editor はパスと、Engine から借用する AssetDB を `ModelImporter::Import(sourcePath, assetDB)` に渡す。Importer はこの呼び出しの間だけ AssetDB を借用する。 [ファイル選択](../../../Engine/Source/Editor/Editor.cpp) ・ [AssetDB の取得](../../../Engine/Include/Asset/AssetSystem.h)

Importer は元ファイルの親に拡張子を除いた名前のフォルダを作る。同名のファイルやフォルダがあれば、衝突パスを報告して終了する。空フォルダと、元ファイルの拡張子だけが異なる場合にもこの規則を使う。元ファイルと既存の .meta はその場に保持し、ユーザーはインポート完了後に素材を保管するか選べる。

| 元ファイル | 出力先 | 出力例 |
| --- | --- | --- |
| `Assets/Models/Character.fbx` | `Assets/Models/Character/` | `Character.prefab`、`Body.mesh`、`Body.material` と各 .meta |

## 2. モデルを解析してメモリ上に展開する

現行の Assimp 前処理、座標・UV の変換、ノード階層と Local TRS を利用する。変換後は CPU データを保持し、Assimp のデータは解析工程で解放する。 [変換コード](../../../Engine/Source/Asset/ModelImporter.cpp) ・ [座標と頂点属性](MeshLoader.md#インポート時の座標と頂点属性)

| 生成する Asset | 分割・変換する内容 |
| --- | --- |
| Prefab | 元のノード階層と Local TRS を `SerializedEntity` に移す。MeshRenderer に Mesh と Slot 順の Material 参照を入れる。 |
| Mesh | 描画ノードにつき1ファイルを作る。ノードの複数の `aiMesh` を既存の SubMesh と MaterialSlot で表す。 |
| Material | 使用された `aiMaterial` ごとに1ファイルを作り、ノードをまたいで共有する。Base Color または Diffuse、Metallic、Roughness を引き継ぐ。組み込み DefaultPBR の GUID は AssetDB で解決する。 |

Prefab 名は元ファイル名の stem、Mesh 名は描画ノード名または `aiMesh` 名、Material 名は `aiMaterial` 名を使う。空名は `Mesh` などで補い、Windows の無効文字と予約名を補正する。同名の候補には変換順に `_2`、`_3` を付ける。

出力する Asset ごとに、予定パス・型・GUID を持つ `AssetInfo` を作る。全 GUID を確定してから Prefab の参照を組み立てる。出力名の変更はインポート後の通常の改名として扱う。 [AssetInfo](../../../Engine/Include/Asset/AssetMetadata.h)

## 3. 出力パスを検証して書き出す

Asset 本体と対応する .meta の予定パスが新規フォルダ以下にあり、予定パス同士で重複しないことを確認する。Windows 上の大文字小文字の違いは同じパスとして扱う。検証するパスは `AssetInfo` にあり、.meta には型と GUID など既存のメタデータを保存する。解析・検証・書き出しに失敗した場合は理由とパスを報告し、この操作で作ったフォルダを片付ける。 [メタデータの出力](../../../Engine/Source/Asset/AssetMetadata.cpp)

### 保存する参照とファイル形式

`AssetRef` を廃止し、永続参照、Storage の索引、DLL 境界のロード引数、`SerializedValue` に `AssetGuid` を直接使う。C++ の未設定値は空の `AssetGuid` とする。YAML の参照は `{guid: <GUID>}` として文字列の値と区別し、未設定は `null`、Scene の Script 項目は `{guid, fields?}` とする。Scene と Material のバージョンを更新し、Prefab は既存の文書構造で参照の形を切り替える。

| Asset | 形式と実装 |
| --- | --- |
| Mesh | バイナリ。既存の頂点 Stream、Index、SubMesh を保存する。 |
| Material | YAML。確定済み Shader の参照と保存値から、既存 Serializer の YAML 構築部分を使う。 |
| Prefab | YAML。既存 Serializer、ComponentRegistry と RapidYAML を使う。 |
| Skeleton・AnimationClip・AnimationController | 将来追加時に YAML とする。スキーマは各機能で定める。 |

Material の通常保存も、Handle から参照と値を取り出して同じ YAML 構築部分に渡す。各 Serializer は Assimp に依存しない。 [Material の保存](../../../Engine/Source/Asset/MaterialSerialization.cpp) ・ [Prefab と Scene の出力](../../../Engine/Source/Serialize/EntitySerializer.cpp)

### Mesh バイナリ v1

- ヘッダーは4バイトの識別子 `HMSH`、`uint32` のバージョン、以下の順で並ぶ各配列の要素数とする。数値はリトルエンディアンとし、浮動小数は IEEE 754 の32ビット float を使う。
- 本体は Position（3 float）、Normal/Tangent（7 float）、UV0（2 float）、Color0（4 float）、Index（1 uint32）、SubMesh（firstIndex、indexCount、materialSlot の3 uint32）の順とする。任意 Stream は件数0で表す。Mesh 名はロード元のファイル名から得る。
- 配列はメモリ上の要素の並びとサイズがファイル仕様と一致する範囲でまとめて読み書きする。ファイルに含める情報は頂点・Index・描画範囲の実データに絞る。
- `ReadBytes`／`WriteBytes` は固定幅の値、配列、成否を扱う内部部品とする。バージョンや Stream の順序は Mesh Serializer が扱う。 [Mesh のデータ構造](../../../Engine/Include/Asset/AssetData.h)

## 4. 生成した Asset を登録する

Importer は一式を書けた後、各 Asset 本体の `Assets/` 相対パスで既存の `AssetDB::RegisterFile` を呼ぶ。AssetDB がパスと GUID を照合して索引に加える。登録に失敗した場合は該当パスを報告し、生成済みファイルを保持する。 [AssetDB の登録](../../../Engine/Source/Asset/AssetDB.cpp)

複数端末で同じ GUID を使うため、.mesh、.material、.prefab は .meta と一組で管理する。走査時にこれらの .meta が足りなければエラーとする。インポートと新規保存で一組を確定する。Git 管理から外す単位は `Assets/Models/` などのフォルダとし、素材、OBJ の MTL や glTF の外部 Buffer、生成物と .meta を外部ストレージで同期する。移動先もこの同期範囲に含める。既に Git で追跡している素材の扱いは、外部同期を確認した後に決める。

## 5. ロード・一覧表示・ファイル移動

### ランタイムのロード

`Assets::Load<Mesh>("Models/Character/Body.mesh")` や `Assets::Load<Prefab>("Models/Character/Character.prefab")` は、既存の AssetDB でパスを `AssetGuid` に解決し、型別 Loader に渡す。`Assets::Load<T>(guid)` も同じ Storage を使い、同一 Asset に同じ型付き `AssetHandle<T>` を返す。組み込みプリミティブ Mesh は既存の固定 GUID と初回生成経路を使い、SDK の MaterialShader などの GUID も引き継ぐ。

Mesh Loader は識別子、バージョン、件数と残りバイト数をメモリ確保前に検証する。復元後は既存の `Mesh::IsValid()` で Stream 長、Index、SubMesh、GPU Buffer 上限を確認し、成功時は`AssetTraits<Mesh>::Load`がCPU Meshを返す。AssetSystemが登録した後、`AssetTraits<Mesh>::OnRegistered`がGPU Uploadを依頼する。Material と Prefab は自身の YAML を読み、依存先を GUID で解決する。Asset本体の欠落や読み込み失敗では無効なHandleを返す。Prefab・Sceneの展開中に依存先が欠落した場合は、下記の復元ルールを適用する。 [読み込みと登録](../AssetSystem.md#読み込みと登録) ・ [AssetSystem と GPU Upload](../../../Engine/Source/Asset/AssetSystem.cpp)

### Asset Browser と移動

Asset Browser は AssetDB のパス・型・GUID を読み取り専用で列挙し、そこからフォルダ表示・検索・型フィルターを作る。インポート直後の Asset も同じ索引に出る。列挙入口は Browser を実装する段階で追加する。 [Asset Browser の機能とレイアウト](../Editor/AssetBrowser.md) ・ [AssetDB の公開入口](../../../Engine/Include/Asset/AssetDB.h)

移動・改名は本体と .meta をセットで行い、次回の走査でパスを反映する。GUID を持つ参照は同じ Asset を解決し、`Assets::Load<T>(path)` のパス文字列は新しい位置へ更新する。Editor 内での移動や即時反映は Browser 側で設計する。

## 既定シェーダーと欠落参照の扱い

### モデルのインポート

モデルから生成する Material には、組み込みの `DefaultPBR` を標準で割り当てる。元の Material から Base Color または Diffuse、Metallic、Roughness など対応する値を引き継ぐ。独自の見た目は、インポート後に生成した .material のシェーダーを変更して設定する。組み込みの `DefaultPBR` が見つからない場合は、書き出し前にインポートエラーを返す。

### Prefab・Scene の復元

保存された GUID の Asset が見つからない場合は、参照元、Asset の型、GUID を記録して `Missing` エラーを出す。Mesh と Material の未解決参照は空にし、再保存では `null` を書く。

- 描画パスは Material が未設定の Slot を組み込みのマゼンタ `MissingMaterial` で描画する。Material や Shader の解決に失敗した Slot も同じ経路を使う。
- Mesh が未設定の Entity は描画を省き、Inspector の Mesh 参照欄は `None` と表示する。
- 読み込む Prefab・Scene 本体が欠けている場合は、その読み込みを失敗にする。

## 現行から削除する処理と既存データへの影響

現行の `AssetLoader<Prefab>::Load` は外部モデルを読み、Prefab・Mesh・Material をまとめて Storage に登録して元モデルの .meta を更新する。切り替え後は Model の拡張子を AssetDB・MetaTool の管理から外し、`SaveModelMeta`、`subAssets`、モデル用 `materials`、`nextLocalId` を削除する。元モデルの .meta も索引と孤立ファイル警告の対象から外す。 [現行の AssetDB 設計](AssetDB.md) ・ [MetaTool](MetaTool.md)

開発ブランチは新形式のみで動作させる。Engine と Game の共有型が変わるため、Game.dll は対応する SDK で再ビルドする。LEIR の調査時点の `Glassland.scene` では、27モデルに対する旧参照30種類を18,828箇所で使用していた。旧形式の Scene・Prefab・Material、起動 Scene、Script のモデルパス指定は、採用先が `dev` の新方式を使う前に影響を確認する。既存データ変換は別作業とする。

サムネイル、埋め込み・外部 Texture の取り込み、アニメーション、スキニング、HumanoidMapping、リターゲット、CLI、高度な再インポート、インポートキャッシュ、自動インポート、ホットリロードは後続で扱う。

## 実装順と検証

ModelImporter と Assimp はアプリの実行構成のうち Editor に含める。Development・Shipping は生成済みファイルを型別 Loader で読む構成とする。

最初に既存テストの結果を記録し、必要なテストの変更・追加を本番コードに先行して行う。各機能は対応するテストの合格を確認してから次へ進む。

| 順序 | 変更対象と完了条件 |
| --- | --- |
| 1. 新形式のロード | [AssetTypes.h](../../../Engine/Include/API/AssetTypes.h) から AssetRef を削除し、[AssetAPI.h](../../../Engine/Include/API/AssetAPI.h)、[GameAssets.h](../../../GameCore/Include/Facade/GameAssets.h)、[SerializedEntity.h](../../../Engine/Include/Serialize/SerializedEntity.h)、[AssetStorage.h](../../../Engine/Include/Asset/AssetStorage.h)、[AssetSystem.cpp](../../../Engine/Source/Asset/AssetSystem.cpp) を AssetGuid に揃える。[AssetMetadata.cpp](../../../Engine/Source/Asset/AssetMetadata.cpp) と [MetaTool.cpp](../../../Tools/MetaTool/MetaTool.cpp) の対応形式を変更し、Mesh Serializer と型別 Loader を追加する。[YamlFile.cpp](../../../Engine/Source/Serialize/YamlFile.cpp)、[EntitySerializer.cpp](../../../Engine/Source/Serialize/EntitySerializer.cpp)、[PrefabLoader.cpp](../../../Engine/Source/Serialize/PrefabLoader.cpp)、[MaterialSerialization.cpp](../../../Engine/Source/Asset/MaterialSerialization.cpp) と Script の保存形式を揃える。新形式の Asset 一式で起動・保存・ロードできることを確認する。 |
| 2. インポートを接続 | [MeshLoader.cpp](../../../Engine/Source/Asset/MeshLoader.cpp) の Assimp 処理を ModelImporter に移す。[Editor.cpp](../../../Engine/Source/Editor/Editor.cpp) のファイル選択から呼び、生成から既存の AssetDB 登録までをつなぐ。[AssetReferenceField.cpp](../../../Engine/Source/Editor/Panel/AssetReferenceField.cpp) の参照表示を GUID 単独化に合わせる。 |
| 3. 自動テスト | [AssetTests.cpp](../../../Test/Hestia_Tests/Source/AssetTests.cpp) を中心に、Mesh の往復、不正な件数・切り詰め、複数 MaterialSlot、名前の重複、衝突・出力失敗を確認する。登録直後にパスと GUID で同じ Handle を引き、元モデルを取り除いた検証環境でも再起動してロードできることを確認する。テストの変更範囲は着手時に合意する。 |
| 4. ビルドと Editor の確認 | [Engine.vcxproj](../../../Engine/Engine.vcxproj) と filters、[Hestia_SDK.targets](../../../Props/Hestia_SDK.targets)、[Hestia_Tests.vcxproj](../../../Test/Hestia_Tests/Hestia_Tests.vcxproj)、[RunGameDllSmoke.ps1](../../../Test/Smoke/RunGameDllSmoke.ps1) の依存を揃える。Editor・Development・Shipping の x64 ビルドを通し、Development・Shipping の DLL import と出力に Assimp がないことを確認する。Test は Importer の検証対象で Assimp を使う。Editor ではファイル選択、衝突時の動作、登録直後のロード、移動後の再走査を確認する。 |

採用時は AssetSystem、AssetDB、MetaTool、モデル変換、Component／Scene／Script／Material のシリアライズ、SDK の正規設計へ反映する。
