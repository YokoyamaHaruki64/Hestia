/*=============================================================================

 File   : InspectorProperty.h
 Desc   : 型付きの Inspector 項目と値編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_PROPERTY_H_
#define _INSPECTOR_PROPERTY_H_

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "ECS/ECSSystem.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/InspectorLayout.h"

namespace Hestia
{
    template<class T>
    class InspectorPropertyBuilder;

    namespace InspectorDetail
    {
        template<class T>
        bool EqualValue(const T& lhs, const T& rhs)
        {
            return lhs == rhs;
        }

        inline bool EqualValue(const Vector2& lhs, const Vector2& rhs)
        {
            return lhs.x == rhs.x && lhs.y == rhs.y;
        }

        inline bool EqualValue(const Vector3& lhs, const Vector3& rhs)
        {
            return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
        }

        inline bool EqualValue(const Vector4& lhs, const Vector4& rhs)
        {
            return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
        }

        inline bool EqualValue(const Color& lhs, const Color& rhs)
        {
            return lhs.r == rhs.r && lhs.g == rhs.g && lhs.b == rhs.b && lhs.a == rhs.a;
        }

        inline bool EqualValue(const Quaternion& lhs, const Quaternion& rhs)
        {
            // 回転の符号違いと、Local Setter の正規化による丸めを吸収する
            const float dot = lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z + lhs.w * rhs.w;
            const float sign = dot < 0.0f ? -1.0f : 1.0f;
            constexpr float tolerance = 1.0e-6f;
            return std::abs(lhs.x - sign * rhs.x) <= tolerance &&
                std::abs(lhs.y - sign * rhs.y) <= tolerance &&
                std::abs(lhs.z - sign * rhs.z) <= tolerance &&
                std::abs(lhs.w - sign * rhs.w) <= tolerance;
        }

        template<class T>
        bool EqualValue(const std::vector<T>& lhs, const std::vector<T>& rhs)
        {
            return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                [](const T& a, const T& b) { return EqualValue(a, b); });
        }

        constexpr bool IsReadOnly(InspectorItemFlags flags) noexcept
        {
            return (std::to_underlying(flags) & std::to_underlying(InspectorItemFlags::ReadOnly)) != 0;
        }

        template<class T>
        struct PropertyAccess
        {
            T* (*m_resolveMember)(EntityHandle) = nullptr;
            T (*m_getter)(EntityHandle) = nullptr;
            bool (*m_setter)(EntityHandle, const T&) = nullptr;

            bool operator==(const PropertyAccess&) const noexcept = default;

            // Getterを優先し、ない場合はMemberを解決してコピーする。Memberがない場合はstd::nulloptを返す
            std::optional<T> Read(EntityHandle entity) const
            {
                if (m_getter)
                    return m_getter(entity);

                const T* member = m_resolveMember ? m_resolveMember(entity) : nullptr;

                if (member)
                    return *member;

                return std::nullopt;
            }

            // Setterを優先し、ない場合はMemberを解決して代入する。Memberがない場合はfalseを返す
            bool Write(EntityHandle entity, const T& value) const
            {
                if (m_setter)
                    return m_setter(entity, value);

                if (auto* member = m_resolveMember ? m_resolveMember(entity) : nullptr)
                {
                    *member = value;
                    return true;
                }
                return false;
            }
        };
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

            const auto edit = m_draw(m_name.c_str(), *value, m_ctx.get(), m_flags);

            // 同じ Entity を連続して描画したときだけドラッグの履歴番号を引き継ぐ
            const int frame = ImGui::GetFrameCount();
            const bool continuing = m_dragId != 0 && m_dragEntity == entity && m_drawFrame + 1 == frame;
            const auto dragId = continuing ? m_dragId : edit.m_active ? NextDragId() : 0;
            m_dragId = edit.m_active ? dragId : 0;
            m_dragEntity = entity;
            m_drawFrame = frame;
            if (edit.m_changed && !InspectorDetail::IsReadOnly(m_flags))
                commands.EnqueueSceneEdit(std::make_unique<EditCommand>(entity, m_access, std::move(*value)),
                    dragId, m_name);
            return edit;
        }

    private:
        friend class InspectorPropertyBuilder<T>;

        class EditCommand final : public IEditorCommand
        {
        public:
            EditCommand(EntityHandle entity, InspectorDetail::PropertyAccess<T> access, T value)
                : m_entity(entity), m_access(access), m_after(std::move(value))
            {
            }

            EditorCommandResult Execute() override { return Apply(*m_after, nullptr, m_after, &m_before); }
            EditorCommandResult Undo() override { return Apply(*m_before, &*m_after, m_before); }
            EditorCommandResult Redo() override { return Apply(*m_after, &*m_before, m_after); }

            EditorCommandResult Continue(const EditCommand& next)
            {
                if (m_entity != next.m_entity || m_access != next.m_access)
                    return EditorCommandResult::Rejected;
                return Apply(*next.m_after, &*m_after, m_after);
            }

            bool HasChange() const { return !InspectorDetail::EqualValue(*m_before, *m_after); }

        private:
            bool ResolveEntities(const EditorCommandHistory& history) override
            {
                return history.ResolveEntity(m_entity);
            }

            EditorCommandResult Apply(const T& value, const T* expected, std::optional<T>& result,
                std::optional<T>* initial = nullptr)
            {
                // 現在の対象を解決し、別の変更が入った値は履歴で上書きしない
                if (ECSSystem::GetLiveEntitySlot(m_entity) == nullptr)
                    return EditorCommandResult::Expired;

                auto before = m_access.Read(m_entity);
                if (!before || (expected && !InspectorDetail::EqualValue(*before, *expected)))
                    return EditorCommandResult::Expired;
                if (InspectorDetail::EqualValue(*before, value))
                    return EditorCommandResult::NoChange;
                if (!m_access.Write(m_entity, value))
                    return EditorCommandResult::Rejected;

                // Setter の変換や構成変更を経た値を読み直し、適用された実値を保持する
                if (ECSSystem::GetLiveEntitySlot(m_entity) == nullptr)
                    return EditorCommandResult::Expired;
                auto after = m_access.Read(m_entity);
                if (!after)
                    return EditorCommandResult::Expired;
                if (InspectorDetail::EqualValue(*before, *after))
                    return EditorCommandResult::NoChange;
                if (initial)
                    *initial = std::move(before);
                result = std::move(after);
                return EditorCommandResult::Applied;
            }

            EntityHandle m_entity;
            InspectorDetail::PropertyAccess<T> m_access;
            std::optional<T> m_before;
            std::optional<T> m_after;
        };

        bool IsReady() const noexcept override
        {
            return m_draw && (m_access.m_resolveMember || m_access.m_getter) &&
                (m_access.m_resolveMember || m_access.m_setter || InspectorDetail::IsReadOnly(m_flags));
        }

        std::string m_name;
        InspectorDetail::PropertyAccess<T> m_access;
        DrawUIFn<T> m_draw = nullptr;
        std::unique_ptr<void, void (*)(void*)> m_ctx{ nullptr, nullptr };
        InspectorItemFlags m_flags = InspectorItemFlags::None;
        EntityHandle m_dragEntity;
        std::size_t m_dragId = 0;
        int m_drawFrame = -1;
    };
}

#endif // _INSPECTOR_PROPERTY_H_
