/*=============================================================================

 File   : EditorState.h
 Desc   : Editor の再生状態と、App フレーム一回分の Step を表す。

=============================================================================*/

#ifndef _EDITOR_STATE_H_
#define _EDITOR_STATE_H_

#include <variant>

namespace Hestia
{
    /// @brief Engine が確定した Editor の動作状態。
    enum class EditorState { Edit, Play, Pause };
    /// @brief 状態の切り替えと別に受け付ける Editor の操作。
    enum class EditorAction { Compile, Step };
    using EditorRequest = std::variant<EditorState, EditorAction>;

    /// @brief Pause 中の Step を次の App フレームの終わりまで保持する。
    class EditorFrameStep
    {
    public:
        void Request() noexcept { m_requested = true; }
        void FinishFrame() noexcept { m_requested = false; }
        bool ShouldUpdate(EditorState state) const noexcept
        {
            return state == EditorState::Play || (state == EditorState::Pause && m_requested);
        }

    private:
        bool m_requested = false;
    };
}

#endif // _EDITOR_STATE_H_
