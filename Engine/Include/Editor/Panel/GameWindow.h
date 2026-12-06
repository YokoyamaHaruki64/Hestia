/*=============================================================================

 File   : GameWindow.h
 Desc   : SceneColor を表示して次に使う 16:9 の描画サイズを保持する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_WINDOW_H_
#define _GAME_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include <cstdint>
#include "Utility/Include/Math/Vector2.h"

namespace Hestia
{
    /// @brief SceneColor を表示して次に使う 16:9 の描画サイズを保持する
    class GameWindow : public EditorWindow
    {
    public:
        GameWindow() : EditorWindow(EditorWindowKind::Game, "Game") {}
        void Draw(std::uint64_t textureId);
        Vector2 GetScreenSize() const { return m_screenSize; }
        unsigned int GetViewportId() const { return m_viewportId; }

    private:
        Vector2 m_screenSize{ 1600.0f, 900.0f };
        unsigned int m_viewportId = 0;
    };
}

#endif // _GAME_WINDOW_H_
