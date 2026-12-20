# ECSの処理・構造

[全体索引](../README.md) / [型](Types.md) / [Process実行](Process.md) / [開発手引き](DevelopmentGuide.md)

根拠: [ECSSystem.cpp](../../../Engine/Source/ECS/ECSSystem.cpp)、[ECSWorld.cpp](../../../Engine/Source/ECS/ECSWorld.cpp)、[Archetype.cpp](../../../Engine/Source/ECS/Archetype.cpp)、[Chunk.cpp](../../../Engine/Source/ECS/Chunk.cpp)

## 所有と初期化

EngineがECSSystemを所有し、ECSSystemがComponentRegistryと単一ECSWorldを所有する。WorldはRegistryを借用し、ArchetypeとProcessを所有する。Archetypeは共通LayoutとChunk群を所有する。LayoutのComponentInfoはRegistryへの非所有参照なので、終了はWorld → Registryの順になる。

既定Chunkサイズは16KiB。ECSSystem.InitializeはprivateのRegisterECSを呼び、Name、Tag、Layer、Transform、TransformCache、TransformHierarchyなどを登録してからWorldを初期化する。保存名は名前空間なしの型名で、`REGISTER_COMPONENT(Type)`が`#Type`から作る（`Transform`・`Camera`など）。型IDはこの名前のハッシュのため、型を改名するとSceneとPrefabのファイルも書き換える。登録関数を外部から渡す仕組みと、System／Worldを返すpublic Getterはない。通常のEntity操作はECSSystemのstatic APIからWorldへ委譲する。

Engine 内の Component と Process の登録は `RegisterECS` へ追加する。6 Component は必須で、公開 Process の Transform と MeshRenderer はこの順で `PreRender` に登録する。登録入口は ECS 初期化時に使う。 [ECS の設計](../../Design/ECS.md) ・ [開発手引き](DevelopmentGuide.md)

## 記憶構造

ArchetypeSignatureはComponentTypeIdを昇順に揃えた集合。ArchetypeはEntity列を先頭に置き、その後に型別SoA列を配置する。各列のalignmentとpaddingを含めてChunkに収まる最大行数を二分探索する。登録されていない型、重複型、0容量、1Entityも収まらない配置は構築失敗となる。

Chunk内ではEntity列と各Component列の同じrowが同じEntityを表す。Worldのslot表はHandleをArchetype/Chunk/rowへ解決する。移行・行詰め時にslotも更新するため、EntityとComponentの生ポインタを構造変更越しに保持しない。

## Entityの生成と破棄

`CreateEntity()` は必須6 Component、Engine内部の `CreateEntity(componentTypes)` は必須型を含む指定構成で生成する。後者は未登録の型や必須型の不足をHandle予約前に拒否する。どちらも署名が一致するArchetypeのChunkに直接構築する。初期値はactiveがON、NameがEntity{index}、ほかのComponentは既定値とする。Process実行外では即時構築し、実行中は型ID列を生成要求に保持してPendingCreateのHandleを返す。反映前のGetComponentはnullptr。生成待ちへの追加・削除はCreateの後に要求順で適用する。 [Transformの初期値](../ECSProcess/Transform.md#transform)

生成待ちへのDestroyは生成取消となる。FlushChangesは取消要求を先に処理し、Componentを構築せずslotを解放してgenerationを進める。これにより同じHandleのCreateと後続要求を無効化する。

生存中EntityへのDestroyは対象とTransformの子孫に破棄予約bitを設定する。activeの設定値を保持したままIsActiveはfalseを返し、実体とComponentはEndFrameまで残る。予約後の追加・削除と保留済みの構成変更は適用しない。EndFrameで親の子一覧から参照を外し、実体を破棄する。同じChunkの末尾行で穴を埋め、移動したEntityのslotを更新する。解放したslotのgenerationは0を飛ばして進める。古いHandleは世代照合で拒否し、全世代周回後の再一致は許容する。 [Transformの破棄](../ECSProcess/Transform.md#transformhierarchy)

## 構造変更

AddProcessは不足する要求Componentを追加し、既存値を維持する。EntityにProcess所属一覧は持たせず、Component構成だけで実行対象を決めるため、別Processの条件も揃えばそのProcessも対象になる。Processが要求しないComponentも保存する。

RemoveProcessは対象Processの要求から、必須Componentと現在一致する他Processの要求を除いて削除する。保護対象は全登録Processではなく、変更前のArchetypeと一致するものだけ。固有Componentがなければ構成が変わらず、削除対象Processも一致したままになる。

移行は次の順序で行う。

1. 移行先ArchetypeとChunkの空き行を用意し、Entityの識別子と状態bitを複製する。
2. 不足Componentを先に既定構築する。失敗したら構築済みの不足分と移行先Entityだけを片付ける。移行元とslotは変更せず、逆Moveは行わない。
3. 構築成功後、共通Componentをnoexcept Moveし、削除対象を含む移行元のComponentを破棄する。
4. 移行先行を確定してslotを更新し、元行をSwap Removeする。行順は保証しない。

Process実行中は生成・追加・削除をChangeRequestに積み、現在のProcessが全Chunkを処理し終えた後に反映する。Entity破棄の確定時点はそれとは別のEndFrame。構造変更中の借用取得や再入処理には状態による制限がある。並列ジョブ実行の仕組みは実装されていない。

EngineはTime更新後に各phaseを呼ぶ。FixedUpdateでは同名phase、FrameExecuteではFrameBegin → Update → LateUpdate → PreRender、描画後にEndFrameを実行する。終了時はECSをAsset／Graphics／Timeより先に解放し、Logは最後まで利用できる。

## Prefabの保存と展開

保存と展開はECSではなくSerializeの`EntitySnapshot`が、ECSの公開操作とTransformの操作で組み立てる。 [EntitySnapshot.cpp](../../../Engine/Source/Serialize/EntitySnapshot.cpp)

1. `EntitySnapshot::Capture(root, scripts)` は `EntityHierarchy` で子をたどり、Componentの保存値と子孫を所有する `SerializedEntity` を返す。Scriptの保存データは呼び出し側が`QueryScriptAttachments`で取得して渡す。 `AssetSystem::Save` がそのスナップショットをPrefab用Serializerへ渡す。Serializerはファイル内の `id` と `parent` を振り、`YamlWriter` が出力する。 [EntitySerializer.cpp](../../../Engine/Source/Serialize/EntitySerializer.cpp)
2. `AssetSystem::Load<Prefab>` は `.prefab` のComponent名と保存フィールドをRegistryに照合し、YAMLの `id` と `parent` からツリーを組み直す。ファイルパスは `Prefabs/Character.prefab` のようにAssetルートから指定する。 [PrefabLoader.cpp](../../../Engine/Source/Serialize/PrefabLoader.cpp) ・ [Asset参照の解決](../Asset/README.md#所有とasset参照の解決)
3. Engine内部の `EntitySnapshot::Instantiate` は `const Prefab&` または `AssetHandle<Prefab>` を受け取り、保存されたComponent構成でEntityを親から順に生成する。子は `KeepLocal` で接続する。位置・回転・スケールを指定した場合はルートのLocal TRSに適用する。成功時はルートのHandleを返す。

Process実行中、構造変更の適用中、EndFrameの破棄処理中は即時展開できないため、無効Handleを返す。展開途中で失敗した場合は生成済みの階層を破棄予約する。

MeshRendererはMesh参照と、Slot順のMaterial参照を保存する。モデル由来の資源、組み込みMesh、単独Materialは `{guid}` で記録し、未設定の参照や名前だけで登録した資源は `null` になる。往復テストでは親子関係・名前・Local TRS・Mesh参照の復元と、2回展開した階層の独立性を確認済み。 [MeshRendererAPI.cpp](../../../Engine/Source/API/ECSProcess/MeshRendererAPI.cpp) ・ [AssetTests.cpp](../../../Test/Hestia_Tests/Source/AssetTests.cpp) ・ [Prefabの設計](../../Design/Serialize/ComponentSerialization.md)

Scene も同じ `SerializedEntity` を使い、複数ルート、Active と型 GUID を保存する。切り替えでは、旧Sceneを消す前に `EntitySnapshot::Validate` がComponent名とフィールドの値をRegistryと照合し、消した後に `EntitySnapshot::Instantiate` が新しい Entity と Script 型の対応を SceneSystem へ返す。 [Scene の保存と切り替え](../Engine/README.md#scene-の保存と切り替え)

## エラーと未実装範囲

通常の不正操作はLoggerと戻り値で通知する。Move構築と破棄はnoexceptを要求する。Componentの構築・Move・破棄からECS操作を呼ばないことを前提とする。生成失敗では予約slotを解放し、構造変更失敗では元Entityを維持する。要求ごとに失敗を処理し、後続要求は継続する。

ECSに例外境界はない。Componentの構築、Process実行、標準コンテナの確保から出た例外はEngineの不具合として`std::set_terminate`の報告（`Fatal`と同じ表示とログ）で終了し、途中までの変更を巻き戻さない。 [エラー処理](../../DesignPrinciples.md#エラー処理)

Game は `World` から Entity を操作し、Transform と MeshRenderer の Facade を取得できる。Script の `OnStart` と寿命管理は GameRuntime が担う。 [World の設計](../../Design/GameRuntime/World.md) ・ [GameRuntime の実装仕様](../GameRuntime/README.md)

## 検証記録（2026-11-05）

| 対象 | 結果 |
| --- | --- |
| VerifyProject -Project Engine | Debug_Editor・x64で成功 |
| RunTests -Filter 'ECSFixture.*:ECSSystem.*:ComponentRegistry.*' | Test・x64で19件成功 |
| RunTests全体 | 80件中75件成功。Engine生成を前提とする4件がnull、LogSystemの並列出力件数1件が512対256で失敗。原因は未確定 |

構築失敗テストは、移行元の値と構成を維持し、Move回数が増えないことを確認した。GPU描画・Window操作・四構成ビルドの成立はこの記録に含めない。


