/*=============================================================================

 File   : IProfilerModule.h
 Desc   : Breakdownモジュールの表示とDetailsの接続を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _I_PROFILER_MODULE_H_
#define _I_PROFILER_MODULE_H_

#include "Editor/Profiler/ProfilerGraphHelper.h"

namespace Hestia
{
    /// @brief Breakdownのグラフと表示設定を保持する
    class IProfilerModule
    {
    public:
        virtual ~IProfilerModule() = default;

        /// @brief モジュールのヘッダ・凡例・グラフを描画する
        /// @param legendFrame 凡例に表示する確定フレーム。選択がない場合はnullptr
        /// @return グラフのクリックで履歴フレームを選択した場合はtrue
        bool Draw(const Profiler::ReadHistory& history, ProfilerViewState& view, int index,
            const FrameRecord* legendFrame);

        const char* GetName() const { return m_name; }
        bool IsVisible() const { return m_visible; }
        void SetVisible(bool visible) { m_visible = visible; }

    protected:
        IProfilerModule(const char* name, ProfilerGraphStyle style, std::span<const ProfilerSeries> series);

    private:
        const char* m_name;
        ProfilerGraphStyle m_style;
        std::span<const ProfilerSeries> m_series;
        ProfilerGraphHelper m_graph;
        std::uint32_t m_visibleMask;
        float m_height = 90.0f;
        bool m_visible = true;
    };
}

#endif // _I_PROFILER_MODULE_H_
