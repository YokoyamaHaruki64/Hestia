/*=============================================================================

 File   : Profiler.h
 Desc   : Editor の 2 スレッド CPU 計測区間とフレーム履歴を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_H_
#define _PROFILER_H_

#include <array>
#include <cstddef>
#include <cstdint>

#if HESTIA_EDITOR
#include <chrono>
#endif

namespace Hestia
{
    struct RenderTimings;

    /// @brief Editor のメイン・レンダー 2 スレッド計測とフレーム履歴を管理する
    class Profiler
    {
    public:
        enum class Section
        {
            FixedUpdate,
            ECS,
            Script,
            EditorUI,
            RenderWait,
            FrameEnd,
            DrawCPU,
            OverlayRender,
            GPUWait,
            Count
        };
        static constexpr auto SECTION_COUNT = static_cast<std::size_t>(Section::Count);
        static constexpr std::size_t HISTORY_SIZE = 240;

        struct Frame
        {
            std::uint64_t m_number = 0;
            float m_frameTimeMilliseconds = 0.0f;
            std::array<float, SECTION_COUNT> m_milliseconds{};
        };

        Profiler() = delete;
#if HESTIA_EDITOR
    private:
        struct State;
        class Scope
        {
            using Clock = std::chrono::steady_clock;

        public:
            explicit Scope(Section section);

            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

            ~Scope();

        private:
            Section m_section;
            Clock::time_point m_start;
        };
        static State s_state;
        static void FlushReadyFrames();

    public:
        /// @brief 現在のスコープの経過時間を指定区間に加算する
        [[nodiscard]] static Scope Measure(Section section);

        /// @brief 計測履歴とフレーム番号を初期化する
        static void Reset();

        /// @brief 現在計測中のフレームに割り当てられる番号を取得する
        static std::uint64_t GetCurrentFrameNumber();

        /// @brief メインスレッド側で明示した経過時間を現在フレームの指定区間へ加算する
        static void AddSectionMilliseconds(Section section, float milliseconds);

        /// @brief レンダースレッドが完了した 1 フレーム分の計測値を合流させる
        static void SubmitRenderTimings(const RenderTimings& timings);

        /// @brief App の FrameTime が確定したところで、保留中の最古フレームへ対にして公開する
        static void PublishPreviousFrame(float frameTimeSeconds);

        /// @brief 固定更新からフレーム末尾までのメイン側区間を確定し、保留キューへ積む
        static void CompleteFrame();

        static std::size_t GetFrameCount();

        /// @pre index は GetFrameCount() 未満
        /// @return 次回の履歴更新または Reset まで参照できる確定済みフレーム
        static const Frame& GetFrame(std::size_t index);
#endif
    };
}

#if HESTIA_EDITOR
#define HESTIA_PROFILE_JOIN_IMPL(a, b) a##b
#define HESTIA_PROFILE_JOIN(a, b) HESTIA_PROFILE_JOIN_IMPL(a, b)
#define HESTIA_PROFILE_SCOPE(section) \
    const auto HESTIA_PROFILE_JOIN(hestiaProfileScope, __LINE__) = ::Hestia::Profiler::Measure(section)
#else
#define HESTIA_PROFILE_SCOPE(section)
#endif

#endif // _PROFILER_H_
