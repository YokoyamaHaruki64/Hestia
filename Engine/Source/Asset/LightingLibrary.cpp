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
#include "Asset/Material.h"
#include "Asset/MaterialPropertySerialization.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"
#include "Serialize/YamlFile.h"
#include "Utility/Include/RapidYamlIO.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#include <algorithm>

namespace Hestia
{
    void LightingLibrary::Initialize(const std::filesystem::path& settingsPath)
    {
        s_entries.clear();
        s_settingsPath = settingsPath;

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
            if (s_entries.size() == UINT8_MAX)
                Logger::Fatal("The number of LightingShaders exceeds 255.");

            shader->id = static_cast<std::uint8_t>(s_entries.size() + 1);
            s_entries.push_back({ shader });
        }
        if (s_entries.empty() || s_entries.front().shader->name != DEFAULT_LIT_NAME)
            Logger::Fatal("Could not load the built-in LightingShader 'DefaultLit'. See the log for details.");

        // 保存した値を重ねてから、CS と一緒にレンダー側へ渡す
        LoadOverrides();
        for (const auto& entry : s_entries)
            GraphicsSystem::SyncShadingModel(*entry.shader, entry.values.Pack(entry.shader->layout));
    }

    void LightingLibrary::Finalize()
    {
        s_entries.clear();
        s_settingsPath.clear();
    }

    const LightingShader* LightingLibrary::Find(std::string_view name)
    {
        const auto found = std::ranges::find_if(s_entries, [name](const Entry& entry) { return entry.shader->name == name; });
        return found != s_entries.end() ? found->shader : nullptr;
    }

    void LightingLibrary::SetValues(const LightingShader& shader, PropertyValues values)
    {
        auto& entry = s_entries[shader.id - 1];
        entry.values = std::move(values);
        GraphicsSystem::SyncShadingModel(shader, entry.values.Pack(shader.layout));
    }

    void LightingLibrary::LoadOverrides()
    {
        // ファイルがないのは、まだ何も変えていないプロジェクトの正常な状態
        std::error_code status;
        if (s_settingsPath.empty() || !std::filesystem::exists(s_settingsPath, status))
            return;

        std::string error;
        const auto tree = YamlReader::Read(s_settingsPath, error);
        if (!tree)
        {
            Logger::Error("Could not read the lighting settings: " + error);
            return;
        }

        const auto root = tree->crootref();
        const auto models = root.is_map() ? root.find_child("shadingModels") : ryml::ConstNodeRef{};
        if (!models.readable() || !models.is_seq())
            return;
        for (const auto model : models.children())
        {
            // 今はない .litsh の値は、ログに残して読み飛ばす
            const auto shaderNode = model.is_map() ? model.find_child("shader") : ryml::ConstNodeRef{};
            const auto saved = shaderNode.readable() ? ReadYamlValue(shaderNode) : std::nullopt;
            const auto* guid = saved ? std::get_if<AssetGuid>(&saved->value) : nullptr;
            const auto entry = std::ranges::find_if(s_entries, [guid](const Entry& candidate)
            {
                return guid && AssetSystem::GetReference(candidate.shader->handle) == *guid;
            });
            if (entry == s_entries.end())
            {
                Logger::Error("The lighting settings refer to a LightingShader that is not loaded");
                continue;
            }

            const auto properties = model.find_child("properties");
            const auto stored = properties.readable() ? ReadYamlValue(properties) : std::nullopt;
            const auto* fields = stored ? std::get_if<SerializedValue::Map>(&stored->value) : nullptr;
            std::vector<std::string> failed;
            if (fields)
                entry->values.Load(*fields, entry->shader->layout, failed);
            for (const auto& name : failed)
                Logger::Error("Ignored the lighting setting '" + name + "' of '" + entry->shader->name + "'");
        }
    }

    bool LightingLibrary::Save()
    {
        ryml::Tree tree;
        auto root = tree.rootref();
        root |= ryml::MAP;
        auto models = root["shadingModels"];
        models |= ryml::SEQ;
        for (const auto& entry : s_entries)
        {
            if (entry.values.GetItems().empty())
                continue;

            auto model = models.append_child();
            model |= ryml::MAP;
            WriteYamlValue(model["shader"], { AssetSystem::GetReference(entry.shader->handle) });
            std::vector<std::string> failed;
            WriteYamlValue(model["properties"], { entry.values.Save(failed) });
            for (const auto& name : failed)
                Logger::Error("Could not save the lighting setting '" + name + "' of '" + entry.shader->name + "'");
        }

        std::error_code status;
        std::filesystem::create_directories(s_settingsPath.parent_path(), status);
        if (WinFileSystem::WriteFile(s_settingsPath, true, WriteYaml, &tree))
            return true;
        Logger::Error("Could not save the lighting settings: " + PathToUtf8(s_settingsPath));
        return false;
    }
}
