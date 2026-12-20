# Sceneの保存・読み込み

Scene は単一の `ECSWorld` にある Entity の構成、親子関係、Active 状態、Script の型参照とフィールドの差分を `.scene` に保存する。保存と読み込みは値のスナップショットを扱い、Scene の切り替えは `SceneSystem` が行う。

[SceneSystemの設計](../SceneSystem.md) ・ [Componentのシリアライズ](ComponentSerialization.md) ・ [AssetDBの設計](../Asset/AssetDB.md)

Script のフィールド保存と Missing Script の扱いは [Script のシリアライズ](ScriptSerialization.md) に定める。

## 保存データ

Scene のスナップショットは、ルート Entity を保持する `std::vector<SerializedEntity>` を所有する。各ノードは Component 値、子ノード、保存元 Handle、Active 状態、Script の型参照とフィールド差分を持つ。保存元 Handle はライブ World から値を集める間に使う。

`.scene` は BOM なし UTF-8 の YAML とし、トップレベルに `version: 2` と `entities` を置く。Scene を選ぶキーは Asset ルートからの相対パスとする。ルートが 0 件の Scene は `entities: []` で表す。

SceneファイルはScene単位の設定の節（`settings`）を持たない。描画の背景はカメラの背景Materialとして、`Camera`のComponentのフィールドに保存する。既存の`.scene`は書き換え、読み込み側に互換処理は入れない。

| Entityの項目 | 契約 |
| --- | --- |
| `id` | Sceneファイル全体で一意の正の整数。保存時は全ルートを通して深さ優先に `1` から振る。 |
| `parent` | 同じファイル内の親Entityの `id`。親を持たないルートでは省略する。 |
| `active` | EntityのActive設定値。真偽値を保存する。 |
| `components` | 必須Componentを含む型と保存フィールド。型名（名前空間なしの保存名）、フィールド名、値の規則はPrefabと共有する。 [Componentの保存名](ComponentSerialization.md#componentの保存名) |
| `scripts` | Script のGUIDと任意のフィールド差分を持つ要素の配列。`fields` はフィールド名をキーに既定値との差分を保持し、差分が空なら省略する。 |

```yaml
version: 2
entities:
  - id: 1
    active: false
    components:
      Name: { value: Spinner }
      Tag: {}
      Layer: {}
      Transform: {}
      TransformCache: {}
      TransformHierarchy: {}
    scripts:
      - guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572
        fields:
          m_speed: 135.0
```

ファイル内の `id` は親子関係を再構築するために使う。展開時に新しい `EntityHandle` を発行する。MeshやMaterialなどのAsset参照は、対象Assetの `{guid}` で記録する。

## Worldからの保存

1. GameRuntimeとECSのフレーム末尾処理が終わったWorldを対象にする。
2. `EntityHierarchy::CollectRoots`で、生存中のルートの一覧と全EntityのHandleを集める（内部では[Archetypeクエリ](../ECS.md#archetypeクエリ)で`TransformHierarchy`を持つArchetypeを走査する）。非ActiveのEntityも含める。 [親子関係の入口](../Transform.md#transformhierarchy)
3. Handle 一覧を `QueryAttachedScripts` の `Overrides` に一度渡し、Entity ごとに Script の型参照とフィールド差分を集める。復元時に適用できず保持した Script やフィールド値も保存対象に含める。 [Script の照会](ScriptSerialization.md#読み出しと書き戻し)
4. ルートごとにSerializeの`Capture`でComponent値とActive設定を取り込み、手順3で集めたScriptデータを各ノードのHandleに対応させて`SerializedEntity`に格納する。 [スナップショットの取得と保存](ComponentSerialization.md#スナップショットの取得と保存)
5. 全ルート分を取得できたら、`SceneSystem`がスナップショットと保存先を`AssetSystem::Save`に渡す。Scene 用 Serializer がツリーを組み立て、共通の `YamlWriter` で出力する。既存のSceneを上書きするときはGUIDを引き継ぐ。新規保存では `.meta` を作成してAssetDBの索引に登録し、確定した相対パスを返す。 [YAML Asset の保存](../AssetSystem.md#yaml-asset-の保存)

ルート収集とScript照会は、反映と破棄が済んだ状態を読む。スナップショットの取得、書き込み、メタデータの登録のいずれかが失敗した場合は、保存先と理由を報告する。

## ファイルからの読み戻し

`.scene` の `.meta` は `type: Scene` とする。AssetDBが相対パスから `.scene` の情報を解決し、読み込み処理がそのたびにファイルを開く。AssetDBへの登録は型、パス、GUIDの索引に限り、スナップショットの寿命は読み込みから展開完了までとする。新規保存したSceneも、索引への登録後は同じ起動中にロードできる。

読み込みは、ECSに触れない**準備**と、検証済みのデータからEntityを作る**適用**に分ける。

準備では`id`と`parent`からツリーを組み、Componentの型名、保存フィールドと値をRegistryに照合する（値は`SerializeFieldDescriptor::accepts`で、書き込まずに型へ変換できるかだけを判定する）。YAMLの解析エラー、IDの重複、存在しない親、循環、対応外のバージョン、形式の不一致、Registryと合わない名前や値は読み込み失敗とし、Sceneのパスと理由を`Error`で記録する。ファイル内容の検証の失敗は回復する失敗で、`SceneSystem`は今のWorldを消さずに切り替えを取りやめる。成功したら全ルートを一時データとして返す。

適用ではSerializeが親から順に全Entityを生成し、Component値、空間ごとのProcessでの親子関係（3Dは`KeepLocal`）、Active設定を反映する。準備で検証を済ませているため、適用は失敗しない前提とし、残る失敗（メモリー不足やEngineの不具合）は`Fatal`とする。その後、GameRuntimeがGUIDからScriptを既定構築し、保存値を名前で適用してから追加を確定する。未登録のScript、付与に失敗したScript、適用できなかったフィールド値は対象Entityにひも付けて保持し、残りの復元を続けて次の保存に引き継ぐ。 [切り替えの手順](../SceneSystem.md#切り替え) ・ [Script の復元](ScriptSerialization.md#scene-の保存と復元)
