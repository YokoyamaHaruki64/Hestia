# Asset System

AssetSystemはAssetDBと型別Storageを所有し、ファイル由来のAssetと組み込みMeshを型付きHandleで扱う。型ごとの読み込みと登録後の処理は`AssetTraits<T>`に閉じ込め、AssetSystem本体は型によらない共通のコードにする。

[AssetDBの設計](Asset/AssetDB.md) ・ [MeshLoaderの設計](Asset/MeshLoader.md) ・ [Game 向け Asset Facade](Asset/AssetFacade.md) ・ [現行のAsset実装仕様](../Implementation/Asset/README.md)

## 責務と所有

| 要素 | 責務 |
| --- | --- |
| `AssetDB` | 元ファイルと組み込みMeshの仮想項目を、GUIDやAssetルートからの相対パス（組み込みMeshは名前）で検索する |
| `AssetSystem` | 参照をAssetDBで解決し、`AssetTraits<T>`が作ったCPU AssetをStorageへ登録する。Assetの取得・保存を受け付ける |
| `AssetTraits<T>` | 型ごとの違いを持つ。読み込み元からCPU Assetを作る`Load`と、任意の登録後処理`OnRegistered`を定義する |
| `AssetStorage<T>` | CPU Assetを所有し、GUIDの索引と、IndexとGenerationによる実体の解決を持つ |
| `GraphicsSystem` | Graphics側のGPU資源を管理し、CPU Assetと同じ型付きHandleで対応させる |

AssetSystemは初期化時にAssetルートをAssetDBへ渡す。Assetは `Load<T>(path)` または `Load<T>(AssetGuid)` で取得する。どちらも同じ `AssetGuid` に解決し、キャッシュにあれば同じHandleを返す。キャッシュになければ次の手順で読み込む。個別のアンロードは今は持たない。導入する時期と中身は[アンロードの段階導入](#アンロードの段階導入)に定める。

## 読み込みと登録

1. `Load<T>`がパスまたはGUIDをAssetDBで読み込み元（`AssetSource`。GUID、型、物理パス、または組み込みMeshの仮想項目）に解決し、要求された型と照合する。Storageにあれば同じHandleを返す。
2. `AssetTraits<T>::Load(const AssetSource&)`がCPU Assetを作り、`std::unique_ptr<T>`で返す。`Load`は登録をしない。型ごとの検証（Meshの`IsValid`など）もここで済ませ、失敗した場合は理由をログに出して`nullptr`を返す。依存するAsset（MaterialのShaderやTexture）は`AssetSystem::Load`で解決する。
3. AssetSystemが返されたCPU AssetをGUIDとともにStorageへ登録し、Handleを返す。`nullptr`の場合は何も登録せず、無効なHandleを返す。
4. `AssetTraits<T>`が`OnRegistered`を持つ場合（`requires`で有無を判定する）、AssetSystemが登録の直後に呼ぶ。GPU転送の依頼とMaterialのdirty登録はここで行う。

AssetSystemは型による分岐を持たない。型ごとの検証・依存の解決・後処理はすべて`AssetTraits<T>`に置く。

ファイル内容の検証の失敗（YAMLの解析エラー、参照先の欠落、形式や型の不一致など）は回復する扱いとし、Engineは続行する。呼び出し側は無効なHandleを受け取り、Scene・Prefabの復元では該当する参照を未設定や既定値にして続ける。

### GraphicsへのGPU転送

AssetSystemは`GraphicsSystem`への参照を保持しない。MeshとTextureのGPU転送は、`OnRegistered`がGraphicsSystemのstatic窓口（`GraphicsSystem::UploadMesh`など）を呼んで依頼する。窓口はGraphicsの初期化から終了までの間に使う契約で、Engineの起動順がこれを保証する。

転送を依頼した後も、GPU転送だけが失敗した場合はログを出してCPU AssetとHandleを保持する。GPU資源を解決できない描画要求はGraphics側で処理する。

Materialのdirty一覧は`Material`のstaticな一覧のままとする。`AssetTraits<Material>::OnRegistered`が登録したMaterialをdirtyにし、レンダー側へは既存のdirty同期で反映する。

## 型の一覧と破棄順

Assetの型は`AssetTypeList`の1か所に並べ、Storageの集合とAssetAPIの型ごとのテーブル（`AssetAPI::GetOperations<T>()`が選ぶ`Operations<T>`）をそこから作る。

終了時のStorageの破棄は一覧の逆順とする。一覧には**参照される側を先に並べる**。たとえば`MaterialShader`を`Material`より前に置き、MaterialがShaderより先に破棄されるようにする。この規則は`AssetTypeList`の定義にコメントで書く。型ごとのテンプレートの明示的インスタンス化は、型ごとにマクロ1行で書く。

新しいAssetの型を足すときの作業は次のとおり。AssetSystem本体とAssetAPIは変更しない。

1. `AssetTypes.h`に型の前方宣言と`AssetType`の値を足す。
2. 型本体を作る。
3. `AssetTraits<T>`を特殊化し、`Load`と、必要なら`OnRegistered`を書く。
4. `AssetTypeList`に型名を1語足す。
5. 明示的インスタンス化のマクロを1行足す。

ファイルから読む型は、加えて拡張子と型の対応表に拡張子を登録する。 [AssetメタデータとMetaTool](Asset/MetaTool.md#ファイル形式)

## YAML Asset の保存

Material、Scene、Prefab の保存は `AssetSystem::Save` に揃える。保存対象の型に応じたオーバーロードで受け、Scene や Prefab では呼び出し側が取得したスナップショットを渡す。以後追加する YAML Asset も `Save` のオーバーロードと `Serializer<T>` の特殊化を用意し、書き出しと登録を共用する。

| 対象 | `Save` に渡すデータ | 元ファイルのパス |
| --- | --- | --- |
| [Material](Asset/MaterialSerialization.md#書き出し) | `AssetHandle<Material>` と任意の保存先 | Handle の `AssetGuid` が単独の `.material` を指す場合に AssetDB で解決する |
| [Scene](Serialize/SceneSerialization.md#worldからの保存) | 複数ルートの `SerializedEntity` と任意の保存先 | 現在の Scene に上書きする場合は `SceneSystem` が解決して渡す |
| [Prefab](Serialize/ComponentSerialization.md#スナップショットの取得と保存) | ルートの `SerializedEntity`、Prefab 名、任意の保存先 | 元の Prefab を編集する呼び出し側が解決して渡す |

1. `AssetSystem::Save` がデータと保存先を確定する。Asset ルートからの相対パスを使い、対象型の拡張子と照合する。
2. `Save` のオーバーロードが対応する `Serializer<T>` の特殊化を呼ぶ。Serializer は型付きの入力を検証し、ファイル形式に沿った `std::optional<ryml::Tree>` を返す。Scene と Prefab は Entity 階層をツリーに変換する処理も共有する。
3. `YamlWriter` が完成したツリーを BOM なし UTF-8 で一時ファイルに書き、書き込み完了後に保存先へ反映する。
4. `AssetSystem` が `AssetDB::RegisterFile()` を呼び、既存の `.meta` を引き継ぐか、新規に用意する。新規保存は索引への登録後に同じ起動中から参照できる。戻り値は `std::optional<std::string>` とし、成功時は確定した相対パス、失敗時はログに理由を出して `std::nullopt` を返す。ファイル反映後の登録失敗では、ファイルが書き出されたことも報告する。

保存の失敗は回復する扱いとし、Engineは続行する。呼び出し側は`std::nullopt`を受けて、保存しなかったことを利用者へ伝える。

保存先は次の順で選ぶ。

| 条件 | 保存先 |
| --- | --- |
| パスが指定された | 指定先に保存する。対象型の上書き条件を満たす既存ファイルでは、保存先の GUID を維持する |
| パスは空で、元ファイルを解決できる | 元ファイルへ上書きし、GUID を維持する |
| パスは空で、元ファイルを持たない | `Assets/` 直下に新規作成し、新しい GUID を発行する |

自動命名では、ファイル名に使える名前があればそれを使う。使える名前がなければ `NewMaterial.material`、`NewScene.scene`、`NewPrefab.prefab` のような型別の名前を使う。既存のファイルや隣接する `.meta` と重なる候補には連番を付ける。呼び出し側は返された相対パスを保持し、以降の保存先に使える。

### GUID で編集中の Asset を保存

`AssetSystem::Save(const AssetGuid& guid)` は、ロード済みの既存 Asset を GUID で指定して上書きする。AssetDB で現在の登録情報と型を確認し、対応する AssetStorage からロード済みの Handle を取得して既存の型別 `Save` に渡す。初版では Material を扱い、`Save(AssetHandle<Material>)` で AssetDB が示す現在のパスに書き出す。

戻り値は既存の保存と同じ `std::optional<std::string>` とする。GUID が未登録、Builtin（SDK Assetと組み込みMesh）、保存未対応の型、またはロード済み Handle が見つからない場合は、理由をログに出して `std::nullopt` を返す。保存するのはストレージにある編集済みの実体とする。Scene と Prefab の保存は、呼び出し側が取得したスナップショットを渡す既存の入口を使う。 [Editor の保存](Editor.md#未保存の変更と保存)

## 実行時に生成したAsset

名前を付けて実行時にAssetを登録する口は持たない。Storageの索引はGUIDだけとし、名前の索引も持たない。Storageに入るAssetは、AssetDBの項目（ファイルか組み込みMeshの仮想項目）から読み込んだものだけである。

実行時に生成したAssetが必要になった時点で、次の形で追加する。今は作らない。

- `Add(std::unique_ptr<T>)`：名前を持たずにStorageへ追加し、Handleを返す。永続参照（GUID）はまだ持たない。
- `Save(handle, path)`：保存した時点でGUIDを発行してAssetDBへ登録する。以後はファイル由来のAssetと同じに扱う。

## 組み込みMesh

組み込みMeshは、それぞれに一度発行してコードに固定したGUIDと名前を持つ、AssetDBの仮想的な項目とする。仮想項目は物理ファイルを持たないが、索引ではファイルと同じに扱う。`Load<Mesh>("Cube")`も`Load<Mesh>(guid)`も、通常のファイルと同じ経路（AssetDBでの解決、`AssetTraits<Mesh>::Load`、Storageへの登録）を通り、以後はどちらの指定でも同じHandleを返す。形状の生成は`AssetTraits<Mesh>::Load`の中だけで行い、AssetSystemは組み込みMeshを特別扱いしない。次の名前は組み込みMesh用に予約し、AssetDBのパスの重複検査の対象にする。

| 名前 | 形状 |
| --- | --- |
| `Cube` | 各辺1 mの立方体 |
| `Plane` | 10 m四方、1 m間隔の11×11頂点 |
| `Quad` | 1 m四方、4頂点・2三角形 |
| `Sphere` | 半径1 mのUV Sphere、経度16・緯度8分割 |

生成関数は形状ごとに分け、位置・Indexと任意Streamを通常のMeshと同じ検証へ通す。登録後のGPU転送も通常のMeshと同じ`AssetTraits<Mesh>::OnRegistered`で行う。

Scene・Prefabの `MeshRenderer` はGUIDで組み込みMeshを保存する。GUIDは形状の修正後も維持する。名前とGUIDの対応表は1か所に置き、AssetDBの仮想項目と`AssetTraits<Mesh>::Load`の形状の選択が同じ表を参照する。 [現行の組み込みMeshの定義](../../Engine/Source/Asset/AssetSystem.cpp)

## アンロードの段階導入

CPU Assetのアドレスは`Finalize()`まで変わらず、`AssetStorage`のGenerationは更新されない。Graphics側もこの前提で、`const Material*`や`MaterialShaderPass`のアドレスをキーにGPU資源を引いている。Game.dllの差し替えやSceneの読み直しでもAssetの再登録は起きないため、今の段階では問題にならない。 [設計方針](../DesignPrinciples.md#asset)

**Assetのアンロードを導入する時点で、次をまとめて入れる。**

- `AssetStorage`のスロットを解放するときにGenerationを更新し、古いHandleを無効にする。
- GraphicsのGPU Material（`m_gpuMaterials`）を、`const Material*`のキーではなくHandleの`index`で引くvectorにする。
- PSOキャッシュのキーを、`MaterialShaderPass`のアドレスから「Shader Handle＋Pass番号」にする。
- GPU資源はFenceの完了を待つ遅延解放で破棄する。ポインタをキーにしている`ViewStatsOverlay`のキーも合わせて直す。

削除経路のない段階でこれらを作っても試験できないため、アンロードの機能と同時に入れる。
