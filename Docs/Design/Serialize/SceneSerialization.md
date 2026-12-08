# Sceneの保存・読み込み

Scene は単一の `ECSWorld` にある Entity の構成、親子関係、Active 状態、Script の型参照とフィールドの差分を `.scene` に保存する。保存と読み込みは値のスナップショットを扱い、Scene の切り替えは `SceneSystem` が行う。

[SceneSystemの設計](../SceneSystem.md) ・ [Componentのシリアライズ](ComponentSerialization.md) ・ [AssetDBの設計](../Asset/AssetDB.md)

Script のフィールド保存と Missing Script の扱いは [Script のシリアライズ](ScriptSerialization.md) に定める。

## 保存データ

Scene のスナップショットは `SceneSettings` と、ルート Entity を保持する `std::vector<SerializedEntity>` をまとめて所有する。各ノードは Component 値、子ノード、保存元 Handle、Active 状態、Script の型参照とフィールド差分を持つ。保存元 Handle はライブ World から値を集める間に使う。

`.scene` は BOM なし UTF-8 の YAML とし、トップレベルに `version: 2`、任意の `settings`、`entities` を置く。Scene を選ぶキーは Asset ルートからの相対パスとする。ルートが 0 件の Scene は `entities: []` で表す。

| Entityの項目 | 契約 |
| --- | --- |
| `id` | Sceneファイル全体で一意の正の整数。保存時は全ルートを通して深さ優先に `1` から振る。 |
| `parent` | 同じファイル内の親Entityの `id`。親を持たないルートでは省略する。 |
| `active` | EntityのActive設定値。真偽値を保存する。 |
| `components` | 必須Componentを含む型と保存フィールド。型名、フィールド名、値の規則はPrefabと共有する。 |
| `scripts` | Script のGUIDと任意のフィールド差分を持つ要素の配列。`fields` はフィールド名をキーに既定値との差分を保持し、差分が空なら省略する。 |

```yaml
version: 2
settings:
  skyMaterial: { guid: "a94f579c-1da4-44b4-bab0-37714fd743e3" }
  skyTexture: { guid: "ce92199a-4ddf-4cc0-9f8d-21002a515035" }
entities:
  - id: 1
    active: false
    components:
      "Hestia::Name": { value: Spinner }
      "Hestia::Tag": {}
      "Hestia::Layer": {}
      "Hestia::Transform": {}
      "Hestia::TransformCache": {}
      "Hestia::TransformHierarchy": {}
    scripts:
      - guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572
        fields:
          m_speed: 135.0
```

ファイル内の `id` は親子関係を再構築するために使う。展開時に新しい `EntityHandle` を発行する。MeshやMaterialなどのAsset参照は、対象Assetの `{guid}` で記録する。

### Scene Settings

`SceneSettings` は Entity 階層と一緒に保存する Scene 単位の構造体で、Sky Material と Sky Texture の Asset GUID を保持する。YAML の保存キーは `settings.skyMaterial` と `settings.skyTexture` で、どちらも既存の Asset 参照と同じ `{ guid }` 形式とする。Material のキーを省略すると Scene 復元時に組み込みの既定 Material が設定され、Texture のキーを省略すると未設定になる。`settings` 自体も省略できる。 [SkyDome](../SkyDome.md)

Scene 用 Reader／Serializer が ryml で `settings` 直下の Asset 参照を読み書きする。既存の GUID 変換を使う。形式が不正なら Scene 読み込みエラーとし、形式が正しい GUID は対応する Asset が見つからない場合も保存値として保持する。

## Worldからの保存

1. GameRuntimeとECSのフレーム末尾処理が終わったWorldを対象にする。[Archetypeクエリ](../ECS.md#archetypeクエリ)に `TransformHierarchy` を渡す。
2. 一致したArchetypeごとに `TransformHierarchy` の列を引き、各Chunkの `Entity` 列と対応する行を順に読む。全EntityのHandleを照会用に集め、親Handleが空のEntityをルート一覧にも入れる。非ActiveのEntityも含める。
3. Handle 一覧を `QueryAttachedScripts` の `Overrides` に一度渡し、Entity ごとに Script の型参照とフィールド差分を集める。復元時に適用できず保持した Script やフィールド値も保存対象に含める。 [Script の照会](ScriptSerialization.md#読み出しと書き戻し)
4. ルートごとに `SaveEntity()` で Component 値と Active 設定を取り込み、各ノードの Handle に対応する Script データを `SerializedEntity` に格納する。 [スナップショットの取得と保存](ComponentSerialization.md#スナップショットの取得と保存)
5. 全ルート分を取得できたら、`SceneSystem` が現在の設定を含むスナップショットと保存先を `AssetSystem::Save` に渡す。Scene 用 Serializer がツリーを組み立て、共通の `YamlWriter` で出力する。既存のSceneを上書きするときはGUIDを引き継ぐ。新規保存では `.meta` を作成してAssetDBの索引に登録し、確定した相対パスを返す。 [YAML Asset の保存](../AssetSystem.md#yaml-asset-の保存)

ルート収集とScript照会は、反映と破棄が済んだ状態を読む。スナップショットの取得、書き込み、メタデータの登録のいずれかが失敗した場合は、保存先と理由を報告する。

## ファイルからの読み戻し

`.scene` の `.meta` は `type: Scene` とする。AssetDBが相対パスから `.scene` の情報を解決し、読み込み処理がそのたびにファイルを開く。AssetDBへの登録は型、パス、GUIDの索引に限り、スナップショットの寿命は読み込みから展開完了までとする。新規保存したSceneも、索引への登録後は同じ起動中にロードできる。

読み込み時はComponentの型名、保存フィールドと値をRegistryに照合する。IDの重複、存在しない親、循環、対応外のバージョン、形式の不一致は読み込み失敗とする。`id` と `parent` からツリーを組み、`SceneSettings` と全ルートを一時データとして返す。

`SceneSystem` は親から順に全 Entity を生成し、Component 値、`KeepLocal` での親子関係、Active 設定を反映する。その後、GameRuntime が GUID から Script を既定構築し、保存値を名前で適用してから追加を確定する。未登録の Script と適用できなかったフィールド値は対象 Entity にひも付けて保持し、次の保存に引き継ぐ。 [切り替えの手順](../SceneSystem.md#切り替え) ・ [Script の復元](ScriptSerialization.md#scene-の保存と復元)
