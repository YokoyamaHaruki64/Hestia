/*=============================================================================

 File   : LightingLibrary.cpp
 Desc   : 起動時に読んだ.litshと、その設定値の一覧

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/LightingLibrary.h"

#include "Asset/AssetSystem.h"
#include "Asset/PropertyValues.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"

#include <algorithm>

namespace Hestia
{
    void LightingLibrary::Initialize()
    {
        s_shaders.clear();

        // 番号が実行のたびに変わらないようパスの順に並べ、DefaultLit だけを先頭に置く
        std::vector<const AssetInfo*> sources;
        for (const auto& [guid, info] : AssetSystem::GetActiveDatabase()->GetEntries())
        {
            if (info.type == AssetType::LightingShader)
                sources.push_back(&info);
        }
        constexpr std::string_view DEFAULT_LIT_PATH = "Shaders/LightingShaders/DefaultLit.litsh";
        std::ranges::sort(sources, {}, [DEFAULT_LIT_PATH](const AssetInfo* info)
        {
            return std::pair(info->path != DEFAULT_LIT_PATH, std::string_view(info->path));
        });

        for (const auto* info : sources)
        {
            auto* shader = AssetSystem::Get(AssetSystem::Load<LightingShader>(info->guid));
            if (!shader)
                continue;
            if (Find(shader->name))
            {
                Logger::Error("LightingShader [" + info->path + "]: the name '" + shader->name +
                    "' is already used by another .litsh");
                continue;
            }
            if (s_shaders.size() == UINT8_MAX)
                Logger::Fatal("The number of LightingShaders exceeds 255.");

            shader->id = static_cast<std::uint8_t>(s_shaders.size() + 1);
            s_shaders.push_back(shader);
        }
        if (s_shaders.empty() || s_shaders.front()->name != DEFAULT_LIT_NAME)
            Logger::Fatal("Could not load the built-in LightingShader 'DefaultLit'. See the log for details.");

        // CS と既定の値をレンダー側へ渡す
        for (const auto* shader : s_shaders)
            GraphicsSystem::SyncShadingModel(*shader, PropertyValues{}.Pack(shader->layout));
    }

    void LightingLibrary::Finalize()
    {
        s_shaders.clear();
    }

    const LightingShader* LightingLibrary::Find(std::string_view name)
    {
        const auto found = std::ranges::find(s_shaders, name, &LightingShader::name);
        return found != s_shaders.end() ? *found : nullptr;
    }
}
