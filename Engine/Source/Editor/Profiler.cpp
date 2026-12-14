/*=============================================================================

 File   : Profiler.cpp
 Desc   : Editor の 2 スレッド CPU 計測状態とフレーム履歴を保持する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler.h"

#include <algorithm>
#include <deque>
#include <unordered_map>

#include "Graphics/OverlayHook.h"

namespace Hestia
{
    namespace
    {
        struct PendingFrame
        {
            Profiler::Frame m_frame{};
            bool m_hasFrameTime = false;
            bool m_hasRenderTimings = false;
        };

        void ApplyRenderTimings(Profiler::Frame& frame, const RenderTimings& timings)
        {
            frame.m_milliseconds[static_cast<std::size_t>(Profiler::Section::DrawCPU)] = timings.m_drawCpuMs;
            frame.m_milliseconds[static_cast<std::size_t>(Profiler::Section::OverlayRender)] = timings.m_overlayRenderMs;
            frame.m_milliseconds[static_cast<std::size_t>(Profiler::Section::GPUWait)] = timings.m_gpuWaitMs;
        }
    }

    struct Profiler::State
    {
        std::array<Frame, HISTORY_SIZE> m_history{};
        Frame m_recording;
        std::deque<PendingFrame> m_pending;
        std::unordered_map<std::uint64_t, RenderTimings> m_earlyTimings;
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

    std::uint64_t Profiler::GetCurrentFrameNumber()
    {
        return s_state.m_frameNumber + 1;
    }

    void Profiler::AddSectionMilliseconds(Section section, float milliseconds)
    {
        if (milliseconds > 0.0f)
            s_state.m_recording.m_milliseconds[static_cast<std::size_t>(section)] += milliseconds;
    }

    void Profiler::SubmitRenderTimings(const RenderTimings& timings)
    {
        if (timings.m_frameNumber == 0)
            return;

        for (auto& pending : s_state.m_pending)
        {
            if (pending.m_frame.m_number == timings.m_frameNumber)
            {
                ApplyRenderTimings(pending.m_frame, timings);
                pending.m_hasRenderTimings = true;
                FlushReadyFrames();
                return;
            }
        }

        // CompleteFrame 前に到着した同フレーム計測値は確定時まで一時保持する
        s_state.m_earlyTimings[timings.m_frameNumber] = timings;
    }

    void Profiler::PublishPreviousFrame(float frameTimeSeconds)
    {
        for (auto& pending : s_state.m_pending)
        {
            if (!pending.m_hasFrameTime)
            {
                pending.m_frame.m_frameTimeMilliseconds = frameTimeSeconds * 1000.0f;
                pending.m_hasFrameTime = true;
                break;
            }
        }
        FlushReadyFrames();
    }

    void Profiler::CompleteFrame()
    {
        // 確定済みのメイン計測へフレーム番号を付与し、次の固定更新に向けて加算先を空にする
        s_state.m_recording.m_number = ++s_state.m_frameNumber;
        PendingFrame entry{ s_state.m_recording, false, false };
        s_state.m_recording = {};

        const auto early = s_state.m_earlyTimings.find(entry.m_frame.m_number);
        if (early != s_state.m_earlyTimings.end())
        {
            ApplyRenderTimings(entry.m_frame, early->second);
            entry.m_hasRenderTimings = true;
            s_state.m_earlyTimings.erase(early);
        }

        s_state.m_pending.push_back(entry);
        FlushReadyFrames();
    }

    void Profiler::FlushReadyFrames()
    {
        constexpr std::size_t maxPendingFrames = 16;
        while (!s_state.m_pending.empty())
        {
            const auto& front = s_state.m_pending.front();
            const bool ready = front.m_hasFrameTime && front.m_hasRenderTimings;
            const bool overflow = s_state.m_pending.size() > maxPendingFrames && front.m_hasFrameTime;
            if (!ready && !overflow)
                break;

            s_state.m_history[s_state.m_nextFrame] = front.m_frame;
            s_state.m_nextFrame = (s_state.m_nextFrame + 1) % HISTORY_SIZE;
            s_state.m_count = std::min(s_state.m_count + 1, HISTORY_SIZE);
            s_state.m_pending.pop_front();
        }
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
