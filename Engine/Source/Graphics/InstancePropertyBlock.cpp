/*=============================================================================

 File   : InstancePropertyBlock.cpp
 Desc   : インスタンス単位の上書き値を追加・解除する。

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/InstancePropertyBlock.h"

#include <algorithm>

namespace Hestia
{
    bool InstancePropertyBlock::SetProperty(MaterialPropertyID id, const MaterialPropertyValue& value)
    {
        // 上書き値に Texture を保持しない契約を入口で守る
        if (std::holds_alternative<AssetHandle<Texture>>(value))
            return false;

        const auto found = std::ranges::find(m_overrides, id, &InstancePropertyOverride::m_id);
        if (found == m_overrides.end())
            m_overrides.push_back({ id, value });
        else
            found->m_value = value;
        return true;
    }

    bool InstancePropertyBlock::Remove(MaterialPropertyID id)
    {
        const auto found = std::ranges::find(m_overrides, id, &InstancePropertyOverride::m_id);
        if (found == m_overrides.end())
            return false;

        m_overrides.erase(found);
        return true;
    }
}
