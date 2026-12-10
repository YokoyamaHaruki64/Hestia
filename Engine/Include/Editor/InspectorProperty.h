/*=============================================================================

 File   : InspectorProperty.h
 Desc   : 型付きの Inspector 項目と値編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_PROPERTY_H_
#define _INSPECTOR_PROPERTY_H_

#include <memory>
#include <string>
#include <utility>
#include "Editor/Command/SetComponentPropertyCmd.h"
#include "Editor/InspectorLayout.h"

namespace Hestia
{
    template<class T>
    class InspectorPropertyBuilder;

    namespace InspectorDetail
    {
        constexpr bool IsReadOnly(InspectorItemFlags flags) noexcept
        {
            return (std::to_underlying(flags) & std::to_underlying(InspectorItemFlags::ReadOnly)) != 0;
        }
    }

    /// @brief 列から解決した型付きの値を描画し、値の変更を共通履歴に渡す
    template<class T>
    class Property final : public IInspectorItem
    {
    public:
        /// @brief 表示名と任意のメンバー解決関数を保持する
        Property(std::string name, T* (*resolveMember)(EntityHandle))
            : m_name(std::move(name)), m_access{ resolveMember }
        {
        }

        /// @brief 現在値のコピーを描画し、編集された値をコマンドに積む
        InspectorEditState DrawUI(EntityHandle entity, EditorCommandHistory& commands) override
        {
            // メンバーの参照はここで解決し、描画関数にはコピーだけを渡す
            auto value = m_access.Read(entity);
            if (!value)
                return {};

            // 描画に必要なほかの値は、現在の Entity からコンテキストへ取り込む
            if (m_updateContext)
                m_updateContext(entity, m_ctx.get());
            const auto edit = m_draw(m_name.c_str(), *value, m_ctx.get(), m_flags);

            // 同じ Entity を連続して描画したときだけドラッグの履歴番号を引き継ぐ
            const int frame = ImGui::GetFrameCount();
            const bool continuing = m_dragId != 0 && m_dragEntity == entity && m_drawFrame + 1 == frame;
            const auto dragId = continuing ? m_dragId : edit.m_active ? NextDragId() : 0;
            m_dragId = edit.m_active ? dragId : 0;
            m_dragEntity = entity;
            m_drawFrame = frame;
            if (edit.m_changed && !InspectorDetail::IsReadOnly(m_flags))
                commands.EnqueueSceneEdit(std::make_unique<SetComponentPropertyCmd<T>>(entity, m_access, std::move(*value)),
                    dragId, m_name);
            return edit;
        }

    private:
        friend class InspectorPropertyBuilder<T>;

        bool IsReady() const noexcept override
        {
            return m_draw && (m_access.m_resolveMember || m_access.m_getter) &&
                (m_access.m_resolveMember || m_access.m_setter || InspectorDetail::IsReadOnly(m_flags));
        }

        std::string m_name;
        InspectorDetail::PropertyAccess<T> m_access;
        DrawUIFn<T> m_draw = nullptr;
        std::unique_ptr<void, void (*)(void*)> m_ctx{ nullptr, nullptr };
        void (*m_updateContext)(EntityHandle, void*) = nullptr;
        InspectorItemFlags m_flags = InspectorItemFlags::None;
        EntityHandle m_dragEntity;
        std::size_t m_dragId = 0;
        int m_drawFrame = -1;
    };
}

#endif // _INSPECTOR_PROPERTY_H_
