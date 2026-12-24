/*=============================================================================

 File   : LightingShaderLoader.cpp
 Desc   : .litsh を読み込み、光の計算の Asset を作る。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetTraits.h"
#include "Asset/LightingShader.h"
#include "Asset/ShaderLoading.h"
#include "Graphics/ShaderCompiler.h"
#include "Log/Logger.h"

namespace Hestia
{
    std::unique_ptr<LightingShader> AssetTraits<LightingShader>::Load(const AssetSource& source)
    {
        std::string error;
        const auto fail = [&]
        {
            Logger::Error("LightingShader [" + source.path + "]: " + error);
            return nullptr;
        };

        // 書けるのは Properties と、3 つの計算の HLSL だけ。どの計算も省略できる
        ShaderFile file;
        std::filesystem::path path;
        if (!LoadShaderFile(source.path, "LightingShader", path, file, error) ||
            !CheckShaderEntries(file.root, { "direct", "indirect_diffuse", "indirect_specular" }, error))
            return fail();
        if (!file.root.settings.empty() || !file.passes.empty() || !file.textures.empty() || !file.instanceStructName.empty())
            error = "LightingShader accepts only Properties and one HLSL block";
        else if (file.root.name == "None" || file.root.name.find_first_of(" /\\") != std::string::npos)
            error = "LightingShader name must be one word other than None";
        auto layout = PropertyLayout::Create(std::move(file.properties));
        if (!layout)
            error = "invalid Properties";
        if (!error.empty())
            return fail();

        // 書かれた関数だけを差し替え、残りは Lighting.hlsl が標準の計算を選ぶ
        auto shader = std::make_unique<LightingShader>();
        shader->name = file.root.name;
        shader->sourceFolder = path.parent_path();
        shader->forwardSource = layout->GenerateHlsl(SHADING_MODEL_PROPERTIES) + "#include \"Shaders/PBR.hlsl\"\n" + file.root.hlsl + "\n";
        constexpr std::pair<std::string_view, std::string_view> ENTRIES[] = { { "direct", "HESTIA_DIRECT" },
            { "indirect_diffuse", "HESTIA_INDIRECT_DIFFUSE" }, { "indirect_specular", "HESTIA_INDIRECT_SPECULAR" } };
        for (const auto& [stage, macro] : ENTRIES)
        {
            if (const auto function = file.root.FindEntry(stage); !function.empty())
                shader->forwardSource += "#define " + std::string(macro) + " " + function + "\n";
        }
        shader->forwardSource += "#include \"Shaders/Lighting.hlsl\"\n";

        // GBuffer の画素を計算する CS を作る
        CompiledShader compiled;
        const auto hlsl = shader->forwardSource + "#include \"Shaders/LightingPass.hlsl\"\n";
        if (!CompileShader({ path, hlsl, "HestiaLightingMain", L"cs_6_6", { source.builtinRoot } }, compiled, error) ||
            !layout->Merge(*compiled.reflection.Get(), SHADING_MODEL_PROPERTIES, error))
            return fail();
        shader->computeShader = std::move(compiled.bytecode);
        shader->layout = std::move(*layout);
        return shader;
    }

    void AssetTraits<LightingShader>::OnRegistered(AssetHandle<LightingShader> handle, LightingShader& shader)
    {
        shader.handle = handle;
    }
}
