# JobSystemの設計

JobSystemは、Engine内部の処理を複数のワーカースレッドで並列に実行する汎用の実行基盤である。`Add`・`AddBatch`・`ParallelFor`でジョブを登録して`JobHandle`を受け取り、`Wait`・`HelpWait`・`IsDone`で完了を確かめる。ECSや描画には依存せず、作業領域と結果の格納先は呼び出し側が所有して引数で渡す。

[全体設計](../Architecture.md) ・ [設計方針](../DesignPrinciples.md) ・ [Profilerの設計](Profiler.md)

## 範囲

| 初版で扱う | 初版で扱わない |
| --- | --- |
| 登録単位の完了管理（1つの`JobHandle`で複数ジョブを待つ） | ジョブ間の依存関係、優先度 |
| ワーカーごとのMutex付きキューとWork Stealing | Lock-freeのキュー・FreeList |
| `Wait`（手伝わない）と`HelpWait`（実行しながら待つ） | `HelpWait`で対象のジョブを優先して実行すること |
| ワーカー数の自動決定と明示指定 | CPUアフィニティ、プロセッサグループの制御 |
| Profilerへの計測点 | 戻り値・作業領域・引数回収の管理 |

JobSystemはEngine内部の型であり、Game Scriptには公開しない。CommandListやCommandAllocator、GPU Fenceのように並列処理で使う資源は、利用側（Renderなど）が用意して引数で渡し、ジョブの完了後に回収する。

## 所有と寿命

Engineが`JobSystem`を1つ所有し、他のSystemと同じく`s_instance`を通した`static`窓口で公開する。窓口を使えるのは`Initialize`から`Finalize`までの間に限り、窓口の中では`assert`だけで確かめる。

- `Engine::Initialize`は`Profiler::Initialize`の直後に`JobSystem::Initialize`を呼ぶ。Graphics（Renderスレッド）とECSはJobSystemより後に初期化する。
- `Engine::Finalize`は、JobSystemを使う全System（ECS、Graphics、Asset、Time）を終了してから`JobSystem::Finalize`を呼び、その後で`Profiler::Shutdown`を呼ぶ。ワーカーの`thread_local`な計測の記録先がProfilerの寿命の内側に収まる。
- ワーカーは`Initialize`で起動し、`Finalize`で停止する。名前は`SetThreadDescription`で`Hestia Worker N`とし、デバッガーやPIXで見分けられるようにする。

## 公開API

```cpp
namespace Hestia
{
    /// @brief Profilerに表示するジョブ名。文字列は所有しない
    struct JobName
    {
        constexpr explicit JobName(const char* name) noexcept : value(name) {}
        const char* value;
    };

    struct JobSystemConfig
    {
        std::uint32_t workerCount = 0;      // 0は自動決定
        std::uint32_t slotCapacity = 1024;  // 同時に未完了でいられる登録の数
        std::uint32_t queueCapacity = 4096; // ワーカー1人のキューに積めるジョブの数
    };

    class JobHandle
    {
    public:
        bool IsDone() const noexcept;
        void Wait() const;
        void HelpWait() const;

    private:
        std::uint32_t m_slot = INVALID_SLOT;
        std::uint32_t m_generation = 0;
    };

    class JobSystem
    {
    public:
        void Initialize(const JobSystemConfig& config);
        void Finalize();

        template <class F, class... Args>
        static JobHandle Add(F&& func, Args&&... args);
        template <class F, class... Args>
        static JobHandle Add(JobName name, F&& func, Args&&... args);

        template <class F, class... Args>
        static JobHandle AddBatch(std::uint32_t count, F&& func, Args&&... args);
        template <class F, class... Args>
        static JobHandle AddBatch(JobName name, std::uint32_t count, F&& func, Args&&... args);

        template <class F>
        static JobHandle ParallelFor(std::uint32_t begin, std::uint32_t end, std::uint32_t grain, F&& func);
        template <class F>
        static JobHandle ParallelFor(JobName name, std::uint32_t begin, std::uint32_t end, std::uint32_t grain, F&& func);

        static void WaitAll(std::span<const JobHandle> handles);
        static std::uint32_t GetWorkerCount() noexcept;
        static std::uint32_t GetThreadIndex() noexcept;
    };
}
```

| API | 契約 |
| --- | --- |
| `Add` | `func(args...)`を1回実行するジョブを登録する |
| `AddBatch` | `func(index, args...)`を`index = 0`～`count - 1`で1回ずつ実行するジョブ群を登録し、1つの`JobHandle`で完了を管理する。`count == 0`なら何も登録せず、完了済みの`JobHandle`を返す |
| `ParallelFor` | `[begin, end)`を`grain`個ずつの連続範囲に分け、`func(first, last)`を範囲ごとに実行する。`AddBatch((end - begin + grain - 1) / grain, ...)`のラッパーで、`begin >= end`なら完了済みの`JobHandle`を返す。`grain == 0`は契約違反 |
| `JobHandle::IsDone` | 登録したジョブがすべて終わり、Callableの破棄も済んでいれば`true`。`true`を返した後は、ジョブの書き込みが呼び出したスレッドから見える |
| `JobHandle::Wait` | 完了まで眠って待つ。ジョブは実行しない。ワーカースレッドからの呼び出しは契約違反 |
| `JobHandle::HelpWait` | 完了まで、キューのジョブを実行しながら待つ |
| `WaitAll` | 各`JobHandle`を順に`Wait`する。ワーカースレッドからの呼び出しは契約違反 |
| `GetWorkerCount` | 起動したワーカーの数を返す |
| `GetThreadIndex` | スレッドごとの作業領域を引く番号を返す。ワーカーは0から、それ以外のスレッドは`GetWorkerCount()` |

既定値の`JobHandle`は完了済みとして扱う。`JobName`を受け取るオーバーロードは、名前の有無のほかは同じ挙動とする。

## Callableと引数の契約

### 保持

`func`と`args`は、`std::thread`と同じく値で保持する。保持する型は`std::decay_t<F>`と`std::decay_t<Args>...`で、渡された値カテゴリのまま構築する（左辺値ならコピー、右辺値ならムーブ）。参照のまま渡したいときは、呼び出し側が`std::ref`かポインタを使う。メンバ関数は`Add(&T::Method, object, ...)`の形で登録でき、`std::invoke`の規則で呼ぶ。

保持する型にコピー可能であることは求めない。Move-onlyの型（`std::unique_ptr`など）を保持できる。

### 呼び出しの値カテゴリ

| | `Add` | `AddBatch`・`ParallelFor` |
| --- | --- | --- |
| 呼び出し | 1回だけ`std::invoke(std::move(f), std::move(args)...)` | 各indexで`std::invoke(std::as_const(f), index, std::as_const(args)...)` |
| 要件 | 右辺値として呼び出せること | `const`な左辺値として呼び出せること |
| 破棄 | 呼び出しの後、完了を公開する前 | 全indexの呼び出しの後、完了を公開する前に1回 |

`Add`は1回しか呼ばないため、保持した値をムーブして渡す。値渡しの引数でMove-onlyの値を受け取れる。

`AddBatch`と`ParallelFor`では、**1つのCallableと保持した引数を、複数のワーカーが同時に共有して呼び出す**。`const`な左辺値として呼ぶのはこの契約を型で表すためで、次のものはコンパイルエラーになる。

- 呼び出しで自分の状態を書き換えるCallable（`mutable`なラムダ、`const`でない`operator()`）
- `T&`で受け取る引数

複数のジョブから書き込む先は、ポインタか`std::ref`で渡す。ポインタの先や参照先への書き込みが競合しないようにするのは呼び出し側の責任であり、通常はindexごとに別の要素へ書く。

要件を満たさない場合は`static_assert`で理由を示して止める。ジョブから例外を外へ出すことは許さず、呼び出しを包む関数を`noexcept`にする（投げれば`std::terminate`になる）。

### 格納

`func`と`args`をまとめた型（`Stored`）を、スロットの48バイトのインライン領域へ直接構築する。`sizeof(Stored) > 48`または`alignof(Stored) > 16`のときは`new`でヒープに構築し、インライン領域にはそのポインタを置く。ヒープへの確保は登録したスレッド、解放は完了させたスレッドで行う。サイズの上限は設けない。

格納場所はコンパイル時に決まるため、`invoke`と`destroy`は`Stored`の型と格納場所ごとに作るテンプレート関数のポインタとし、実行時の分岐を持たない。

## JobName

`JobName`は文字列を所有せず、ポインタだけを保持する。渡せるのは、**`Profiler::Shutdown`まで生存する終端付き文字列**（静的な文字列リテラル、または`Profiler::RegisterScopeName`が返したポインタ）に限る。Profilerは、ジョブの完了後も履歴の中でこのポインタを参照するためである。これは`HE_PROFILE_SCOPE`の`name`と同じ規則である。

Profilerを無効にした構成でも`JobName`の型とオーバーロードは残し、値は使わずに捨てる。

## 内部データ

```cpp
// Add・AddBatch 1回の登録に1つ使う
struct alignas(64) JobSlot
{
    // 1ライン目：全ワーカーがfetch_subで書くため、実行中に読むだけのデータと分ける
    std::atomic<std::uint64_t> state;   // 上位32bit：世代、下位32bit：残数
    std::uint32_t nextFree;             // m_freeMutexの下で、空きスロットのときだけ使う
#if HESTIA_PROFILER_ENABLED
    const char* name;                   // JobName。省略時はnullptr
    ProfileFrameRef frame;              // 登録したスレッドが記録中のフレーム
    ProfileClock::time_point enqueueTime;
#endif
    // 2ライン目：登録時に書き、実行中は読むだけ
    alignas(64) void (*invoke)(JobSlot& slot, std::uint32_t index) noexcept;
    void (*destroy)(JobSlot& slot) noexcept;
    alignas(16) std::byte storage[48];
};

// キューに積む実行単位
struct JobItem
{
    std::uint32_t slot;
    std::uint32_t index;
};

// ワーカー1人のキュー。隣のキューとキャッシュラインを共有しない
struct alignas(64) WorkerQueue
{
    std::mutex mutex;
    std::unique_ptr<JobItem[]> ring;    // queueCapacity個の固定長リング
    std::uint32_t head = 0;             // 盗む側が取る先頭（古いもの）
    std::uint32_t count = 0;            // 持ち主は末尾（新しいもの）から取る
};
```

| `JobSystem`のメンバ | 保護 | 役割 |
| --- | --- | --- |
| `std::unique_ptr<JobSlot[]> m_slots` | — | `slotCapacity`個の固定長配列 |
| `std::uint32_t m_freeHead` | `m_freeMutex` | 空きスロットのリストの先頭 |
| `std::atomic<std::uint32_t> m_liveSlotCount` | 変更は`m_freeMutex`の下 | 使用中のスロット数。終了判定に使う |
| `std::unique_ptr<WorkerQueue[]> m_queues` | 各キューの`mutex` | ワーカー数と同じ本数の固定長配列 |
| `std::vector<std::thread> m_workers` | — | `Initialize`で起動し、`Finalize`で`join`する |
| `std::atomic<std::uint32_t> m_roundRobin` | — | 外部スレッドからの登録先と、盗む開始位置を回す |
| `std::atomic<std::uint32_t> m_queuedCount` | 変更は各キューの`mutex`の下 | 全キューにある未取得の`JobItem`の数 |
| `std::mutex m_sleepMutex`／`std::condition_variable m_sleepCv` | — | ワーカーと`HelpWait`が眠る場所 |
| `std::atomic<bool> m_stopping` | 変更は`m_sleepMutex`の下 | `Finalize`が立てる停止要求 |

`thread_local`の`t_workerIndex`（ワーカー以外は`INVALID`）と`t_executing`（実行中のジョブの`JobHandle`）は`.cpp`の内部に置く。

`m_liveSlotCount`・`m_roundRobin`・`m_queuedCount`は、それぞれ別のキャッシュラインに置く。

### 固定長配列にする理由

`JobSlot`と`WorkerQueue`は`std::atomic`と`std::mutex`を含むため、コピーもムーブもできない。`std::vector`の要素にすると、`resize`・`push_back`など再配置を伴う操作がコンパイルできず、要素数を変えない意図もコードから読み取れない。そこで、`Initialize`で`std::make_unique<T[]>(n)`により要素数を決めて確保し、`Finalize`まで要素を移動しない。

- C++20以降の`std::atomic`の既定コンストラクターは値を0で初期化する。`state`は「世代0・残数0」（空き）から始まる。
- `alignas(64)`の型の配列は、C++17のアライメント付き`new`で正しく確保される。
- 空きスロットのリストは、`Initialize`で`nextFree`を順につないで作る。

## JobHandleと世代

`JobHandle`は`(slot, generation)`の値で、所有権を持たない。スロットの状態は64bitの`state`1語にまとめ、1回の読み取りで世代と残数を同時に得る。世代と残数を別の語にすると、世代を確かめてから残数を読むまでの間にスロットが再利用され、別の登録の残数を読んでしまうためである。

1. **確保**：FreeListから取ったスロットに`state.store((generation + 1) << 32 | (count + 1), release)`を書く。世代を上げるのは確保する側だけとする。
2. **実行**：ジョブが1つ終わるたびに`state.fetch_sub(1, acq_rel)`する。
3. **破棄**：結果が1になったスレッドが、Callableを破棄してから、`m_freeMutex`の下で`state.store(generation << 32, release)`により残数を0にし、同じロックの中でスロットをFreeListへ返す。

残数に1を足して確保するのは、**完了を公開する前にCallableの破棄を済ませる**ためである。`Wait`から戻った時点で、キャプチャした値のデストラクターまで終わっている。

完了の公開と返却を同じロックの中で行うのは、**完了を観測したら、その登録のスロットは空きに戻っている**ようにするためである。完了を見たスレッドが次の登録で`m_freeMutex`を取るのは、必ず返却の後になる。公開を先にロックの外で行うと、`Wait`から戻った直後の登録が、完了済みの登録の使っているスロットに当たって容量不足になることがある。

`IsDone`は`state.load(acquire)`を1回読み、**世代が`JobHandle`と違う、または残数が0**なら完了と判定する。スロットは残数が0になった後にしか再利用されないため、世代が違えばその`JobHandle`の登録は完了している。複数のスレッドが同じ`JobHandle`を同時に待っても安全で、参照カウントは持たない。

世代は32bitで、同じスロットが2^32回再利用されるまで古い`JobHandle`を持ち続けると誤判定する。現実の利用では起きないものとして扱う。

## 登録

`Add`と`AddBatch`は同じ内部関数で登録する。`Add`は`count = 1`の登録で、indexを渡さずに呼ぶ`invoke`を使う。

1. `m_freeMutex`の下でFreeListからスロットを1つ取り、`m_liveSlotCount`を1増やす。空きがなければ`Logger::Fatal`で止める。
2. ロックを持たずに、`Stored`をスロットへ構築し、`invoke`と`destroy`を設定する。Profiler有効時は`name`・`frame`（`Profiler::GetCurrentFrame()`）・`enqueueTime`も書く。
3. `state`を確保の値で書く。
4. `JobItem`をキューへ積む。積み先は次のとおり。
   - ワーカー内からの`Add`：自分のキュー
   - 外部スレッドからの`Add`：`m_roundRobin`で選んだキュー
   - `AddBatch`：`m_roundRobin`で開始位置`base`を決め、`k = 0`～`W - 1`について、キュー`(base + k) % W`に`[k·count/W, (k+1)·count/W)`を積む（空の範囲は飛ばす）
   
   各キューへの書き込みは、そのキューの`mutex`を1回取って範囲をまとめて積み、**同じロックの中で`m_queuedCount`を積んだ数だけ増やす**。取得側も同じロックの中で減らすため、積む前に減らされることはない。積むと容量を超える場合は`Logger::Fatal`で止める。
5. 眠っているスレッドを起こす（「待機」の節の通知手順）。`count == 1`なら`notify_one`、それ以外は`notify_all`とする。
6. `JobHandle{slot, generation + 1}`を返す。

## 取得と実行

ワーカーと`HelpWait`は、同じ取得関数と実行関数を使う。

**取得**

1. ワーカーなら、自分のキューを`lock`し、末尾から1つ取る。
2. 空なら、開始位置から順に他のキューを`try_lock`し、取れたキューの先頭から1つ盗む。開始位置は、ワーカーなら自分の次、ワーカー以外なら`m_roundRobin`で決める。
3. それでも取れず`m_queuedCount > 0`なら、`lock`でもう一周する。`try_lock`の失敗だけを理由に眠らないためである。
4. 取れたら、そのキューのロックの中で`m_queuedCount`を1減らす。

持ち主は新しいものから、盗む側は古いものから取り、両者が同じ端を取り合わないようにする。

**実行**

1. `t_executing`を退避し、実行するジョブの`JobHandle`を設定する（`HelpWait`の中で入れ子に実行するため、終わったら戻す）。
2. `invoke(slot, index)`を呼ぶ。
3. `state.fetch_sub(1, acq_rel)`の結果が1でなければ終わる。1なら、そのスレッドが次の順で完了させる。
   1. `destroy(slot)`でCallableを破棄する。
   2. `m_freeMutex`の下で、`state.store(generation << 32, release)`で完了を公開し、スロットをFreeListへ返して`m_liveSlotCount`を1減らす。
   3. `state.notify_all()`で`Wait`中のスレッドを起こす。スロットが既に再利用されていても、`state`の値が変わっているため、待機側は世代の違いから完了と判定する。
   4. 通知手順で`m_sleepCv.notify_all()`し、`HelpWait`中のスレッドと、終了を待つワーカーを起こす。

## 待機

| 呼び出し | 動作 |
| --- | --- |
| `Wait` | `state.load(acquire)`で完了でなければ、読んだ値で`state.wait(value, acquire)`し、完了まで繰り返す |
| `HelpWait` | 完了するまで取得と実行を繰り返し、取れなければ「完了した、または`m_queuedCount > 0`」まで眠る |
| ワーカー | 取得と実行を繰り返し、取れなければ「`m_queuedCount > 0`、または停止要求があり`m_liveSlotCount == 0`」まで眠る。停止の条件が成り立ったら抜ける |

### 眠る手順と通知の手順

ワーカーと`HelpWait`は、`m_sleepMutex`と`m_sleepCv`の標準的な使い方で眠る。

```cpp
// 待機側
std::unique_lock lock(m_sleepMutex);
m_sleepCv.wait(lock, predicate);    // 条件はロックの中で読む

// 通知側：条件に関わる状態を変えた後
{ std::lock_guard lock(m_sleepMutex); }
m_sleepCv.notify_one();             // またはnotify_all
```

通知側は、状態を変えてから`m_sleepMutex`を一度取って離し、その後で通知する。

- 待機側が先にロックを取った場合、待機側はロックを持ったまま条件を読み、`wait`の中で眠ると同時にロックを離す。通知側のロックはその後になるため、通知は眠っている待機側に届く。
- 通知側が先にロックを取った場合、状態の変更はロックの解放より前にあるため、後からロックを取った待機側は変更後の状態を読み、眠らない。

どちらの順でも、通知の取りこぼしは起きない。この手順をとる状態の変更は、キューへの登録、登録の完了（完了の公開とスロットの返却が済んだ後）、停止要求の3つである。

`Wait`は`std::atomic::wait`を使う。値の比較と眠る処理を不可分に行うため、通知の取りこぼしは起きない。完了後にスロットが再利用されても、`state`の値が変わるので待機側は起き、世代の違いから完了と判定する。

`m_sleepCv`の通知では、ワーカーも`HelpWait`も区別せずに起こす。登録の完了時の`notify_all`では、キューが空のワーカーも起きてすぐ眠り直すが、このコストは初版では許容し、計測で判断する。

### 利用規則

- ワーカー上での`Wait`と`WaitAll`は禁止する。全ワーカーが眠ると、キューに残ったジョブを誰も実行できずデッドロックになるためである。`t_workerIndex`で`assert`する。
- ジョブの中での`HelpWait`は許可する。ただし、**自分が属する登録の`JobHandle`を待つこと**（自分が終わるまで残数が0にならない）と、**ジョブ同士が互いを待つ循環**は禁止する。前者は`t_executing`との比較で`assert`する。循環は検出せず、利用側の契約とする。
- `HelpWait`で拾うジョブは選べないため、待っている登録と無関係な長いジョブを実行することがある。入れ子の`HelpWait`はスタックを消費するため、ジョブの中の`HelpWait`は浅く保つ。
- Renderスレッドは原則として`Wait`を使う。Main側の長いジョブを拾って描画の提出が遅れないようにするためである（強制はしない）。

## 終了と停止中の追加

`Finalize`の事前条件は、ワーカー以外で`Add`・`AddBatch`・`ParallelFor`を呼ぶスレッドがもういないこととする。具体的には、Renderスレッドが停止済みで、Mainスレッドが`Finalize`を呼んでいる状態である。この事前条件はEngineの終了順序で保証し、`Finalize`と外部スレッドからの登録が同時に起きる状況は扱わない。

1. `m_sleepMutex`の下で`m_stopping = true`にし、`m_sleepCv.notify_all()`する。
2. ワーカーは、キューのジョブを処理し続ける。実行中のジョブが子ジョブを登録すれば、それも処理する。
3. ワーカーは、`m_stopping`かつ`m_liveSlotCount == 0`（キューにも実行中にも登録が残っていない）を確かめて抜ける。最後の登録を完了させたスレッドが通知するため、眠っているワーカーも起きて抜ける。
4. Mainスレッドは全ワーカーを`join`する。

停止中の登録は、**実行中のジョブの中から（ワーカー上で）行うものだけを許可**する。外部スレッドからの登録を`m_stopping`の後に検出したら`assert`で止める（同時に起きる競合は事前条件違反であり、確実に検出することは保証しない）。`Finalize`の後は、`JobHandle`を含むすべての操作を契約違反とする。

## メモリオーダー

| 箇所 | 同期 | 保証すること |
| --- | --- | --- |
| Callableの構築→キューへの公開 | 確保の`state.store(release)`とキューの`mutex` | ジョブを取ったスレッドから、構築済みのCallableと引数が見える |
| ジョブの書き込み→残数の減算 | `fetch_sub(acq_rel)` | releaseで各ジョブの書き込みを公開し、acquireで破棄するスレッドがすべてのジョブの書き込みを引き継ぐ |
| 破棄→完了の公開 | `state.store(release)` | 完了を観測したスレッドから、ジョブの書き込みとCallableの破棄が見える |
| 完了の判定 | `state.load(acquire)`・`state.wait(acquire)` | `IsDone`が`true`、または`Wait`から戻った後に、ジョブの書き込みが見える |
| 完了の公開とスロットの返却→再利用 | `m_freeMutex` | 公開と返却が1つのロックの中で起きるため、完了を観測したスレッドの次の確保は返却より後になる。再利用する登録は前の登録の完了より後に位置づけられ、世代が変わった`state`を読んだスレッドも、前の登録の書き込みを観測できる |
| 眠る・起こす | `m_sleepMutex`と通知の手順、`std::atomic::wait` | 通知の取りこぼしがない |

`m_queuedCount`と`m_liveSlotCount`はロックの中で変更し、ロックの外では眠るかどうかの判断にだけ使うため、`relaxed`で読んでよい。判断を誤っても、取得の再試行か通知の手順で回復する。`seq_cst`は使わない。

## ワーカー数

`workerCount == 0`のときは、`GetLogicalProcessorInformationEx(RelationProcessorCore)`で物理コア数を数え、`物理コア数 - 2`（MainとRenderの分）、最低1とする。SMTの兄弟の論理コアとP/Eコアの区別は数に反映しない。起動時に、物理コア数・論理コア数・決定したワーカー数をログに出す。

ワーカー数は`JobSystemConfig`で明示でき、ワーカー数と分割粒度ごとの性能はProfilerの計測で比べる。アフィニティは設定せず、Windowsのスケジューラーに任せる。

## Profiler

表示と記録の構造は[ProfilerのJob Systemモジュール](Profiler.md#job-systemモジュールphase-3)に定める。JobSystem側は次の計測点だけを持ち、`HESTIA_PROFILER_ENABLED`が無効な構成では計測のコードとスロットの計測用フィールドを残さない。

| 計測点 | JobSystemが行うこと |
| --- | --- |
| 登録 | `Profiler::GetCurrentFrame()`の結果と`JobName`、登録時刻をスロットに書く |
| 実行 | `invoke`だけを`Profiler::JobScope`で囲み、帰属先・ジョブ名・登録時刻・他のワーカーのキューから取ったか（自分のキューを持たない外部スレッドの`HelpWait`は含めない）を渡す。完了処理の時間は含めない |
| `Wait`・`HelpWait` | 呼んだ時点で未完了の場合だけ、`Profiler::JobWaitScope`で囲む |
| ワーカーの起動 | `Profiler::BeginWorkerThread(workerIndex)`で記録先を登録する |
| ワーカーが眠る直前 | `Profiler::FlushWorker(true)`で溜めた記録を提出する。眠る前に必ず提出するため、終了時に残る記録はない |
| `Initialize` | ワーカーの起動前に`Profiler::SetJobSystemInfo({ workerCount, physicalCores, logicalCores })`を呼ぶ |

## 契約違反と容量

[エラー処理の方針](../DesignPrinciples.md#エラー処理)に従い、回復しない。

| 状況 | 扱い |
| --- | --- |
| スロットの枯渇、キューの容量超過 | 容量と`JobSystemConfig`の項目名を付けて`Logger::Fatal` |
| ワーカー上の`Wait`・`WaitAll`、自分の登録への`HelpWait`、`grain == 0`、停止後の外部スレッドからの登録 | `assert` |
| `Initialize`前と`Finalize`後の操作 | 窓口の`assert` |
| ジョブの循環待ち、`AddBatch`の共有データへの競合する書き込み | 検出しない（利用側の契約） |

容量の既定値は仮の値とし、実際の利用で不足したら`JobSystemConfig`で見直す。

## 初版の確認項目

- `Add`・`AddBatch`・`ParallelFor`のジョブが、各index・各範囲ちょうど1回ずつ実行される。`ParallelFor`の範囲は`[begin, end)`を隙間も重なりもなく覆う。
- `IsDone`が`true`、または`Wait`・`HelpWait`・`WaitAll`から戻った後に、ジョブの書き込みが見える。
- 完了済みの登録のスロットが再利用された後も、古い`JobHandle`は完了と判定される。複数のスレッドが同じ`JobHandle`を同時に待てる。
- Move-onlyのCallableと引数を`Add`で登録でき、完了前に破棄される。48バイトを超えるCallableもヒープに退避して実行できる。
- ジョブの中からの`Add`と`HelpWait`が、ワーカー数1でもデッドロックしない。
- `Finalize`が、実行中のジョブが登録した子ジョブを含めてすべて処理してからワーカーを停止する。
- 禁止した操作が`assert`で止まり、容量の超過が`Fatal`になる。

## 今後の検討事項

初版では採用を確定しない。必要性は計測と利用側の設計から判断する。

- ジョブ間の依存関係と優先度
- `HelpWait`で、待っている登録のジョブを優先して実行すること
- ジョブの中からの`HelpWait`の許可範囲の見直し
- MainとRenderが同時に使う場合に、重要なジョブの完了が遅れないようにするスケジューリング
- 登録単位の`state`に対する`fetch_sub`の競合（ジョブの粒度の調整と実測で判断する）
- `m_sleepMutex`による登録・完了ごとの通知のコストと、完了時の`notify_all`で起きる無駄な起床
- ECSのProcessを複数Chunk単位で並列に実行する方法（ECS側の設計で扱う）

## 関連

- [全体設計](../Architecture.md)
- [設計方針](../DesignPrinciples.md)
- [Profilerの設計](Profiler.md)
- [ECSの設計](ECS.md)
- [レンダースレッドの設計](Graphics/RenderThread.md)
