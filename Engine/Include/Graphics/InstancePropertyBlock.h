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
#include <vector>

#include "API/MaterialPropertyValue.h"

namespace Hestia
{
    /// @brief Shader 非依存の識別子と個体別の数値
    struct InstancePropertyOverride
    {
        MaterialPropertyID id;
        MaterialPropertyValue value;
    };

    /// @brief 上書きがある Entity だけに数値を格納する
    class InstancePropertyBlock
    {
    public:
        /// @brief ID の数値を登録・置換する。未対応の Texture を渡すと false
        bool SetProperty(MaterialPropertyID id, const MaterialPropertyValue& value);

        /// @brief ID の上書きを解除する。存在しなければ false
        bool Remove(MaterialPropertyID id);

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
