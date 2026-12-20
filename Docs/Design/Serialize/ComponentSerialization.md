# Componentのシリアライズ

PrefabはEntityの親子関係、各EntityのComponent構成、復元するフィールドの値をYAMLに保存する。Prefabの初版はComponentを対象とする。SceneはこのComponent保存の仕組みを共有し、複数ルート、Active状態、Scriptの型参照を扱う。 [ECSの設計](../ECS.md) ・ [Sceneの保存・読み込み](SceneSerialization.md)

## Serializeの責務

ECSは保存形式（`SerializedEntity`・YAML）、Prefab、Scriptを知らない。Serializeが`SerializedEntity`を受け取り、ECSの公開操作（`CreateEntity(型ID列)`・`GetComponentTypes`・`GetComponent(型ID)`・`GetRegistry`など）とTransformの操作で生成・保存する。依存はSerialize→ECSの公開API（とTransform）の一方向とする。 [ECSの公開操作](../ECS.md#公開操作)

| Serializeが外へ出す操作 | 内容 |
| --- | --- |
| フィールドの入出力 | `SERIALIZE_FIELDS`、`ReadYamlValue`／`WriteYamlValue` |
| Entity階層のスナップショット | `EntitySnapshot`（`Serialize/EntitySnapshot.h`）の`Capture`・`Validate`・`Instantiate`。Scriptの照会はEngineが関数を接続し、付与は呼び出し側が行う |
| Prefab展開 | `EntitySnapshot::Instantiate`（DLL境界の`EntityAPI.Instantiate`の差し先） |
| ファイル形式 | `Serializer<T>`・`YamlReader` |

Sceneの切り替えと保存の手順は、SceneSystemがこれらの操作で組み立てる。 [SceneSystemの設計](../SceneSystem.md)

## 保存フィールドの宣言

保存するフィールドはComponentの宣言内で指定する。各項目の先頭はYAMLのキーで、C++のメンバ名を変更しても維持できる。

```cpp
// Name の宣言内
SERIALIZE_FIELDS(
    ("value", &Name::value)
)
```

| 宣言                     | 読み書き                                              |
| ---------------------- | ------------------------------------------------- |
| `(キー, メンバポインタ)`        | 対象Componentを解決し、指定のメンバを読み書きする                     |
| `(キー, Getter, Setter)` | Getterに対象の `EntityHandle`、SetterにHandleと変換済みの値を渡す |

マクロはフィールド一覧を返す`static SerializeFields()`に展開する。各項目は一覧を組み立てる連続した`operator()`呼び出しとし、`operator()`はフィールドの記述子（`SerializeFieldDescriptor`）を`std::vector`へ追加して自分を返すだけにする。コンパイル時に型を連結せず、実行時の記述子の配列を直接組み立てる。`SERIALIZE_FIELDS`の書き方は変わらない。Component登録時に`requires`で関数の有無を確認する。Registryはキー、型、読み書き操作をComponent型ごとに保持する。登録と呼び出しは2つの宣言形式で共通化する。

`SERIALIZE_FIELDS`の仕組み（`SerializeFields.h`）は`Engine/Include/API/`に置き、フィールドの値の型`SerializedValue`は`Engine/Include/API/SerializedValue.h`に分ける。EngineのComponentとGameCoreのScript（GameCodeGeneratorの生成コードを含む）が同じコードとして組み込む共有の仕組みで、`SerializedValue`はDLL境界（`GameRuntimeAPI::WriteScriptField`）を越えるため、`ScriptFieldValue.h`と同じ扱いにする。`Include/API/`のヘッダーがincludeしてよいのは、他の`Include/API/`とUtilityだけとする（数学型に依存するため）。

Scene／Prefab の保存と復元は、各宣言のメンバーまたは Getter と Setter を使う。保存対象と Inspector の表示対象は独立させる。表示名、編集可否、ウィジェット、Inspector 用の読み書きは Process の定義で指定する。Componentの保存名、YAMLのフィールドキー、値の形式を保存契約とする。 [Process 単位の Inspector](../Editor/Inspector.md#定義と登録)

`Transform` は Local TRS を保存する。復元時は Local TRS を更新し、自身の Local 行列と自身・子孫の World 行列を無効化する。Component の保存宣言は、こうした更新が必要な値に対して Component または共通のデータ更新処理の読み書きを指定する。`Transform`の`SERIALIZE_FIELDS`は、例外として`TransformProcess`の関数（`GetLocalPosition`／`SetLocalPosition`など）をアクセサーに指定する。 [Transform の更新契約](../Transform.md)

### Componentの保存名

Componentの保存名は名前空間なしの型名（`Transform`、`MeshRenderer`、`Camera`など）とする。登録のマクロ`REGISTER_COMPONENT(Transform)`が型名の文字列化（`#Type`）で名前を作り、手書きの名前は持たない。Componentを登録できるのはEngineだけで、型はすべて`Hestia`名前空間にあるため衝突しない。同じ名前の重複登録はRegistryが登録失敗にする。

- 保存名に型名が出るため、カメラのComponentは`Camera`とし、他のComponent（`MeshRenderer`・`DirectionalLight`など）と命名を揃える。
- Engine内でComponentの名前が必要な処理（`ModelImporter`が作るPrefabなど）は名前を直書きせず、Registryから型で引く（例：`GetRegistry().NameOf<Transform>()`）。
- `ComponentTypeId`は名前のハッシュから作るため、保存名を変えると値が変わる。IDをファイルなどに保存していないかは実装時に確認する。既存のSceneとPrefabのファイルは書き換え、読み込み側に互換処理は入れない。

将来の方針メモ（決定ではない）：Game側からComponentをECSへ登録する仕組みを入れる場合、Game側の保存名は「接頭辞＋名前空間付きの名前」にする。Engineと同名の型や、Game内のモジュール間の同名を区別するためである。接頭辞の区切りはC++の識別子に現れない文字にする（例：`Game:MyGame::Health`）。`Game::`は本物の`Game`名前空間と区別できないため使わない。

フィールド情報は型単位で保持する。Componentには関数と宣言を置けるため、各インスタンスのデータサイズとChunk内の配列配置を維持できる。通常のProcessはChunkのComponent列を走査し、Registry経由のフィールド操作は保存と復元で使う。

## メモリ上の保存データ

Serializeのスナップショット取得は、1 EntityごとにECSの公開操作（`GetComponentTypes`・`GetComponent(型ID)`）とRegistryの読み出し操作で取得時点の値を集め、`SerializedEntity`にする。ECSは`SerializedEntity`を返す操作を持たない。生成待ち、破棄予約済み、無効なHandle、構造変更の適用中のEntityは取得できない。非アクティブなEntityも取得できる。

- `SerializedEntity` は取得元のHandle、Componentの配列、子を値として所有する `children` を持つ。取得元のHandleはライブEntityから取得する場合に設定する。
- `SerializedComponent` はRegistryの登録名（Componentの保存名）と、フィールド名をキーとする `std::unordered_map<std::string, SerializedValue>` を持つ。Entityが持つ全Componentを記録し、保存対象がなければ空のMapにする。
- 表示やYAML出力ではRegistryのフィールド宣言順にキーを引く。スナップショットは名前と値を所有し、ChunkやRegistryへの参照を持たない。
- `Prefab` は `AssetHandle<Prefab>`、名前、ルートの `SerializedEntity` を持つ。YAMLから読み込んだPrefabと、モデルImporterが生成するPrefabは既存の `AssetStorage<Prefab>` に登録する。

`SerializedValue`（`Engine/Include/API/SerializedValue.h`）は真偽値、符号付き・符号なし64bit整数、`double`、文字列、値の配列、`AssetGuid` を保持する。フィールドの読み出し関数は、登録時に分かっているC++の型に応じて、メンバまたはGetterの値を直接変換する。

| C++の型                                    | 保存する値                          |
| ---------------------------------------- | ------------------------------ |
| `bool`、整数、`float`、`double`、`std::string` | 対応するスカラー                       |
| `Vector3`、`Quaternion`                   | `[x, y, z]`、`[x, y, z, w]` の配列 |
| `std::vector<T>`                         | 各要素を同じ規則で変換した配列。空なら `[]`       |
| `AssetGuid`                               | `{guid}`。未設定は `null`  |

未対応型の登録はコンパイル時にエラーにする。入れ子の構造体は、保存フィールドを宣言した型をキー付きのマップへ再帰変換する形で後から追加する。

World上の `TransformHierarchy` は実行中のEntityをHandleで結び付ける。Prefabの子は `children` に格納し、取得時点の階層を保持する。展開後にWorldのEntityや親子関係を変更しても、Prefabの内容には反映しない。RapidYAMLはYAML入出力の境界で使う。

## スナップショットの取得と保存

Serializeの`Capture`は、`EntityHierarchy`で親子をたどって、ルートと子孫を`std::optional<SerializedEntity>`で返す。1 Entityの取得処理を再利用して子孫を`children`に格納し、破棄予約済みの子とその配下は除く。取得やScript照会に失敗したら、ログを出して`std::nullopt`を返す。

ECSはScriptを知らないため、Script参照の取得は呼び出し側が関数で渡す。Scene保存ではSceneSystemがGameRuntimeへ一括照会した結果を全ルートで共有し、PrefabやEditorの階層取得では呼び出し側が照会する関数を渡す。照会関数を渡さない場合は、Script参照を空としてスナップショットを作る。ルートと子孫の各ノードで、保存元Handleに対応するScriptデータを`SerializedEntity`に格納する。Scene用に取得したデータにはフィールド差分が含まれる。

Scene保存は、Scriptの追加・削除を反映した後の状態を使う。 [Script参照の取得](../GameRuntime/Script.md#scene保存用の逆引き) ・ [Scene保存の手順](SceneSerialization.md#worldからの保存)

Prefabの `AssetSystem::Save` は取得済みのルート、Prefab名、任意の保存先を受け取る。Editorなどが元のPrefabへ上書きする場合は、保存先を指定する。保存先を省略した新規保存では共通の規則で `Assets/` 直下に自動命名し、ファイル名として使える場合はPrefab名を使う。Scene上のインスタンスと元Prefabの関係を持つ `PrefabInstance` は後続作業とする。 [YAML Asset の保存](../AssetSystem.md#yaml-asset-の保存)

Prefab用Serializerはルートから `children` の順に深さ優先でたどり、`id: 1` から採番する。子の `parent` には直近の親のIDを出力する。子がいなければルート1件を出力する。この階層変換はScene用Serializerとも共有する。

Componentはスナップショットの配列順に、フィールドはRegistryの宣言順に出力する。保存対象がないComponentは `{}`、空の配列値は `[]` とする。

RegistryにないComponentやフィールドはログに出し、ツリーの生成に失敗したことを返す。完成したツリーは共通の `YamlWriter` へ渡す。

## PrefabのYAML

最上層の `prefabName` は呼び出し側が指定するUTF-8の名前とする。出力先を変えても同じ名前を指定できる。空名は出力先を開く前にログを出して拒否する。Entityの一覧は `entities` に格納する。

`components` には必須Componentも含め、各Entityが持つ全Componentを記録する。キーはRegistryの登録名（名前空間なしの型名）とする。保存フィールドがないComponentは空のマップで表す。 [Componentの保存名](#componentの保存名)

```yaml
prefabName: "Character"
entities:
  - id: 1
    components:
      Name:
        value: Character
      Tag: {}
      Layer: {}
      Transform:
        position: [0, 0, 0]
      TransformCache: {}
      TransformHierarchy: {}
  - id: 2
    parent: 1
    components:
      Name:
        value: Head
      Tag: {}
      Layer: {}
      Transform:
        position: [0, 1.6, 0]
      TransformCache: {}
      TransformHierarchy: {}
```

Prefab内の `id` は配列の添字と独立した、一意な正の整数とする。子Entityの `parent` は同じPrefab内の `id` を参照し、唯一のルートは `parent` を省略する。保存する値はNameやLocal TRSなどの初期値で、行列キャッシュ、dirtyフラグ、実行時Handleやポインタは生成時に組み直す。

Asset参照は `{guid}` で保存し、復元時に型付きHandleへ解決する。[AssetDBの設計](../Asset/AssetDB.md#asset参照とクラスの責務)

## 読み込み

`.prefab` はAssetDBに `type: Prefab` として登録し、`Assets::Load<Prefab>(path)` または `AssetGuid` で取得する。LoaderはYAMLの `entities` の各行を `SerializedEntity` に変換し、一時的に `id → SerializedEntity` と `親ID → 子IDの一覧` を作る。

ルートから子IDをたどり、各 `SerializedEntity` を親の `children` に移して `Prefab` を構築する。ファイル内IDはこの組み立てに使い、完成したツリーの親子関係は `children` で表す。この処理はWorldのEntity生成から独立している。YAMLや親子関係が不正な場合、またはComponent名・フィールド名・値がRegistryの宣言と合わない場合は、ファイルパスと理由をログに出し、無効Handleを返す。

## 復元

Prefab展開はSerializeの`Instantiate`が担い、ECSは持たない。DLL境界の`EntityAPI.Instantiate`もこの操作へ対応付ける。次のオーバーロードを持ち、成功時は生成したルートの `EntityHandle`、失敗時は無効Handleを返す。

```cpp
static EntityHandle Instantiate(const Prefab& prefab);
static EntityHandle Instantiate(AssetHandle<Prefab> handle);
static EntityHandle Instantiate(const Prefab& prefab,
    const Vector3& position, const Quaternion& rotation, const Vector3& scale);
static EntityHandle Instantiate(AssetHandle<Prefab> handle,
    const Vector3& position, const Quaternion& rotation, const Vector3& scale);
```

Handle版は `AssetSystem::Get(handle)` でPrefabを取得して対応する参照版へ委譲する。位置・回転・スケールを指定した場合は、生成したルートのLocal TRSだけを上書きする。指定を省略した場合はルートも保存値を使う。子は保存済みのLocal TRSを使う。

Worldへの展開では、Prefabのルートから親を先に作る。各 `SerializedEntity` のComponent名をRegistryで型IDに変換し、必須型を含む一覧を作成する。この時出来る一覧は`ComponentID`の配列であり、`ArchetypeSignature` と等価になる。よって、`CreateEntity(componentTypes)` に渡すことで正常にEntityを作成できる。登録済みの書き込み操作で保存値を適用し、省略したフィールドにはComponentの既定値を使う。 [Entityの生成契約](../ECS.md)

子の展開には作成済みの親の `EntityHandle` を渡し、子のHandleが得られたら空間ごとのProcessで接続する（3Dは`TransformProcess::SetParent`の`KeepLocal`、UIは設定値を保つ`UITransformProcess::SetParent`）。親子関係のために実行時のID対応表を作る必要はない。保存された`StaticTag`は保存データが親子不変条件を満たすため、展開時に`AddComponent<StaticTag>`で直接付けてよい。 [TransformのStatic](../Transform.md#staticの親子不変条件)Setterや親子の設定が失敗した場合は対象のEntityと処理をログに出し、生成失敗として扱う。初期値と親子関係の設定を終えてから展開結果を返す。

親子付きEntityを保存し、`.prefab` を読み込んで名前・Local TRS・Mesh参照・親子関係を復元できることを完了条件とする。同じPrefabを2回展開し、それぞれが独立した階層になることも確認する。


