# Profiler

## 目的とスコープ

エンジン全体の状態をフレーム単位で横断的に解析し、計測基盤とUIを分離する。[全体設計](../Architecture.md) ・ [設計方針](../DesignPrinciples.md)

### Phase 1（実装済み）

- 計測基盤コア（`Engine.dll`単一所有、static API、RAIIマクロ、`ThreadContext`、2000フレームRing Buffer）
- Overview（`Frame Time` / `Main Work` / `Render Work`折れ線、FPS、推定最大FPS、ガイドライン）
- Breakdown（Main Thread / Render Thread / Rendering / Cullingの4グラフ）
- Details（Main Thread / Render ThreadのHierarchy・Timeline、Rendering・Cullingの`RenderStats`階層テーブル）
- 履歴操作（クリック選択・GameのPause連動・ズーム・スクロール・左右キー移動・X軸同期）

### Phase 2（本設計の対象）

- **Step 2-A（GPU計測）**：DX12 Timestamp QueryによるGPU Pass計測、Overviewへの`GPU Work`追加とGPU込みの推定最大FPS、GPU Breakdown（積み上げ棒）、GPU Details（Pass Hierarchy / GPU Timeline）
- **Step 2-B（Memoryモジュール）**：OS RAM（Working Set / Private）、DXGI VRAM（Usage / Budget）、エンジン管理GPUリソース統計の収集とBreakdown / Details追加
- **Step 2-C（ECSモジュール）**：フレーム末尾の軽量構造スナップショット（`Entities` / `Archetypes` / `Chunks` / `Chunk Memory`）＋低頻度構造変更イベント（`Created` / `Destroyed` / `Archetype Moves`）とArchetype一覧テーブル
- **Step 2-D（Scene / Game Statsとウィンドウツールバー）**：`SceneWindow` / `GameWindow`へのツールバー新設とStatsオーバーレイ表示、およびEdit / Pause中も2000フレーム履歴を保護したまま最新1フレームだけ更新する`LiveStatsOnly`モード

### Phase 3以降（後続候補）

- Frame Pacer連携（バックグラウンドFPS制限、VSync待機計測）
- Status Bar常時表示
- Job Systemモジュール（ワーカーのTimeline・Hierarchy・`Jobs`グラフ。[Job Systemモジュール](#job-systemモジュールphase-3)に定める）
- Physicsモジュール
- 必要に応じたグローバル`new` / `delete`等のAllocationフック

## 配置・所有・依存方向とビルド構成

### モジュール配置と所有

| 領域 | 配置先 | 所有・責務 |
| --- | --- | --- |
| 計測基盤 | `Engine/Include/Profiler/`、`Engine/Source/Profiler/` | `Engine.dll`内に単一所有。計測API、`ThreadContext`管理、2000フレーム履歴、`LiveStats`、`RenderStats`・`ScopeEvent`保持を担当。Editor・ImGuiへ依存しない |
| Profiler UI | `Engine/Include/Editor/Profiler/`、`Engine/Source/Editor/Profiler/` | 計測基盤の読み取りAPIのみを参照し、Overview・Breakdown・Details・グラフ描画・GameのPause連動を担当 |

- **DLL境界の扱い**：`Utility.lib`は`Application.exe`・`Engine.dll`・`Game.dll`へ個別に静的リンクされるため、計測基盤を`Utility.lib`へ置くとDLLごとに状態と`thread_local`が分裂する。計測基盤の実体は`Engine.dll`に単一配置する。
- **`Application.exe`からの時間受け渡し**：`Application.exe`は`Engine.dll`へリンクしない原則を維持し、既存の`EngineAPI::FrameExecute`で`deltaTime`を渡して`FrameTime`として記録する。
- **`Game.dll`境界**：Engine側の`GameRuntime`呼び出し境界（`Script`区間）を計測対象とする。Game Script内部の個別スコープ計測が必要になった段階で`GameEngineAPI`へ`ProfilerAPI`関数テーブルを追加する。

### ライフサイクル

1. `Engine::Initialize`で`Log`初期化直後に`Profiler::Initialize()`を呼ぶ。
2. `Engine::Finalize`で`GraphicsSystem::StopRenderThread()`とEditorの破棄が完了した後、`Log`終了前に`Profiler::Shutdown()`を呼ぶ。全ワーカースレッド停止後に解放することで`ThreadContext`破棄の安全性を保つ。

### ビルド構成とコンパイル時制御

[Hestia_Configuration.props](../../Props/Hestia_Configuration.props)を基準に、`HESTIA_PROFILER_ENABLED`は既定で`HESTIA_EDITOR`または`HESTIA_TEST`時のみ`1`とし、Development / Shipping構成では既定`0`とする（計測基盤自体はEditor非依存のため、将来Development構成でも単一フラグで有効化できる）。

| マクロ | 制御対象 | 既定値（Editor / Test） | 既定値（Development / Shipping） |
| --- | --- | --- | --- |
| `HESTIA_PROFILER_ENABLED` | 計測基盤全体の有効化 | `1` | `0` |
| `HESTIA_PROFILE_TIMING` | Breakdown区間・スレッド総時間の計測 | `1` | `0` |
| `HESTIA_PROFILE_COUNTERS` | `RenderStats`・描画・カリング統計の計測 | `1` | `0` |
| `HESTIA_PROFILE_SCOPES` | 詳細`ScopeEvent`（Timeline / Hierarchy用）の記録 | `1` | `0` |
| `HESTIA_PROFILE_GPU` | DX12 GPU Timestamp Query（Editor構成のみ有効） | `1`（Editor）／`0`（Test） | `0` |

無効構成では計測マクロを`((void)0)`に展開し、引数の式評価を含めてコンパイル時に除去する。計測マクロの引数には本来の処理に必要な副作用を持たせない。

## BreakdownとDetailsの分離と計測API

Breakdown（2000フレームの俯瞰）とDetails（選択1フレームの深掘り）は目的と粒度が異なるため、計測API・データ構造・コンパイル時制御を分離する。

| 観点 | Breakdown | Details |
| --- | --- | --- |
| 目的 | ボトルネックの領域特定と2000フレーム推移の把握 | 選択フレーム内の関数・Process・Pass単位の原因特定 |
| 粒度 | 粗粒度・排他的な固定enum（色分け可能な数に絞る） | 細粒度・自由なスコープ名（入れ子可、ホットパス中心） |
| 格納先 | スレッド／GPU別固定長`float`配列 | `ScopeEvent` / `GpuScopeEvent`配列（選択時にツリー／配置を構築） |
| マクロ | `HE_PROFILE_BREAKDOWN(category)` | `HE_PROFILE_SCOPE(name)` |
| 制御フラグ | `HESTIA_PROFILE_TIMING` | `HESTIA_PROFILE_SCOPES` |

### 公開計測APIとマクロ

呼び出し側へのProfilerインスタンス注入を不要にするため、static APIとRAIIスコープマクロで提供する。ローカル変数名の一意化には`__COUNTER__`を使用する。

```cpp
#define HE_PROFILE_JOIN_IMPL(left, right) left##right
#define HE_PROFILE_JOIN(left, right) HE_PROFILE_JOIN_IMPL(left, right)

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
#define HE_PROFILE_BREAKDOWN(category) \
    const ::Hestia::Profiler::BreakdownScope HE_PROFILE_JOIN(heBreakdown, __COUNTER__){category}
#else
#define HE_PROFILE_BREAKDOWN(category) ((void)0)
#endif

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_SCOPES
#define HE_PROFILE_SCOPE(name) \
    const ::Hestia::Profiler::Scope HE_PROFILE_JOIN(heScope, __COUNTER__){name}
#else
#define HE_PROFILE_SCOPE(name) ((void)0)
#endif
```

- **`HE_PROFILE_BREAKDOWN`と`ScopeEvent`の連携**：`HE_PROFILE_BREAKDOWN(category)`はトップレベルの重複しない区間のみに配置する。`HESTIA_PROFILE_SCOPES == 1`かつ`FullHistory`モードのときは同じ1回の開始・終了クロック計測でDetails側の親`ScopeEvent`も同時に記録する。
- **`HE_PROFILE_SCOPE(name)`**：Shutdownまで生存する終端付き文字列`const char*`（静的文字列リテラルや`Profiler::RegisterScopeName`登録済みポインタ）を受け取り、ネスト可能な`ScopeEvent`を記録する。EntityやSubMesh単位の内側ループには配置しない。
- **`ECSProcess`の自動計測**：`ECSSystem::RegisterProcess`で渡されるProcess名を`ECSProcess`に保持し、`ECSWorld::Run`内で各`ECSProcess`実行時に`HE_PROFILE_SCOPE`と同等のスコープ記録を行う。[ECSの設計](ECS.md)
- **描画・カリング統計計測（`HESTIA_PROFILE_COUNTERS`）**：View／Light開始時に`RenderStats`の記録枠を開く`HE_PROFILE_RENDER_STATS(name, kind)`（またはターゲットキー付き開始API）と、集計値を一括提出する`HE_PROFILE_SUBMIT_RENDER` / `HE_PROFILE_SUBMIT_CULLING`を提供する。各パスは件数を`PassOutput`のローカルな木（`PassStatsEntry`）に足すだけにし、Submitでレンダースレッドがパスの順に`HE_PROFILE_RENDER_STATS`のScopeを開き直して提出する（Camera→LightShadow→Cascade、GBuffer、Forward、UI）。パスのジョブはProfilerの記録枠に触れない。

## Breakdownカテゴリ定義とFrameTime

各スレッドおよびGPUの1フレーム総時間（`MainTotalMs` / `RenderTotalMs` / `GpuTotalMs`）を計測し、未分類の経過時間を`Others`として自動算出する。待機時間は実処理時間と明確に分離する。

$$
\text{Others} = \max\left(0,\ \text{TotalMs} - \sum \text{KnownCategories}\right)
$$

### Main Thread

| 種別 | カテゴリ | 対象 |
| --- | --- | --- |
| 実処理 | `Fixed Update` | `Engine::FixedUpdate`のECS・Script（フレーム内複数回分は合算） |
| 実処理 | `ECS` | `FrameBegin`、`Update`、`LateUpdate`、`PreRender`、`StaticRenderSync` |
| 実処理 | `Script` | 通常フレームの`GameRuntime::Update` / `LateUpdate` |
| 実処理 | `Editor UI` | `Editor::PrepareFrame`（パネル構築、`ImGui::Render`、`UpdatePlatformWindows`、スナップショット作成） |
| 実処理 | `Frame End` | Editorコマンド反映、`EndFrame`、Scene保存・切替、入力終了処理 |
| 実処理 | `Others` | Main総時間から上記および`Render Wait`を除いた残り時間 |
| 待機（低彩度） | `Render Wait` | `GraphicsSystem::Render`の2枠満杯によるレンダースレッド空き枠待ち |

### Render Thread

レンダースレッドの仕事は、準備・発行・自分の分のパス・待機・結合になる。描画パスの重さは、下の「Render Passes」グラフとワーカーのTimelineで見る。 [並列描画のフレームの流れ](Graphics/ParallelRender.md#フレームの流れ)

| 種別 | カテゴリ | 対象 |
| --- | --- | --- |
| 実処理 | `Frame Setup` | `DX12Backend::Update`、コマンドの消化、転送、PSOとMaterialの解決、ビューの設定、計画 |
| 実処理 | `Own Pass` | レンダースレッドが自分で処理したパス（最初のビューの先頭のパス。影があればShadow） |
| 実処理 | `Submit` | リストの結合、統計の合流、`ExecuteCommandLists` |
| 実処理 | `Overlay Render` | `IOverlayHook::RecordMain`、`PostExecute`、`Present` |
| 実処理 | `Others` | Render総時間から上記および待機を除いた残り時間 |
| 待機（低彩度） | `Pass Wait` | ワーカーで実行したパスのジョブの完了待ち |
| 待機（低彩度） | `GPU Wait` | `DX12Frames::BeginFrame`のFence完了待ち |

`workMs`は「合計 − 末尾の待機区間（`GPU Wait`）」とする。`Pass Wait`はフレームの完成までの経路にあるため`workMs`に含め、OverviewのRender Workと推定FPSの意味を保つ。

### Render Passes（全スレッドの合計）

Breakdownのグラフとして、`Build`・`Sort`・`Record`の積み上げ棒を持つ。各パスは段階ごとのCPU時間（分割ジョブの分は範囲ごとに測って合計する）を`PassOutput`に書き、Submitでレンダーフレームへ提出する（`HE_PROFILE_SUBMIT_PASS_TIMES`）。どのパスが重いかは、ワーカーのTimelineとHierarchyのジョブ名（パス名）で見る。

### GPU（Phase 2 / Step 2-A）

| カテゴリ | 対象 |
| --- | --- |
| `Shadow` | 各Viewの`ShadowPass`（全カスケード合算） |
| `GBuffer` | `GBufferPass`の記録区間 |
| `Pre Lighting` | Lightingの前に入る`.scrsh`のパス（SSGI・SSR） |
| `Lighting` | `LightingPass` |
| `Forward Opaque` | `ForwardRenderPass`の不透明バッチ記録区間 |
| `Background` | 背景の記録区間（`ForwardRenderPass`内で、カメラの背景Materialを全画面に描く処理） |
| `Forward Transparent` | `ForwardRenderPass`の透明バッチ記録区間 |
| `Post Process` | Forwardの後に入る`.scrsh`のパス（Bloom・ToneMapなど） |
| `UI` | `UIRenderPass` |
| `Overlay` | 最後のリスト（オーバーレイ）の`OverlayHook::RecordMain`（BackBufferコピー／遷移・メインImGui描画） |
| `Others` | フレーム全体のGPU時間から上記の合計を引いた残り時間（GBufferとForwardのバリア・クリア等） |

※`PostExecuteOverlay`（切り離しマルチビューポート描画）はImGui DX12バックエンド内部の別CommandListを使用するため、Timestamp計測対象外とする。将来Render Passが増えた場合はカテゴリ構成を見直す。

**複数のCommandListでの区間**

- 区間の添字は、予約のたびに原子的な加算で1つずつ取る（`DX12GpuTimer::AllocateScope`）。記録範囲の数は実行時に決まるため、先に数を決めない。
- 記録器のリストの中の区間は、そのリストの中で開いて閉じる（`HE_PROFILE_GPU_SCOPE(recorder, ...)`）。範囲に分けて記録したパスは、リストごとに同じ名前の区間を持つ。Breakdownは最上位の区間の合計なので、パスの時間はリストの区間の合計になる。
- GBufferとForward以外のパスは、パス全体で1つの区間を持つ。Frame Setupで予約し、パスを実行するジョブが、バリアの前と記録の後にTimestampを書く。ComputeのパスはPassごとの区間になるので、BloomやSSGIの内訳も見える。Shadowはリストをまたぐので、カスケードの区間は親にShadowの区間を指定する。親は子より先に予約するため、親の添字は子より小さい。
- フレーム全体の区間（添字0と1）は、開始だけを記録した先頭のリストと、最後のリスト（オーバーレイ）の末尾で記録する。同じキュー上のTimestampなので、リストをまたいでも比べられる。

`FrameTime`は`Application`が`Engine::FrameExecute`へ渡す`deltaTime`を使用する。

## データ構造・マルチスレッド同期・2000フレーム履歴

### `ThreadContext`とゼロ同期記録

- `Profiler`内部のレジストリが全`ThreadContext`を`std::vector<std::unique_ptr<ThreadContext>>`で所有し、各スレッドは初回アクセス時のみmutexで登録して`static thread_local ThreadContext*`へキャッシュする。
- フレーム内の高頻度な計測ではmutex、atomic、`unordered_map`検索を行わず、自スレッド専有の`ThreadContext`内の固定配列・ローカルバッファへ直接書き込む。
- 各スレッド（およびGPU Readback回収時）がフレーム完了タイミングで`FrameId`・`ProfileRecordMode`を指定して提出し、その集約時のみ軽量mutexで同期する。

### Frame ID直接マップRing Buffer

- `FrameHistory`は固定長2000要素の配列`std::array<FrameRecord, 2000>`とし、**`slotIndex = frameId % 2000`**へ直接配置する。
- 各`FrameRecord`は`std::uint64_t frameId`と有効ビットマスク`std::uint8_t validFlags`（`Main`、`Render`、`Gpu`、`Memory`、`Ecs`等）を持つ。
- Main Threadが`FullHistory`フレーム開始時に`slotIndex`のスロットを初期化（`frameId = frameId`、`validFlags = 0`、配列クリア）する。
- Render ThreadおよびGPU Readback回収は、提出先の`slot.frameId == targetFrameId`を照合してから結果をマージし、対応する有効ビットを立てる。2000フレーム以上遅延した結果は`frameId`不一致で破棄する。
- **GPU遅延到着の扱い**：履歴の公開・確定判定（`IsComplete()`＝`Main | Render`）はGPU Readbackを待たずに進め、`Gpu`フラグが未到着の最新1〜2フレームはグラフ上で欠損（`NaN`）として扱い、回収完了時に後から同じ`FrameRecord`へ反映する。

### 計測記録の3モードと`LiveStatsOnly`（Phase 2 / Step 2-D）

Editor構成での記録モードを`ProfileRecordMode`（`Off` / `LiveStatsOnly` / `FullHistory`）の3段階で制御し、2000フレーム履歴の保護とEdit中のリアルタイムStats表示を両立する。

| モード | 発生条件 | 2000フレーム履歴 | `ScopeEvent` / ECS詳細 | `LiveStats`（最新1枠） |
| --- | --- | --- | --- | --- |
| `Off` | Edit / Pause中 かつ Scene/Game Stats両方OFF | 書かない | 記録しない | 更新しない（コスト0） |
| `LiveStatsOnly` | Edit / Pause中 かつ SceneまたはGame Stats表示ON | **触らない（保護）** | 記録しない | 最新1フレーム分だけ更新 |
| `FullHistory` | Play中（およびPause中のStep実行フレーム） | 通常記録 | 通常記録 | `FrameHistory`最新確定枠を共用 |

- `LiveStatsOnly`では専用セッションの軽量フレームIDとモードを`RenderFramePacket`へ乗せ、Main / Render / GPU / Memoryの集計結果（Breakdown work時間・`FrameTime`・`RenderStats`・RAM / VRAM）だけを独立した`m_liveStats`（1枠の`FrameRecord`相当）へマージする。
- これにより、Play停止後やPause中にProfilerの2000フレーム履歴を固定したままでも、`SceneWindow` / `GameWindow`上のStatsをリアルタイムに更新できる。[Edit／Play](EditorPlayMode.md)

### `ScopeEvent` / `GpuScopeEvent`の保持と選択時構築

- 各`FrameRecord`が`std::vector<ScopeEvent> mainScopes`・`renderScopes`、およびGPU用の`std::vector<GpuScopeEvent> gpuScopes`を2000フレーム分保持する。
- `GpuScopeEvent`は`const char* name`、開始／終了GPU tick（または開始からの相対ms）、`std::uint16_t parentIndex`、`std::uint16_t depth`、`std::uint8_t section`（`GpuBreakdownCategory`）を保持する。
- Hierarchyツリー（同一親下の同名集約、`Total ms`、`Self ms`、`Total %`、`Self %`、`Calls`）およびTimeline配置データは履歴には保存せず、**UIでフレームが選択されたときに1回構築してキャッシュする**。

### `RenderStats`（Camera・Light共通の配列記録）

- `Camera` Component（[Camera.h](../../Engine/Include/Graphics/Camera.h)）へ専用タグは追加せず、`Entity`の`Name` Component（`Name::value`）を`CameraSubmission`（および`DirectionalLightData`）へ`std::string name`で値コピーして渡す。`SceneWindow`は`"Scene"`、既定カメラは`"DefaultCamera"`を設定する。
- 文字列インターンは行わず、`RenderStats`が`std::string name`をそのまま所有する。
- 各View・Lightの開始時に`renderStats`配列へ新規エントリを追加し、その配列添字（`statsIndex`）を現在の記録先に設定する。これにより、同名カメラが存在しても配列添字で区別して重複を許容でき、二重計上を防げる。
- Phase 2（Step 2-D）では`RenderStats`に不透明なターゲット識別キー`std::uintptr_t targetKey`（`CameraSubmission::target`のポインタ値、該当なしは`0`）を持たせ、GameWindow（`graphics.GetGameRenderTarget()`）およびSceneWindow（`&m_sceneTarget`）が自身のView統計と配下Shadow統計を正確に照合できるようにする。

```cpp
enum class RenderStatsKind : std::uint8_t
{
    Camera,
    LightShadow,
    Pass,
};

struct RenderCounters
{
    std::uint64_t drawCalls = 0;
    std::uint64_t batches = 0;
    std::uint64_t instances = 0;
    std::uint64_t triangles = 0;
    std::uint64_t vertices = 0;
};

struct CullingCounters
{
    std::uint64_t staticCandidates = 0;
    std::uint64_t staticVisible = 0;
    std::uint64_t dynamicCandidates = 0;
    std::uint64_t dynamicVisible = 0;
};

struct RenderStats
{
    std::string name;
    RenderStatsKind kind = RenderStatsKind::Pass;
    std::size_t parentIndex = NO_RENDER_STATS;
    std::uintptr_t targetKey = 0; // Phase 2で追加: Camera単位のRenderTarget識別用
    RenderCounters render;
    CullingCounters culling;
};
```

- **`vertices`の計測方法**：メッシュ固有頂点数基準を採用する。`UploadMesh`（`DXMesh`構築時）に各`SubMesh`のインデックス範囲が参照する固有頂点数を1回だけ事前計算して`DXMesh`へ保持し、描画時は実行時コストなしで`subMeshUniqueVertexCount * instanceCount`を計上する。
- **`CullingCounters`の計測方法**：[RenderWorld.cpp](../../Engine/Source/Graphics/RenderWorld.cpp)の`CullFrustum`が、判定した登録数をCandidates、`IntersectFrustum`通過数をVisibleとして戻り値で返す。範囲に分けて集めたときは範囲の件数を合計し、パスが`PassOutput`の項目に足す。
- **Light側のカリング**：Shadow Cascadeごとのカリングは`LightShadow`（配下のCascade `Pass`）エントリの`CullingCounters`として記録する。

## Phase 2各サブシステムの計測設計

### GPU Timestamp Query（Step 2-A）

- **置き場所**：Query・読み戻し・区間の予約は`DX12GpuTimer`がまとめて持ち、`DX12Frames`の`FrameContext`ごとに1つ置く。
- **初期化と非対応環境ガード**：`DX12Frames`初期化時に`ID3D12CommandQueue::GetTimestampFrequency`でGPU周波数（Hz）を取得する。取得失敗または`0`の環境（一部WARP等）ではGPU計測のみ安全に無効化する。
- **QueryHeapとReadback**：`ID3D12QueryHeap`（`D3D12_QUERY_HEAP_TYPE_TIMESTAMP`、1024クエリ＝フレーム全体と511区間）・`D3D12_HEAP_TYPE_READBACK`バッファ・予約した区間の配列と、測っているフレームの番号・記録モードを保持する。
- **記録と解決**：
  - `DX12Frames::BeginFrame`でその`FrameContext`の前フレームFence完了を待った直後に、前回分のReadbackバッファを`Map`してticksを読み出し、区間ごとの経過時間と親子関係から`GpuBreakdown`および`GpuScopeEvent`列を組み立てて`Profiler::SubmitGpuFrame(...)`へ送る（その後`Unmap`）。
  - 最初に送るリストへフレーム全体の開始Timestamp（Query 0）、各Pass／Cascade境界にスコープTimestamp、最後に送るリストの`Close()`直前に終了Timestamp（Query 1）と`ResolveQueryData`を記録する。
  - クエリ上限を超える場合は安全に新規クエリの追加だけをスキップし、描画を止めない。

### Memory計測（Step 2-B）

グローバル`operator new` / `delete`フックは導入せず、以下の3系統に絞って低負荷に収集する。

| 系統 | 取得方法 | 備考 |
| --- | --- | --- |
| RAM | Win32 `GetProcessMemoryInfo`（`PROCESS_MEMORY_COUNTERS_EX`） | `WorkingSetSize`、`PrivateUsage`を取得。200〜250ms間隔キャッシュ |
| VRAM | `DX12Device`が選定済み`ComPtr<IDXGIAdapter4>`を保持し、`IDXGIAdapter3::QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, ...)`を実行 | `CurrentUsage`、`Budget`を取得。200〜250ms間隔キャッシュ（WARP等で失敗時は0） |
| エンジン管理GPUリソース | `DX12Resources` / `DX12Pipelines` / `DX12Frames` / `DX12Presentation`から収集 | Mesh数、Texture数、Material数、PSO数、RenderTarget数、ShadowMap数、Upload Buffer確保バイト数等 |

### ECS計測（Step 2-C）

ホットパスの重いカウンタを避け、以下の構造スナップショット＋低頻度構造変更イベントのみ計測する。[ECSWorld.h](file:///c:/Users/tartn/Desktop/Hestia/Engine/Include/ECS/ECSWorld.h)

- **構造スナップショット（フレーム末尾で1回収集）**：
  - 総`Entities`、総`Archetypes`、総`Chunks`（全Archetypeの`GetChunkCount()`合計）、総`Chunk Memory`（全Archetypeの`GetChunkCount() * chunkByteSize`合計）
  - `FullHistory`モード時のみ`ArchetypeStats`配列（`Components`ラベル、`Entities`、`Chunks`、`Capacity`、`ChunkByteSize`）を収集する。`Components`署名ラベルは`Archetype`単位（または署名キャッシュ）で初回生成時に登録し、毎フレームの文字列組み立てを避ける。
- **低頻度構造変更イベント（フレーム内加算）**：
  - `Created`（`ApplyCreate`成功時）、`Destroyed`（`FlushDestroy`で実体削除時）、`Archetype Moves`（`MoveEntity`成功時）を加算する。

## Profiler UI・履歴操作・グラフ描画

### 3領域構成とグラフ・詳細タブの構成

```text
Profiler [FPS] [Estimated FPS]
├─ Overview     Frame Time / Main Work / Render Work / GPU Work の折れ線（共通Y軸・8.33ms / 16.67msライン）
├─ Breakdown    グラフを縦に配置（展開・折りたたみ・非表示・高さ変更）
│  ├─ Main Thread    積み上げ棒（待機は低彩度）
│  ├─ Render Thread  積み上げ棒（待機は低彩度）
│  ├─ Render Passes  積み上げ棒（全スレッド合計の Build / Sort / Record）
│  ├─ GPU            積み上げ棒（Phase 2）
│  ├─ Rendering      折れ線（全View合計の Draw Calls / Batches / Instances / Triangles / Vertices）
│  ├─ Culling        折れ線（全View合計の Candidates / Visible / Culled / Culling Rate）
│  ├─ Memory         折れ線（RAM Working Set / RAM Private / VRAM Usage / GPU Resources）（Phase 2）
│  ├─ ECS            折れ線（Entities / Archetypes / Chunks / Chunk Memory / Created / Destroyed / Moves）（Phase 2）
│  └─ Jobs           折れ線（Worker Utilization % / Main Job Wait (us) / Jobs）（Phase 3）
└─ Details      選択フレームの詳細をタブで表示（Splitterで高さ変更）
```

- **Overview**：`Frame Time`・`Main Work`・`Render Work`・`GPU Work`（Phase 2）を共通Y軸の折れ線で比較し、8.33ms（120FPS）と16.67ms（60FPS）のガイドラインを描画する。上部に現在FPSと推定最大FPS（`Gpu`有効時は`1000 / max(MainWorkMs, RenderWorkMs, GpuWorkMs)`、未取得時は`MainWorkMs`と`RenderWorkMs`から算出）を表示する。
- **Breakdown**：
  - グラフ単位で展開、折りたたみ、非表示、高さ変更が可能。グラフは振る舞いが同じでデータ（名前・描き方・系列）だけが違うため、継承やインターフェースを使わず、`PROFILER_GRAPHS`という定義の表で表す。`ProfilerWindow`は表と同じ数の表示状態（表示・非表示、高さ、系列の表示マスクなど）の配列だけを持ち、表をループで描く。グラフを足すときは系列の配列と表の1行を足すだけで、ウィンドウのメンバーは増えない。
  - グラフと詳細タブのつながりは、定義の`opensTab`（Breakdownでグラフを選んだときに開く詳細タブ）だけとする。`opensTab`を持たないグラフを選んだときは、表示中のタブを保つ。
  - `Rendering`と`Culling`の折れ線グラフはViewごとに分けず、**全Viewの合計値**を表示する。スケールが違うため、グラフの行は別々にする。
  - 折れ線は系列ごとに独立したスケール（Y軸の数値表記なし、表示範囲内でスケール固定）とし、右側に色付き凡例・実数値・系列ON/OFFチェックボックスを配置する。Live時の凡例数値テキスト更新は200〜250ms間隔でスロットリングする。
- **Details（タブで切替）**：
  - 詳細タブは表にせず、ウィンドウの`DrawDetails`で順に描く。状態を持つCPU（Main Thread / Render Thread）・GPU・ECSの表示はウィンドウのメンバー、状態を持たないRendering（Cullingを含む）・Memoryの表示は自由関数にする。タブごとの組み合わせや状態の型が異なり、呼び出し側で名指しすることになるため、共通の`DrawDetails()`のインターフェースは作らない。
  - `Timeline` / `Hierarchy`（CPU）：`Main Thread` / `Render Thread`の`Timeline`（時間軸バー表示、ズーム・パン、Main＋Render同時表示）または`Hierarchy`（`Name` | `Total ms` | `Self ms` | `Total %` | `Self %` | `Calls` | `Avg ms` | `Max ms` | `Thread`、列ソート対応。Phase 3でWorker行と`Workers`を追加）を描き、続けてRenderingとCullingのテーブルを並べる。
  - Rendering：選択フレームの`m_renderStats`階層テーブル（Camera / Pass別の描画統計）。
  - Culling：選択フレームの`m_renderStats`階層テーブル（Camera / Light / Cascade別のStatic・Dynamic候補数・可視数・カリング数・カリング率）。CullingのVisibleの数がRenderingのInstances・Draw Calls・Trianglesの量を決めるため、ボトルネックを判断しやすいよう**RenderingとCullingは同じタブに並べる**。
  - `GPU`（Phase 2）：ドロップダウンで`Pass Hierarchy`（`Total ms` | `Self ms` | `Total %` | `Self %` | `Calls` | `Avg ms` | `Max ms`）と`GPU Timeline`を切り替える。
  - `Memory`（Phase 2）：RAM / VRAM（Usage / Budget）サマリー＋GPUリソース種別ごとの件数・概算サイズ一覧テーブル。
  - `ECS`（Phase 2）：総数・全体充填率・構造変更イベントサマリー＋Archetype一覧テーブル（`Components` | `Entities` | `Chunks` | `Capacity` | `Fill Rate %` | `Memory`、列ソート対応）。
  - 選択フレームのHierarchyとTimelineの配置は`ProfilerDetailsBuilder`が構築する。計算結果は`Result`構造体にまとめ、`const Result& GetResult() const`で読み取りだけを公開する。外から結果へ書き込む経路は持たない。

### 履歴操作とGameのPause連動

- **履歴長と表示**：Ring Bufferは2000フレーム固定とし、初期表示も既定幅（または全体表示ボタンで2000フレーム全体）で表示する。Live（Play計測中）時は最新フレームを右端にして自動スクロールする。
- **操作**：
  - `ProfilerWindow`独自のPause/Resumeボタンおよびスナップショットコピーは設けない。
  - グラフ（Overview / Breakdown）内をクリックすると、Play中であれば`Editor::RequestAction(EditorState::Pause)`を発行してGameと計測を同時に一時停止し、対象フレームを選択する。再開および1フレーム送りはEditorツールバーのResume・Stepに統一する。
  - Hoverで対象フレームの値を表示する。左右キーで選択フレームを移動する。
  - 非計測中（Pause / Edit中）はマウスホイールでズーム、ドラッグでスクロールする。全グラフのX軸表示範囲・選択フレーム・ホバー位置を同期する。

### `ImDrawList`共通グラフヘルパと描画キャッシュ

`ImDrawList`ベースの共通描画ヘルパ（積み上げ棒・折れ線・ガイドライン・選択線・ホバー判定・ズーム／スクロール操作）を構築し、全グラフで共有する。

- **ピクセル集約（ダウンサンプリング）**：表示フレーム数が描画幅ピクセル数を超える場合、
  - **積み上げ棒**：区間内の合計時間が最大となる実フレーム1本を代表として描画し、クリック時もその代表フレームを選択する（異なるフレームの内訳を混合しない）。
  - **折れ線**：区間内の最小値・最大値を保持して描画する（2000フレーム表示時の細かさは許容する）。
- **2層キャッシュとスキップ**：
  1. **フレーム確定時キャッシュ**：合計値・実処理時間などフレーム単位の固定集計を確定時に計算。
  2. **UIバケットキャッシュ**：表示フレーム範囲・描画幅px・Y軸上限・表示系列マスク・データ世代（GPU後追い反映時の再計算含む）が一致する間はダウンサンプリング済み描画列を再利用する。
  - スクロール領域外のグラフは`ImGui::IsRectVisible`で描画をスキップする。

## Scene / Game Statsオーバーレイとツールバー（Phase 2 / Step 2-D）

`SceneWindow`と`GameWindow`へ簡易Statsオーバーレイを設け、Profilerを開かずに制作中の負荷を確認できるようにする。[Editorの設計](Editor.md) ・ [SceneWindowの設計](Editor/SceneWindow.md)

- **ウィンドウツールバーと画像サイズ計算**：
  - `SceneWindow`および`GameWindow`の`EditorWindow::Begin`に`ImGuiWindowFlags_MenuBar`を追加し、`ImGui::BeginMenuBar()` / `EndMenuBar()`で上端にツールバーを設けて`Stats`トグルボタンを配置する。
  - `BeginMenuBar()`の直後に`ImGui::GetContentRegionAvail()`を呼ぶため、ツールバー高さを差し引いた残余領域のみが映像領域として計算される（`GameWindow`の16:9整数ピクセル算出・中央配置・`ResizeScreen`連携、および`SceneWindow`のカメラ入力矩形`GetCursorScreenPos`基準が自動追従する）。
- **オーバーレイ描画**：
  - `ImGui::Image`描画後の**実際の画像矩形**（レターボックス余白を除く）の右上へ、`ImDrawList`で半透明オーバーレイを描画する。
  - 数値文字列の更新は200〜250ms間隔でスロットリングする。
  - オーバーレイは`ImDrawList`描画（入力非消費）とし、操作はツールバー上のトグルに限定して`SceneWindow`のカメラ操作を妨げない。
- **表示項目**（専用の計測処理は作らず、`Profiler`の`LiveStats`または最新確定フレームを参照する）：
  - **Global**：`FPS`、`Frame Time`、`Main / Render / GPU`、`Estimated FPS`、`RAM`、`VRAM`
  - **View別**（対象`RenderTarget`キーに一致する`RenderStats`とその配下Shadow）：`Draw Calls`、`Batches`、`Instances`、`Triangles`、`Vertices`、`Visible / Culled`、`Shadow Draw Calls`

## Job Systemモジュール（Phase 3）

[JobSystem](JobSystem.md)のジョブ実行を、ワーカーごとの時間軸と2000フレームの推移で確かめられるようにする。表示で答える問いは、並列化が効いているか、ワーカー間で負荷が偏っていないか、Mainがジョブ待ちで止まっていないか、ジョブが細かすぎないか、どのジョブが重いか、の5つとする。ワーカー数や分割粒度による違いはUIの中では比べず、設定を変えて起動したそれぞれの計測を比べる。

記録するデータは、以下の表示に使うものだけに限る。

### 表示

| 場所 | 内容 |
| --- | --- |
| Breakdown `Jobs` | 折れ線で`Worker Utilization %`・`Main Job Wait (us)`・`Jobs`を表示する。凡例は整数で表示するため、待ち時間はマイクロ秒で出す。見出しにワーカー数・物理コア数・論理コア数を出し、グラフ定義の`drawCaption`（凡例の前に描く補足、他のグラフは`nullptr`）で描く。`opensTab`は`Timeline`とし、選んだフレームのTimelineを確かめられるようにする |
| Details Timeline | Main Thread・Render Threadの下に`Worker 1`～`Worker N`の行を足す。Main行には`Job Wait`・`Job HelpWait`のScopeと、`HelpWait`の中で実行したジョブ（子のScope）を表示する |
| Details Hierarchy | Main・Renderと同じ1つの表に、`Workers`（全ワーカーの合算。同じ名前のジョブはワーカーをまたいで集約する）のルートを並べ、`Thread`列で区別する。全スレッドに`Avg ms`・`Max ms`の列を足す。`Workers`の割合の分母は、そのフレームに帰属するジョブの実行時間の合計とする |

- **Timelineの時間範囲**：選んだフレームNの時間範囲を、Main・Renderの開始の早い方から終了の遅い方までとする。ワーカーはこの範囲の中で前後のフレームのジョブも実行するため、Main・Renderと同じく、保持している全フレームの`workers`から表示範囲に重なるジョブを集めて描く。フレームN以外に帰属するジョブは低彩度で描く。
- **Timelineのツールチップ**：ワーカーで実行したジョブには、ジョブ名・実行時間・キュー待機時間・他のワーカーのキューから取ったか（Steal）を出す。Mainが`HelpWait`の中で実行したジョブは通常のScopeとして記録するため、名前と時間だけを出す。
- **`Worker Utilization`**：フレームNに帰属する全ワーカーの`busyMs`の合計 ÷（ワーカー数 × `frameTimeMs`）とする。帰属フレーム単位の近似で、眠っていた時間を記録して時刻で厳密に測ることはしない。前後のフレームのジョブが重なると100%を超え得るため、表示は100%で上限を切る。
- **`Main Job Wait`**：Mainの`Wait`の時間と、`HelpWait`のうちジョブを実行していなかった時間の合計。Renderの待ち時間は表示せず、記録もしない。
- **`Jobs`**：フレームNに帰属して実行されたジョブの数。

### 記録データ

```cpp
enum class ProfileThreadKind : std::uint8_t { Main, Render, Gpu, Worker };

/// @brief ジョブの帰属先。登録したスレッドが記録中だったフレーム
struct ProfileFrameRef
{
    std::uint64_t frameId = 0;                      // 0は記録しない
    ProfileRecordMode mode = ProfileRecordMode::Off;
};

struct WorkerJobInfo                    // Timelineのツールチップ用。ジョブを表す根のScopeと1対1
{
    std::uint16_t scopeIndex;           // WorkerFrameRecord::scopes内の根のScopeの添字
    float queueWaitMs;                  // 実行開始時刻 − 登録時刻
    bool stolen;                        // 他のワーカーのキューから取った
};

struct WorkerFrameRecord                // ワーカー1人がフレームに帰属するジョブを実行した記録
{
    std::vector<ScopeEvent> scopes;     // ジョブが根、ジョブ内のHE_PROFILE_SCOPEが子
    std::vector<WorkerJobInfo> jobs;
    float busyMs = 0.0f;                // 根のScopeの時間の合計
};

struct JobFrameStats
{
    std::uint32_t jobCount = 0;         // フレームに帰属して実行されたジョブの数
    float mainJobWaitMs = 0.0f;
};

// FrameRecordに追加する
std::vector<WorkerFrameRecord> workers;     // 要素数はワーカー数
JobFrameStats jobs;
```

- `ScopeEvent`は変えない。ジョブだけが持つ情報は`WorkerJobInfo`に分け、Main・Renderの記録を大きくしない。
- Scope（`scopes`と、それに対応する`jobs`）は`HESTIA_PROFILE_SCOPES`のときだけ記録する。`busyMs`と`JobFrameStats`は`HESTIA_PROFILER_ENABLED`のときに記録する（既定では`HESTIA_PROFILE_TIMING`と同じ値のため、別のフラグでは分けない）。
- ワーカーの提出済みを表す`FrameValidFlags`は持たない。いつ全部届いたかは判定できないため、届いた分を表示する。

### 記録の流れ

1. **帰属先**：`JobSystem::Add`・`AddBatch`は`Profiler::GetCurrentFrame()`で、登録したスレッドが記録中のフレームを`ProfileFrameRef`として`JobSlot`に保存する。ジョブの中からの登録は、実行中のジョブのフレームを引き継ぐ。記録するのは`FullHistory`のフレームだけとし、`LiveStatsOnly`のフレームでは記録しない。
2. **ワーカーでの実行**：ジョブの実行中は、ワーカーの`ThreadContext`の記録中フレームをジョブの帰属先にする。ジョブの中の`HE_PROFILE_SCOPE`は、ジョブの根のScopeの子として記録される。`HelpWait`の中で入れ子に実行したジョブは、一番外側のジョブのフレームに記録する。`BreakdownScope`はワーカーでは何もしない。ジョブの中からの描画統計の提出（`HE_PROFILE_SUBMIT_CULLING`など）は初版では扱わない。
3. **Mainでの実行**：`HelpWait`の中で実行したジョブは、Mainが記録中のフレームに通常の`ScopeEvent`として記録し、そのフレームの`jobCount`に数える。
4. **待ち時間**：`JobHandle::Wait`は`Job Wait`、`HelpWait`は`Job HelpWait`という名前のScopeで記録する。Mainでは、`Wait`の時間と`HelpWait`でジョブを実行していなかった時間を`ThreadContext`に足し込み、`EndMainFrame`で`JobFrameStats::mainJobWaitMs`へ移す。Scopeから後で計算しないのは、`HESTIA_PROFILE_SCOPES`が無効な構成でもグラフを出すためである。
5. **ワーカーからの提出**：終わったジョブは、ワーカーの`ThreadContext`に帰属先と一緒に溜める。眠る直前は`lock`、溜めたジョブ数が閾値（仮に64）に達したときは`try_lock`で`ProfilerCore`のmutexを取り、取れなければ溜め続ける。`ReadHistory`がUIの描画中にmutexを持つため、実行中のワーカーを止めないよう`try_lock`にする。提出では帰属先の`frameId`ごとに`FindFrame`で記録先を探し、ないもの（上書き・Reset済み）は捨てる。Scopeの親の添字をフレームの配列での位置に付け替えて追記し、`busyMs`・`jobCount`を足して、`scopeRevision`と`revision`を進める。
6. **寿命**：`JobSystem::Initialize`がワーカーの起動前に`Profiler::SetJobSystemInfo`を呼び、以後に予約するフレームの`FrameRecord::workers`の要素数を決める。ワーカーは起動時に`Profiler::BeginWorkerThread`で`ThreadContext`を登録し、眠る直前に必ず`Profiler::FlushWorker(true)`で提出するため、終了時に残る記録はない。`Profiler::Shutdown`は`JobSystem::Finalize`の後に呼ぶ。

| API | 役割 |
| --- | --- |
| `Profiler::SetJobSystemInfo(const JobSystemInfo&)` | ワーカー数とコア数を記録する |
| `Profiler::GetCurrentFrame()` | 呼び出しスレッドが記録中の`FullHistory`のフレームを`ProfileFrameRef`で返す。それ以外は`frameId`が0 |
| `Profiler::BeginWorkerThread(workerIndex)` | ワーカーの`ThreadContext`を登録する |
| `Profiler::FlushWorker(wait)` | 溜めたジョブの記録を提出する。`wait`が`false`なら、ロックが取れなければ溜めたままにする |
| `Profiler::JobScope` | ジョブ1つの実行を記録するRAII |
| `Profiler::JobWaitScope` | `Wait`・`HelpWait`の待ち時間を記録するRAII |
| `ReadHistory::GetJobSystemInfo()` | UIが見出しとTimelineの行数に使う |

## 段階的実装順序

1. **Phase 1（実装済み：Step 1-A〜1-C）**
   - 計測基盤コア、Main/Render Breakdown＆Scope、`RenderStats`集計、`ImDrawList`グラフヘルパ、Overview・4グラフ（Main / Render / Rendering / Culling）・Details・Play/Pause/Step連動
2. **Phase 2：拡張計測とStats表示（Step 2-A〜2-D）**
   - **Step 2-A**：DX12 GPU Timestamp Query基盤、`FrameValidFlags::Gpu`・後追い反映、Overview `GPU Work`対応、GPU Breakdown / GPU Details（Pass Hierarchy / GPU Timeline）
   - **Step 2-B**：OS RAM・DXGI VRAM（`IDXGIAdapter4`保持）・GPUリソース統計収集、Memoryモジュール（Breakdown / Details）
   - **Step 2-C**：ECS構造スナップショット（`Entities` / `Archetypes` / `Chunks` / `Chunk Memory`）＋構造変更イベント（`Created` / `Destroyed` / `Archetype Moves`）、ECSモジュール（Breakdown / Details）
   - **Step 2-D**：`LiveStatsOnly` 3モード対応、`RenderStats::targetKey`追加、`SceneWindow` / `GameWindow`ツールバー新設とStatsオーバーレイ描画

3. **Phase 3：Job Systemモジュール**
   - `ProfileThreadKind::Worker`・`ProfileFrameRef`・`WorkerFrameRecord`・`JobFrameStats`の記録と提出、Breakdown `Jobs`グラフ、TimelineのWorker行、Hierarchyの`Workers`

## 成立条件

- 計測基盤がEditor・ImGuiへ依存せず、`Engine.dll`単一所有のstatic API＋マクロとして動作し、無効構成（Shipping等）で計測コードが引数評価ごと除去されること。
- Main ThreadとRender Threadの計測結果（Breakdown・`ScopeEvent`・`RenderStats`）およびGPU Timestamp結果が`FrameId`で正しく突き合わせられ、2000フレーム履歴上で上書き破損やデータ競合を起こさないこと。
- Overview・Breakdown（Main / Render / GPU / Rendering / Culling / Memory / ECS）・Detailsが2000フレーム表示・クリックによるGameのPause連動・コピーなしの履歴参照・ズーム・スクロールで同期すること。
- GPU TimestampがWARP等の非対応環境でもクラッシュせず安全にフォールバックすること。
- `SceneWindow` / `GameWindow`のStatsトグルにより、Edit中でも2000フレーム履歴を壊さずに`LiveStats`を表示でき、既存の16:9計算・カメラ操作・リサイズが破綻しないこと。
- ビルド（`Editor` / `Development` / `Shipping` x64）および自動テストが通過すること。

## 関連リンク

- [全体設計](../Architecture.md)
- [設計方針](../DesignPrinciples.md)
- [Editorの設計](Editor.md)
- [Edit／Play](EditorPlayMode.md)
- [SceneWindowの設計](Editor/SceneWindow.md)
- [レンダースレッドの設計](Graphics/RenderThread.md)
- [RenderWorldとカリングの設計](Graphics/RenderWorld.md)
- [ECSの設計](ECS.md)
- [Hestia_Configuration.props](../../Props/Hestia_Configuration.props)
- [Engine.cpp](../../Engine/Source/Engine.cpp)
- [Camera.h](../../Engine/Include/Graphics/Camera.h)
- [RenderSubmission.h](../../Engine/Include/Graphics/RenderSubmission.h)
- [DX12Device.h](../../Engine/Include/Graphics/DX12Device.h)
- [DX12Frames.h](../../Engine/Include/Graphics/DX12Frames.h)
- [DX12GpuTimer.h](../../Engine/Include/Graphics/DX12GpuTimer.h)
- [ECSWorld.h](../../Engine/Include/ECS/ECSWorld.h)
- [RenderWorld.cpp](../../Engine/Source/Graphics/RenderWorld.cpp)
- [DX12Backend.cpp](../../Engine/Source/Graphics/DX12Backend.cpp)
