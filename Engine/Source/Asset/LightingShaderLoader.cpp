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

#include <format>

namespace Hestia
{
    namespace
    {
        // Forward が取り込む本文と、GBuffer の画素を計算する CS を作る。3 つの計算はどれも省略できる
        std::unique_ptr<LightingShader> CompileLightingShader(const AssetSource& source, const std::filesystem::path& path,
            ShaderFile& file, std::string& error)
        {
            if (!file.root.settings.empty() || !file.passes.empty() || !file.textures.empty() || !file.instanceStructName.empty())
                error = "LightingShader accepts only Properties and one HLSL block";
            else if (file.root.name == "None" || file.root.name.find_first_of(" /\\") != std::string::npos)
                error = "LightingShader name must be one word other than None";
            if (!error.empty() || !CheckShaderEntries(file.root, { "direct", "indirect_diffuse", "indirect_specular" }, error))
                return nullptr;

            // 書かれた関数だけを差し替え、残りは Lighting.hlsl が標準の計算を選ぶ
            auto shader = std::make_unique<LightingShader>();
            shader->name = file.root.name;
            shader->layout = PropertyLayout(std::move(file.properties));
            shader->sourceFolder = path.parent_path();
            auto& hlsl = shader->forwardSource;
            hlsl = shader->layout.GenerateHlsl(SHADING_MODEL_PROPERTIES) + "#include \"Shaders/PBR.hlsl\"\n" + file.root.hlsl + "\n";
            constexpr std::pair<std::string_view, std::string_view> ENTRIES[] = { { "direct", "HESTIA_DIRECT" },
                { "indirect_diffuse", "HESTIA_INDIRECT_DIFFUSE" }, { "indirect_specular", "HESTIA_INDIRECT_SPECULAR" } };
            for (const auto& [stage, macro] : ENTRIES)
            {
                if (const auto function = file.root.FindEntry(stage); !function.empty())
                    hlsl += std::format("#define {} {}\n", macro, function);
            }
            hlsl += "#include \"Shaders/Lighting.hlsl\"\n";

            CompiledShader compiled;
            if (!CompileShader({ path, hlsl + "#include \"Shaders/LightingPass.hlsl\"\n", "HestiaLightingMain", L"cs_6_6",
                    { source.builtinRoot } }, compiled, error) ||
                !shader->layout.Merge(*compiled.reflection.Get(), SHADING_MODEL_PROPERTIES, error))
                return nullptr;
            shader->computeShader = std::move(compiled.bytecode);
            return shader;
        }
    }

    std::unique_ptr<LightingShader> AssetTraits<LightingShader>::Load(const AssetSource& source)
    {
        return LoadShader(source, "LightingShader", CompileLightingShader);
    }
}
