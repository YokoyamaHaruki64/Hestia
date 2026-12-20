/*=============================================================================

 File   : InspectorLayout.h
 Desc   : Inspector の項目と描画順を保持する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_LAYOUT_H_
#define _INSPECTOR_LAYOUT_H_

#include <cstddef>
#include <memory>
#include <vector>
#include "API/EntityHandle.h"
#include "Editor/InspectorUI.h"

namespace Hestia
{
    class EditorCommandHistory;
    class InspectorBuilder;

    /// @brief Inspector に表示する一項目
    class IInspectorItem
    {
    public:
        virtual ~IInspectorItem() = default;
        /// @brief 現在の Entity を対象に表示し、変更された値の編集を予約する
        virtual InspectorEditState DrawUI(EntityHandle entity, EditorCommandHistory& commands) = 0;

        /// @brief 各項目のドラッグを同じ Editor 履歴内で区別する番号を発行する。Script と Material の欄も使う
        static std::size_t NextDragId() noexcept;

    private:
        friend class InspectorBuilder;
        virtual bool IsReady() const noexcept { return true; }
    };

    /// @brief 一つの Inspector セクション内の項目とコンテキストを所有する
    class InspectorLayout
    {
    public:
        InspectorLayout() = default;
        InspectorLayout(InspectorLayout&&) noexcept = default;
        InspectorLayout& operator=(InspectorLayout&&) noexcept = default;

        /// @brief 選択 Entity に対して Builder の宣言順で項目を描画する
        void DrawUI(EntityHandle entity, EditorCommandHistory& commands);

        /// @brief 表示する項目があるか確認する
        bool IsEmpty() const noexcept { return m_items.empty(); }

    private:
        friend class InspectorBuilder;
        std::vector<std::unique_ptr<IInspectorItem>> m_items;
    };
}

#endif // _INSPECTOR_LAYOUT_H_
