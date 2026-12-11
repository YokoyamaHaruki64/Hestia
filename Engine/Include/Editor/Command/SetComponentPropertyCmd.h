/*=============================================================================

 File   : SetComponentPropertyCmd.h
 Desc   : Component の型付き編集と履歴を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/11
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SET_COMPONENT_PROPERTY_CMD_H_
#define _SET_COMPONENT_PROPERTY_CMD_H_

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include "ECS/ECSSystem.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Utility/Include/Color.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{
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

        template<auto Member>
        struct MemberBinding;

        template<class Component, class T, T Component::*Member>
        struct MemberBinding<Member>
        {
            using Value = T;

            static T* Resolve(EntityHandle entity) noexcept
            {
                auto* component = ECSSystem::GetComponent<Component>(entity);
                return component ? &(component->*Member) : nullptr;
            }
        };
    }

    /// @brief Entity の現在の値を解決し、編集を Undo／Redo できる形で適用する
    template<class T>
    class SetComponentPropertyCmd final : public IEditorCommand
    {
    public:
        SetComponentPropertyCmd(EntityHandle entity, InspectorDetail::PropertyAccess<T> access, T value)
            : m_entity(entity), m_access(access), m_after(std::move(value))
        {
        }

        EditorCommandResult Execute() override { return Apply(*m_after, nullptr, m_after, &m_before); }
        EditorCommandResult Undo() override { return Apply(*m_before, &*m_after, m_before); }
        EditorCommandResult Redo() override { return Apply(*m_after, &*m_before, m_after); }

        EditorCommandResult Continue(const SetComponentPropertyCmd& next)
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

    /// @brief Component のメンバーを Handle から解決する編集コマンドを作る
    template<auto Member>
    auto MakeComponentPropertyEdit(EntityHandle entity, typename InspectorDetail::MemberBinding<Member>::Value value)
    {
        using Binding = InspectorDetail::MemberBinding<Member>;
        using T = typename Binding::Value;
        return std::make_unique<SetComponentPropertyCmd<T>>(entity,
            InspectorDetail::PropertyAccess<T>{ &Binding::Resolve }, std::move(value));
    }
}

#endif // _SET_COMPONENT_PROPERTY_CMD_H_
