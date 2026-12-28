/*=============================================================================

 File   : ProfilerTypes.h
 Desc   : フレーム計測と描画統計の参照型

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_TYPES_H_
#define _PROFILER_TYPES_H_

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace Hestia
{
    inline constexpr std::size_t HISTORY_SIZE = 2000;                                       // FullHistoryで保持するフレーム数
    inline constexpr auto NO_PARENT_SCOPE = std::numeric_limits<std::uint16_t>::max();      // 親Scopeなし・未記録を表す番兵。Scope数の上限も兼ねる
    inline constexpr auto NO_BREAKDOWN_SECTION = std::numeric_limits<std::uint8_t>::max();  // Breakdown区間外を表す番兵
    inline constexpr auto NO_RENDER_STATS = std::numeric_limits<std::size_t>::max();        // 親項目なし・未記録を表す番兵
    using ProfileClock = std::chrono::steady_clock;

    enum class ProfileRecordMode : std::uint8_t { Off, LiveStatsOnly, FullHistory };
    enum class ProfileThreadKind : std::uint8_t { Main, Render, Gpu, Worker };
    enum class MainBreakdownCategory : std::uint8_t
    {
        FixedUpdate, ECS, Script, EditorUI, FrameEnd, Others, RenderWait, Count
    };
    /// @note 末尾の GPUWait だけを workMs から除く。PassWait はフレームの完成までの経路にあるため workMs に含める
    enum class RenderBreakdownCategory : std::uint8_t
    {
        FrameSetup, OwnPass, Submit, OverlayRender, Others, PassWait, GPUWait, Count
    };
    /// @brief 描画パスの中の段階。全スレッドで処理した時間を合計する
    enum class RenderPassStage : std::uint8_t { Build, Sort, Record, Count };
    using RenderPassTimes = std::array<float, static_cast<std::size_t>(RenderPassStage::Count)>;  // ms
    enum class GpuBreakdownCategory : std::uint8_t
    {
        Shadow, GBuffer, PreLighting, Lighting, ForwardOpaque, Background, ForwardTransparent, PostProcess, UI, Overlay, Others, Count
    };

    enum class FrameValidFlags : std::uint8_t { Main = 1, Render = 2, Complete = 3, Gpu = 4, Memory = 8, Ecs = 16 };
    enum class RenderStatsKind : std::uint8_t { Camera, LightShadow, Pass };

    struct ScopeEvent
    {
        const char* name = "";                          // 非所有。Shutdownまで生存する文字列
        ProfileClock::time_point start{};
        ProfileClock::time_point end{};
        std::uint16_t parentIndex = NO_PARENT_SCOPE;    // 同じフレームのScope配列内の親添字
        std::uint16_t depth = 0;
        std::uint8_t section = NO_BREAKDOWN_SECTION;    // 開始時に計測中だったBreakdown区間
    };

    struct RenderCounters
    {
        std::uint64_t drawCalls = 0;
        std::uint64_t batches = 0;
        std::uint64_t instances = 0;
        std::uint64_t triangles = 0;
        std::uint64_t vertices = 0;

        /// @brief 記録済みの1バッチをインスタンス数込みで加算する
        void AddIndexedDraw(std::uint32_t vertices, std::uint32_t indices, bool triangles, std::uint32_t instances)
        {
            ++drawCalls;
            ++batches;
            this->instances += instances;
            this->vertices += static_cast<std::uint64_t>(vertices) * instances;
            if (triangles)
                this->triangles += static_cast<std::uint64_t>(indices / 3) * instances;
        }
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
        std::string name;                               // LiveStatsOnlyでは空
        RenderStatsKind kind = RenderStatsKind::Pass;
        std::size_t parentIndex = NO_RENDER_STATS;      // 同じフレームの描画統計配列内の親添字
        std::uintptr_t targetKey = 0;                   // 描画先の照合キー。参照先は読まない
        RenderCounters render;                          // 提出確定後は子項目の件数を含む
        CullingCounters culling;
    };

    template<class Category>
    struct ThreadFrameRecord
    {
        ProfileClock::time_point start{};
        ProfileClock::time_point end{};
        std::array<float, static_cast<std::size_t>(Category::Count)> breakdown{};  // ms。Othersは未分類の残り時間
        std::vector<ScopeEvent> scopes;
        float totalMs = 0.0f;
        float workMs = 0.0f;    // totalMsから末尾の待機区間を除いた時間
    };

    struct GpuScopeEvent
    {
        const char* name;
        double startMs;
        double endMs;
        std::uint16_t parentIndex;
        std::uint16_t depth;
        std::uint8_t section;
    };

    struct GpuFrameRecord
    {
        std::array<float, static_cast<std::size_t>(GpuBreakdownCategory::Count)> breakdown{};
        std::vector<GpuScopeEvent> scopes;
        float totalMs = 0.0f;
        float workMs = 0.0f;
    };

    struct MemoryStats
    {
        std::uint64_t ramWorkingSetBytes = 0;
        std::uint64_t ramPrivateBytes = 0;
        std::uint64_t vramUsageBytes = 0;
        std::uint64_t vramBudgetBytes = 0;
        std::uint64_t gpuMeshCount = 0;
        std::uint64_t gpuTextureCount = 0;
        std::uint64_t gpuMaterialCount = 0;
        std::uint64_t psoCount = 0;
        std::uint64_t renderTargetCount = 0;
        std::uint64_t shadowMapCount = 0;
        std::uint64_t uploadBufferBytes = 0;
    };

    struct ArchetypeStats
    {
        const char* label = "";
        std::size_t entityCount = 0;
        std::size_t chunkCount = 0;
        std::size_t chunkCapacity = 0;
        std::size_t chunkByteSize = 0;

        /// @brief Archetypeが確保済みの全Chunkに格納できるEntity数を返す
        std::size_t GetCapacity() const { return chunkCount * chunkCapacity; }

        /// @brief 確保済みの全Chunkに対するEntityの充填率を返す
        double GetFillRate() const
        {
            const auto capacity = GetCapacity();
            return capacity ? 100.0 * entityCount / capacity : 0.0;
        }

        /// @brief 確保済みの全Chunkの容量をバイト単位で返す
        std::size_t GetMemoryBytes() const { return chunkCount * chunkByteSize; }
    };

    struct EcsStats
    {
        std::size_t entityCount = 0;
        std::size_t archetypeCount = 0;
        std::size_t chunkCount = 0;
        std::size_t chunkMemoryBytes = 0;
        std::size_t createdCount = 0;
        std::size_t destroyedCount = 0;
        std::size_t archetypeMoveCount = 0;
        std::vector<ArchetypeStats> archetypes;
    };

    /// @brief ジョブの帰属先。登録したスレッドが記録中だったフレーム
    struct ProfileFrameRef
    {
        std::uint64_t frameId = 0;                      // 0は記録しない
        ProfileRecordMode mode = ProfileRecordMode::Off;
    };

    /// @brief JobSystemの起動時の構成。グラフの見出しとTimelineの行数に使う
    struct JobSystemInfo
    {
        std::uint32_t workerCount = 0;
        std::uint32_t physicalCores = 0;
        std::uint32_t logicalCores = 0;
    };

    /// @brief ワーカーで実行したジョブのツールチップ用の情報。ジョブを表す根のScopeと1対1
    struct WorkerJobInfo
    {
        std::uint16_t scopeIndex = 0;   // WorkerFrameRecord::scopes内の根のScopeの添字
        float queueWaitMs = 0.0f;       // 実行開始時刻 − 登録時刻
        bool stolen = false;            // 他のワーカーのキューから取った
    };

    /// @brief ワーカー1人が、フレームに帰属するジョブを実行した記録
    struct WorkerFrameRecord
    {
        std::vector<ScopeEvent> scopes; // ジョブが根、ジョブ内のScopeが子
        std::vector<WorkerJobInfo> jobs;
        float busyMs = 0.0f;            // 根のScopeの時間の合計
    };

    /// @brief フレームに帰属するジョブの集計
    struct JobFrameStats
    {
        std::uint32_t jobCount = 0;     // フレームに帰属して実行されたジョブの数。Mainで実行したものはMainのフレームに数える
        float mainJobWaitMs = 0.0f;     // MainのWaitの時間と、HelpWaitでジョブを実行していなかった時間の合計
    };

    struct LiveStats
    {
        std::uint64_t frameId = 0;
        ProfileRecordMode mode = ProfileRecordMode::Off;
        float frameTimeMs = 0.0f;
        float mainWorkMs = 0.0f;
        float renderWorkMs = 0.0f;
        std::optional<float> gpuWorkMs;
        std::optional<MemoryStats> memory;
        RenderCounters render;
        CullingCounters culling;
        std::uint64_t shadowDrawCalls = 0;
        bool hasView = false;
    };

    struct FrameRecord
    {
        std::uint64_t frameId = 0;      // 0は未使用スロット
        std::uint8_t validFlags = 0;    // 提出済み項目を表すFrameValidFlagsのビット和
        float frameTimeMs = 0.0f;       // 次のAppフレームで確定する開始間隔
        ThreadFrameRecord<MainBreakdownCategory> main;
        ThreadFrameRecord<RenderBreakdownCategory> render;
        RenderPassTimes renderPasses{};             // 描画パスの段階ごとの時間。ワーカーで処理した分を含む
        GpuFrameRecord gpu;
        MemoryStats memory;
        EcsStats ecs;
        std::vector<RenderStats> renderStats;
        RenderCounters renderTotal;
        CullingCounters cullingTotal;
        std::vector<WorkerFrameRecord> workers;     // 要素数はワーカー数。ワーカーは提出済みのビットを持たず、届いた分を追記する
        JobFrameStats jobs;

        /// @brief MainとRenderが提出済みか返す
        bool IsComplete() const { return Has(FrameValidFlags::Complete); }

        /// @brief GPUが提出済みか返す
        bool HasGpu() const { return Has(FrameValidFlags::Gpu); }

        /// @brief 指定した有効ビットがすべて揃っているか返す
        bool Has(FrameValidFlags flags) const
        {
            const auto mask = static_cast<std::uint8_t>(flags);
            return (validFlags & mask) == mask;
        }
    };
}

#endif // _PROFILER_TYPES_H_
