/*=============================================================================

 File   : LightingWindow.h
 Desc   : .litshの一覧と値の編集パネル

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LIGHTING_WINDOW_H_
#define _LIGHTING_WINDOW_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "Asset/PropertyValues.h"
#include "Editor/Panel/EditorWindow.h"

namespace Hestia
{
    class EditorCommandHistory;

    /// @brief 登録済みの .litsh を一覧し、モデル全体に効く値を編集する
    class LightingWindow final : public EditorWindow
    {
    public:
        LightingWindow() : EditorWindow(EditorWindowKind::Lighting, "Lighting") {}

        void Draw(EditorCommandHistory& commands, bool editing);

    private:
        std::uint8_t m_selected = 1;                                // 選んだモデルの番号
        std::optional<PropertyValues> m_before;      // 編集を始める前の値。編集中だけ持つ
    };
}

#endif // _LIGHTING_WINDOW_H_
