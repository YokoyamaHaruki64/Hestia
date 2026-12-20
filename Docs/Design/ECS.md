# ECS の設計

Engine は `ECSSystem` を所有し、`ECSSystem` は Component の登録情報と単一の `ECSWorld` を所有する。World は Entity、Archetype、Process を管理する。Game の Script は GameRuntime が所有し、同じ Entity を Handle で参照する。

ECSは保存形式（`SerializedEntity`・YAML）、Prefab、Scriptを知らない。Serializeが`SerializedEntity`を受け取り、ECSの公開操作で生成・保存する。Sceneの切り替えの手順はSceneSystemがSerializeの操作で組み立てる。依存はSerialize→ECSの公開API（とTransform）の一方向とする。 [Componentのシリアライズ](Serialize/ComponentSerialization.md) ・ [SceneSystem](SceneSystem.md)

UI 導入時の Entity の初期構成と座標系の扱いは [UI システム](UI/README.md#entity-の生成と-component) に定める。

## 公開操作

ECSの外（Transform、UI、Serialize、Scene、Editor、DLL境界のAPI）は次の操作だけを使う。`ECSWorld`に触れるのはECS自身だけとし、`TransformProcess`・`EntityHierarchy`・`UITransformProcess`などへの`friend`は持たない。親子をたどる処理の性能は公開操作への置き換えの前後で計測し、問題が出た場合だけECS側にまとめて読む口を足す。

| 分類 | 操作 |
| --- | --- |
| Entity | `CreateEntity(型ID列)`／`CreateEntity<Components...>()`、`DestroyEntity`、全Entityの破棄（Scene切り替え専用）、`IsLive`、`SetActive`／`IsActive` |
| Component | `AddComponent<T>`／`AddComponent(型ID)`、`RemoveComponent`、`HasComponent<T>`／`HasComponent(型ID)`、`GetComponent<T>`／`GetComponent(型ID)`、`GetComponentTypes` |
| Process | `AddProcess`／`RemoveProcess`、Process一覧（`GetProcesses`）、`ProcessHandle`を指定した追加（`AddProcess(entity, process)`）、削除可否（`GetProcessRemoval`） |
| 退避と復元 | Componentの退避・除去・復元（`CaptureComponents`／`RemoveComponents`／`RestoreComponents`） |
| 照会 | `GetRegistry`、`QueryArchetypes` |
| 通知 | Active変更の通知、Static（`StaticTag`の付け外し）変更の通知 |
| Engine専用 | `Initialize`／`Finalize`／`Run`／`EndFrame` |

- これらは全構成でコンパイルする汎用APIとし、`HESTIA_EDITOR`や`HESTIA_TEST`で囲まない。Editorの複製・Undoが使う退避と復元、Process一覧、`ComponentRegistry`が持つComponentの退避（`capture`）とコピー構築（`copyConstruct`）も同じ扱いとする。Editor構成だけに残すのは、Processの登録情報が持つInspector関数ポインタだけとする。 [Process 単位の Inspector](Editor/Inspector.md#定義と登録)
- 複数形（`AddComponents`・`HasComponents`）は公開しない。まとめて反映する用途は`CreateEntity(型ID列)`・`AddProcess`・復元で足りる。
- 生の`Entity*`を返す`GetEntity`は公開操作に含めない。Entityの生存と状態は`IsLive`・`IsActive`で確認し、既存の呼び出し元は実装時に1つずつ置き換えを確認する。
- 保存・Prefab展開・Scene展開の操作はECSに置かず、Serializeが上の操作で組み立てる。UIの生成入口はUIモジュール、Staticの波及と親子の変更はTransform・UIの各Processが持つ。 [Transform](Transform.md#transformhierarchy) ・ [UI システム](UI/README.md#entity-の生成と-component)

## Entity と配置

- `EntityHandle` は Index と Generation を持つ。World は Index から Slot を引き、Generation を照合して現在の Archetype、Chunk、行を解決する。行が移動したら Slot を更新し、Slot を再利用したときは世代照合で古い Handle を拒否する。
- Archetype は同じ Component 型の集合を持つ Entity をまとめる。Chunk 内で Entity と型ごとの Component をそれぞれ連続した列に置き、同じ行番号で対応させる。Component のアドレスを借用できるのは構造変更まで。長期保持には Handle を使う。
- `ECSSystem`は`Name`、`Tag`、`Layer`と[Transformを構成する四つのComponent](Transform.md)（3D Entityは`Transform`・`TransformCache`・`TransformHierarchy`・`TransformVersion`）の型IDを必須構成として`ECSWorld`の初期化時に渡す。`TransformHierarchy`と`TransformVersion`はUIを含む全Entityの必須型とする（`TransformVersion`を進めるのは3Dの`TransformProcess`だけで、UIでは使わない）。生成に成功するとEntityはActiveになり、移行時も必須Componentと既存値を保持する。
- `CreateEntity()` は必須 Component の構成を使う。`CreateEntity(componentTypes)` は必須型を含む全 Component の型 ID を受け取り、欠けている必須型または未登録の型があれば生成を拒否する。どちらも構成に対応する Archetype の Chunk に直接生成する。`CreateEntity<Components...>()`は必須型と指定した型をRegistryで型IDに解決し、型ID列を受け取る経路へ渡す。Prefab や Scene を復元するときは、Serializeが保存された型名を Registry で ID に解決してから渡す。初期値と親子関係は生成後に復元する。 [Componentのシリアライズ](Serialize/ComponentSerialization.md)
- **0バイトTag Component**：`std::is_empty_v<T>`を満たすComponentは0バイトTagとして扱い、`ArchetypeSignature`のみに保持してChunk領域は0バイト（列確保なし）とする。この最適化はECS内部に閉じ、Tag専用のAPIは持たない。付与・剥奪・有無確認は通常のComponentと同じ`AddComponent<T>`・`RemoveComponent`・`HasComponent<T>`で行う。Tagは列を持たないため、`GetComponent`では有無を判定できない。
- **`StaticTag`**：ECSは`StaticTag`の型と、付け外しの通知だけを持つ。`StaticTag`により静的EntityをArchetype単位で分離する（Scene / Prefabシリアライズ対応）。Staticかどうかは`HasComponent<StaticTag>`で確認する。「Staticな親の下にだけStaticな子を置ける」という親子不変条件と、それを守る波及を伴う付け外しはTransformが持つ（`TransformProcess::SetStatic`）。`AddComponent<StaticTag>`を直接使ってよいのは、不変条件を満たすと保証できる経路（保存データの展開とUndoの復元）だけとする。 [TransformのStatic](Transform.md#staticの親子不変条件)
- **所属を持たない内部Process**：`using Components = ComponentList<>;`で所属を空にしたProcessは、どのEntityにも属さない（`IsIncludedIn`が常に`false`）。Process削除時の共有判定に加わらず、Inspectorにも表示されない。`ECSSystem`は`Add Process`の一覧に出さないよう`ECSWorld`へ直接登録する。他のProcessに従うCacheの更新（`WorldBoundsProcess`）に使う。
- `TransformProcess`はEditor操作や親の移動に追従するため当面`Without<StaticTag>`を付けず`worldDirty`判定を維持し、`Without<StaticTag>`はまず`MeshRendererProcess`へ適用する。 [RenderWorldとカリングの設計](Graphics/RenderWorld.md)

### Archetypeクエリ

`ECSWorld::QueryArchetypes(std::span<const ComponentTypeId> required)` は、指定されたComponentをすべて含むArchetypeを `std::vector<const Archetype*>` として返す。`ECSSystem` はEngine内部からクエリを呼ぶ入口を提供する。照合はArchetypeの署名を対象とし、各Entityの状態による絞り込みは呼び出し側で行う。

ArchetypeとChunkはWorldが所有する。呼び出し側は構造変更のない区間で結果を使い切る。Scene 保存で使うルートの列挙は `EntityHierarchy` が担当する。 [Sceneの保存・読み込み](Serialize/SceneSerialization.md) ・ [親子関係の読み取り](Transform.md#transformhierarchy)

## Process と構造変更

Processは実行phaseと関数を初期化時に登録する。OOPの「機能の集合」としての所属Component構成を`using Components = ComponentList<...>;`で宣言し（`With`・`Without`を使わない単純なProcessやフリー関数では省略可とし、`Run`の`Read`・`Write`を既定の所属構成とする）、実行関数`Run`は`count`、`const Entity*`に加えて`Read<T>`・`Write<T>`（1ポインタを保持する軽量ラッパーで`operator[]`と`Data()`を持ち、最適化構成では生ポインタと同速）・`With<T>`・`Without<T>`（空の型タグ）を引数に取る（生ポインタ引数の互換は持たず、既存Processとテストも新仕様へ合わせる）。

`ECSProcess`のArchetype判定は`MatchesArchetype`を廃止して2軸に分離する。実行軸の`CanExecute(const Archetype&)`は`Run`の`Read`・`Write`・`With`をすべて含み`Without`を含まない場合に`true`を返し、`RegisterArchetype`（毎フレーム実行対象の登録）のみで使用する。構成包含軸の`IsIncludedIn(const Archetype&)`は所属定義（`Components`）をすべて含む場合に`true`を返し、`m_matchingProcesses`・`AddProcess`・`RemoveProcess`・共有Component判定・Process指定のEntity検索で使用する。同じphaseでは`CanExecute`で一致したArchetypeを登録順にChunk単位で呼び、ActiveなEntityだけを処理するProcessは各行の`IsActive()`を確認する。

`AddProcess`は所属定義（`Components`）のうち不足するComponentを補う。ECSはComponent構成から機能所属と実行対象を決めるため、構成が同じならどの入口で追加したかにかかわらず対象になる。Engine内部の`RemoveProcess`では必須Componentと、変更前の構成で`IsIncludedIn`に一致する他のProcessの所属定義に含まれるComponentを維持する。構成が変わらなければ削除対象のProcessにも一致し続ける。

Process 実行中は生成と Component 構成変更を予約し、その Process が全 Chunk の走査を終えてから反映する。Archetype を移すときは新規 Component を先に構築し、成功したら既存値を移して Slot を切り替える。失敗時は元の行と Slot を維持する。

### Inspector の Process 一覧

全構成で、`IsIncludedIn`で一致する`ProcessHandle`の一覧をArchetypeごとに持つため、`StaticTag`を付与してもInspector項目が消えない。Process登録時とArchetype作成時に一覧を更新し、構成が変わったEntityは移動先のArchetypeの一覧を使う。

Editorは`IsLive`で選択Entityの生存を確認し、現在のArchetypeの一覧を読み取り専用で借用する（非ActiveのEntityでも取得できる）。`Active`・`Static`（`TransformProcess::SetStatic`で親子不変条件に従い関連Entity群へ波及し、変更されたEntity一覧を専用コマンドが一括Undo / Redoに使う）・`Name`・`Tag`・`Layer`のEntity基本情報はProcessを介さずInspector先頭へ直接構築する。 [Process 単位の Inspector](Editor/Inspector.md#定義と登録)

## 破棄と Game との受け渡し

生成待ちの Entity に対する破棄は生成を取り消す。生成済みの Entity では `EntityHierarchy` が列挙した子孫を含めて、`ECSWorld` が渡された Handle をまとめて破棄予約する。`IsActive()` はすぐに `false` を返す。

描画後に GameRuntime が所属 Script を除去する。`ECSWorld` は構造変更を適用した後、行を解放する直前に予約済みの Handle を親子の共通処理（`EntityHierarchy`）に渡す。親子リンクを解除した後、`ECSWorld` が実体を破棄し、移動した行の Slot を更新する。

Game は `World` から Handle と値で操作する。公開する Process だけを型付きの API と Facade に結び付ける。 [World の設計](GameRuntime/World.md) ・ [公開 Process の設計](GameRuntime/APIArchitecture.md)

[ECS の実装仕様](../Implementation/ECS/README.md) ・ [ECS の開発手引き](../Implementation/ECS/DevelopmentGuide.md)
