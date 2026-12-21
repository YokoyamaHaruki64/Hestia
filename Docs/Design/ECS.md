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
- `MeshRendererProcess`と`TransformProcess`は`Without<StaticTag>`でDynamicの行だけを実行する。`TransformProcess`はStaticの行を走査せず、Editor操作や親の移動によるStaticの変更は、変更したその場で確定する。所属（`Components`）にはStaticも含め、StaticでもInspectorに出す。 [RenderWorldとカリングの設計](Graphics/RenderWorld.md) ・ [Transformの並列更新](Transform.md#並列更新)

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

## Processの並列実行

> 状態：草案（未実装）

Processを[JobSystem](JobSystem.md)でChunk単位に並列実行する。既定は今までどおり直列で、並列にしてよいProcessだけを登録時に明示する。Processの順番と、Processごとに構造変更を反映するという意味は変えない。

### 登録

並列は登録時に明示する。`REGISTER_PARALLEL_PROCESS`に渡したGrain（1ジョブあたりのChunk数、1以上）だけで決まり、クラスの構成からは判断しない。Processクラスの定数に置くのは可読性のためで、マクロに値を直接書いてもよい。

```cpp
struct WorldBoundsProcess
{
    static constexpr std::uint32_t PARALLEL_GRAIN = 32; // 1ジョブあたりのChunk数（仮）
    static void Run(...);
};

REGISTER_PARALLEL_PROCESS(WorldBoundsProcess, PreRender, "World Bounds", WorldBoundsProcess::PARALLEL_GRAIN);
```

マクロは`ECSWorld::RegisterProcess`へ`ECSProcessParallel`（Grainと、`BeginJobs`・`EndJobs`の関数ポインタ）を渡す。`BeginJobs`・`EndJobs`は、並列で登録したProcessが持つときだけ使う。直列の`REGISTER_PROCESS`は今のままとする。

所属が空の内部Process（World Boundsなど）は、Entityへ追加しても意味がないため、Add Processの一覧（`ECSSystem::GetProcesses`）に載せない。

### 呼び出しの形

全Processを同じ引数の型消去の入口で呼ぶ。型消去（`Run`の引数の並びがProcessごとに違っても同じ配列に入れる）と、Archetypeごとの列の位置のキャッシュ（`RegisterArchetype`で解決した`columnIndices`）は今の仕組みのまま使う。

```cpp
struct ECSJobContext
{
    std::uint32_t index = 0;    // ジョブの番号
    std::uint32_t count = 1;    // ジョブ数。直列で実行するときは{0, 1}
};

struct ECSChunkCall
{
    Chunk& chunk;
    std::span<const size_t> columns;    // そのChunkのArchetypeの列対応
    ECSJobContext job;
};

using ECSProcessInvoke = void (*)(const ECSChunkCall&);
```

`Run`の`entities`の直後に`ECSJobContext`を書いたProcessだけが、ジョブの番号を受け取る（`Run(count, entities, ECSJobContext job, Read<…>…)`）。`ECSJobContext`はComponentの条件に含めない。書かないProcessの`Run`は今のままとする。直列で登録したProcessが`ECSJobContext`を書いた場合は、常に`{0, 1}`を受け取る。

### 実行

- **直列のProcess**：今と同じくArchetype→Chunkの順に、空でないChunkへ`{0, 1}`を渡して呼ぶ。
- **並列のProcess**：
  1. 空でないChunkを走査順に並べた`ChunkTarget`（Chunkと列対応の組）の配列を作る。配列はProcessが持ち、毎フレーム作り直す（容量は残す）。並列のProcessだけが作る。
  2. ジョブ数を決め、`BeginJobs(jobCount)`があればMainで呼ぶ。配列の大きさがGrain以下ならジョブ数は1とする。
  3. ジョブ数が1なら、Mainがその場で`{0, 1}`を渡して直列に呼ぶ。それ以外は`JobSystem::ParallelFor(JobName(Process名), 0, 件数, Grain, ...)`で各範囲のChunkを呼び（ジョブの番号は`first / Grain`）、Mainは`HelpWait`する。
  4. 全ジョブの後に、`EndJobs()`があればMainで呼び、その後で構造変更を反映する。

ジョブごとの出力を持つProcessは、ジョブ数が1のときも同じ`BeginJobs`・`EndJobs`を通るため、経路で分岐しない。並列のProcessは、Run中にJobSystemが初期化されていることを前提とする（EngineはECSより先にJobSystemを初期化する）。

`ChunkTarget`の構築はChunk数に比例する小さな処理で、毎フレーム作り直す。Chunkは空になってもScene解放まで残り、ポインタは安定しているので、構造の版数によるキャッシュもできる。ただし版数を漏れなく進める保守が要るため、計測で目立った場合だけ入れる。

### 並列のProcessの契約

| 分類 | 対象 |
| --- | --- |
| 共有して読むだけ | Archetype・Chunk・Entityのスロットの構造、ComponentRegistry、`Read`列、Assetのデータ |
| ジョブ単位で書く | `Write`列の自分の行（1つのChunkは1つのジョブだけが受け持つ）、ジョブごとに借りた区画、Processが持つジョブごとの出力バッファ |
| してはいけない | 構造変更、他のEntityのComponentの読み書き、共有状態への直接の書き込み（フレームの共有の提出列、Staticの変更通知など。ジョブごとに借りた区画は除く） |

- 構造変更の要求は、`ECSWorld`が`Run`を呼んだスレッドのIDを覚え、Process実行中にそれ以外のスレッドから来たら`assert`で止める。対象は生成・破棄・Tagの変更・`AddProcess`・`RemoveProcess`の入口。他の項目は検出せず、契約とする。
- Loggerはmutexで守られているため、ジョブから呼んでよい。
- Transformは、親を参照して子孫を更新するため、他のChunkの行に書く例外を持つ。状態の手順で競合を防ぐ。並列に走査するのはDynamicの行だけで、Staticの行は変更したその場で直列に確定して通知する。 [Transformの並列更新](Transform.md#並列更新)

### ジョブごとの出力

書き込み先へ直接書けない出力（提出、通知）は、ジョブごとに分けた区画に書く。

- **書き込み先が区画の配列を持てる場合**：`BeginJobs`で書き込み先から区画をジョブの数だけ借り、ジョブは`job.index`の区画へ直接書く。書き込み先は区画の配列を順に読むだけで、並列もジョブ数も知らない。
- **持てない場合**：Processがジョブごとのバッファを持ち、`EndJobs`で書き込み先へジョブの順に転送する。

```cpp
struct MeshRendererProcess
{
    static constexpr std::uint32_t PARALLEL_GRAIN = 16;

    static void BeginJobs(std::uint32_t jobCount);  // GraphicsSystem::BeginDynamic(jobCount)で今フレームの区画を借りる
    static void Run(std::size_t count, const Entity* entities, ECSJobContext job, ...);  // s_segments[job.index]にだけ書く

private:
    static std::span<DynamicSubmissionBuffer> s_segments;   // 持ち主はGraphicsSystemのフレーム。Runの間だけ使う
};
```

- `BeginJobs`・`EndJobs`は任意で、持たないProcessは何もしない。
- 区画とバッファは縮めずに容量を残す。
- 区画の順はジョブの順なので、結果は直列で実行したときと同じ並びになる。

**Mesh Renderer**：ジョブは、World行列、AABB、Mesh、Materialの列、上書き値の列を、自分の区画（`DynamicSubmissionBuffer`）へ追加する。Materialと上書き値は区画内の平らな配列にコピーし、各件はその区画内の範囲を持つ。コピーはジョブの中の1回だけで、`EndJobs`は持たない。`GraphicsSystem`が未初期化（Graphicsなしで動かすテスト）のときは区画が空で、何も書かない。

ジョブのバッファに組み立てて`EndJobs`でフレームの列へまとめてコピーする形は、10万件で約11MBのコピーが組み立てと同じくらいかかり、直列より遅くなったため採らない。

### 最初の対象

PreRenderのTransform・World Bounds・Mesh Rendererを候補とし、副作用のないWorld Boundsから並列にする。`PARALLEL_GRAIN`は仮の値で始め、ワーカーのTimelineで調整する。Process間の並列実行（`Read`・`Write`の宣言から競合しないProcessを同時に走らせる）は扱わない。

## 破棄と Game との受け渡し

生成待ちの Entity に対する破棄は生成を取り消す。生成済みの Entity では `EntityHierarchy` が列挙した子孫を含めて、`ECSWorld` が渡された Handle をまとめて破棄予約する。`IsActive()` はすぐに `false` を返す。

描画後に GameRuntime が所属 Script を除去する。`ECSWorld` は構造変更を適用した後、行を解放する直前に予約済みの Handle を親子の共通処理（`EntityHierarchy`）に渡す。親子リンクを解除した後、`ECSWorld` が実体を破棄し、移動した行の Slot を更新する。

Game は `World` から Handle と値で操作する。公開する Process だけを型付きの API と Facade に結び付ける。 [World の設計](GameRuntime/World.md) ・ [公開 Process の設計](GameRuntime/APIArchitecture.md)

[ECS の実装仕様](../Implementation/ECS/README.md) ・ [ECS の開発手引き](../Implementation/ECS/DevelopmentGuide.md)
