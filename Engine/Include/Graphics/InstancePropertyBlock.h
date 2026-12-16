/*=============================================================================

 File   : InstancePropertyBlock.h
 Desc   : Shader 非依存のインスタンス単位の上書き値を保持する。

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSTANCE_PROPERTY_BLOCK_H_
#define _INSTANCE_PROPERTY_BLOCK_H_

#include <span>
#include <string_view>
#include <vector>

#include "API/MaterialPropertyValue.h"
#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    /// @brief Shader 非依存の識別子と個体別の数値
    struct InstancePropertyOverride
    {
        MaterialPropertyID m_id;
        MaterialPropertyValue m_value;
    };

    /// @brief 上書きがある Entity だけに数値を格納する
    class InstancePropertyBlock
    {
    public:
        /// @brief ID の数値を登録・置換する。未対応の Texture を渡すと false
        bool SetProperty(MaterialPropertyID id, const MaterialPropertyValue& value);

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetBool(MaterialPropertyID id, bool value) { return SetProperty(id, value); }
        bool SetBool(std::string_view name, bool value) { return SetBool(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetInt(MaterialPropertyID id, int32_t value) { return SetProperty(id, value); }
        bool SetInt(std::string_view name, int32_t value) { return SetInt(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetFloat(MaterialPropertyID id, float value) { return SetProperty(id, value); }
        bool SetFloat(std::string_view name, float value) { return SetFloat(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetVector2(MaterialPropertyID id, const Vector2& value) { return SetProperty(id, value); }
        bool SetVector2(std::string_view name, const Vector2& value) { return SetVector2(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetVector3(MaterialPropertyID id, const Vector3& value) { return SetProperty(id, value); }
        bool SetVector3(std::string_view name, const Vector3& value) { return SetVector3(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetVector4(MaterialPropertyID id, const Vector4& value) { return SetProperty(id, value); }
        bool SetVector4(std::string_view name, const Vector4& value) { return SetVector4(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetColor(MaterialPropertyID id, const Color& value) { return SetProperty(id, value); }
        bool SetColor(std::string_view name, const Color& value) { return SetColor(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetMatrix3x3(MaterialPropertyID id, const Matrix3x3& value) { return SetProperty(id, value); }
        bool SetMatrix3x3(std::string_view name, const Matrix3x3& value) { return SetMatrix3x3(StringToHash(name), value); }

        /// @brief 指定した ID または名前の上書き値を登録・置換する
        bool SetMatrix4x4(MaterialPropertyID id, const Matrix4x4& value) { return SetProperty(id, value); }
        bool SetMatrix4x4(std::string_view name, const Matrix4x4& value) { return SetMatrix4x4(StringToHash(name), value); }

        /// @brief ID の上書きを解除する。存在しなければ false
        bool Remove(MaterialPropertyID id);
        bool Remove(std::string_view name) { return Remove(StringToHash(name)); }

        /// @brief 全項目を解除する
        void Clear() { m_overrides.clear(); }
        bool IsEmpty() const { return m_overrides.empty(); }
        /// @brief 次にこのブロックを編集するまで上書き列を借用する
        std::span<const InstancePropertyOverride> GetOverrides() const { return m_overrides; }

    private:
        std::vector<InstancePropertyOverride> m_overrides;
    };
}

#endif // _INSTANCE_PROPERTY_BLOCK_H_
