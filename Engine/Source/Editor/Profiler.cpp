/*=============================================================================

 File   : Profiler.cpp
 Desc   : Editor の CPU 計測状態とフレーム履歴を保持する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler.h"

#include <algorithm>

namespace Hestia
{
    struct Profiler::State
    {
        std::array<Frame, HISTORY_SIZE> m_history{};
        Frame m_recording;
        Frame m_completed;
        std::size_t m_nextFrame = 0;
        std::size_t m_count = 0;
        std::uint64_t m_frameNumber = 0;
    };

    // Editor のメインスレッドでのみ読み書きする
    Profiler::State Profiler::s_state;

    Profiler::Scope::Scope(Section section)
        : m_section(section), m_start(Clock::now())
    {
    }

    Profiler::Scope::~Scope()
    {
        // 固定更新など、同一フレーム内の同じ区間は加算する
        s_state.m_recording.m_milliseconds[static_cast<std::size_t>(m_section)] +=
            std::chrono::duration<float, std::milli>(Clock::now() - m_start).count();
    }

    Profiler::Scope Profiler::Measure(Section section)
    {
        return Scope(section);
    }

    void Profiler::Reset()
    {
        s_state = {};
    }

    void Profiler::PublishPreviousFrame(float frameTimeSeconds)
    {
        auto& frame = s_state.m_completed;
        if (frame.m_number == 0)
            return;

        // 次の呼び出しで分かった FrameTime を、描画を終えたフレームの記録と揃える
        frame.m_frameTimeMilliseconds = frameTimeSeconds * 1000.0f;
        s_state.m_history[s_state.m_nextFrame] = frame;
        s_state.m_nextFrame = (s_state.m_nextFrame + 1) % HISTORY_SIZE;
        s_state.m_count = std::min(s_state.m_count + 1, HISTORY_SIZE);
        frame = {};
    }

    void Profiler::CompleteFrame()
    {
        // 確定済みの計測を保持し、次の固定更新に向けて加算先を空にする
        s_state.m_recording.m_number = ++s_state.m_frameNumber;
        s_state.m_completed = s_state.m_recording;
        s_state.m_recording = {};
    }

    std::size_t Profiler::GetFrameCount()
    {
        return s_state.m_count;
    }

    const Profiler::Frame& Profiler::GetFrame(std::size_t index)
    {
        // 公開済みの最古フレームから順に参照する
        return s_state.m_history[(s_state.m_nextFrame + HISTORY_SIZE - s_state.m_count + index) % HISTORY_SIZE];
    }
}
