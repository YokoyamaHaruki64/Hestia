/*=============================================================================

 File   : ScriptRef.h
 Desc   : Script の移動に追従する参照を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_SCRIPT_REF_H_
#define _GAME_CORE_SCRIPT_REF_H_

#include <cstdlib>
#include <memory>

namespace HestiaGame
{
    namespace Detail
    {
        template<class T>
        class ScriptStorage;

        // ScriptState と ScriptRef が共有し、Storage 内の移動と削除予約を反映する参照先
        template<class T>
        struct ScriptReference
        {
            T* script;  // 削除予約後は null
        };
    }

    /// @brief Storage 内の移動に追従し、Script の削除予約で無効になる参照。
    /// @note 生成した GameRuntime と同じスレッドで保持・操作する。
    template<class T>
    class ScriptRef
    {
    public:
        ScriptRef() noexcept = default;

        /// @brief Script を現在参照できるか返す。
        explicit operator bool() const noexcept { return Get() != nullptr; }

        /// @brief 現在の Script 本体を借用する。
        /// @pre 参照が有効である。無効な場合は処理を停止する。
        /// @return 次の Storage 構造変更まで利用できるポインタ。
        T* operator->() const noexcept
        {
            T* script = Get();
            if (script == nullptr)
                std::abort();
            return script;
        }

    private:
        friend class Detail::ScriptStorage<T>;

        // ScriptStorage が ScriptState と共有する参照先から生成する
        explicit ScriptRef(std::shared_ptr<Detail::ScriptReference<T>> reference) noexcept
            : m_reference(std::move(reference))
        {
        }

        // 現在の Script 本体を返す。空の参照や削除予約後は null
        T* Get() const noexcept { return m_reference != nullptr ? m_reference->script : nullptr; }

        std::shared_ptr<Detail::ScriptReference<T>> m_reference;  // ScriptState と共有し、Storage 側の移動・削除を反映する
    };
}

#endif // _GAME_CORE_SCRIPT_REF_H_
