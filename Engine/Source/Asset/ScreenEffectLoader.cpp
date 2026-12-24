/*=============================================================================

 File   : ScreenEffectLoader.cpp
 Desc   : .scrsh を読み込み、画面効果の Asset を作る。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetTraits.h"
#include "Asset/ScreenEffect.h"
#include "Asset/ShaderLoading.h"
#include "Graphics/ComputePass.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/ShaderCompiler.h"
#include "Log/Logger.h"

#include <algorithm>
#include <unordered_map>

namespace Hestia
{
    namespace
    {
        // Input と Output の名前を番号に変える。形式は CS が書ける型でなければならない
        bool ReadPass(const ShaderBlock& block, ScreenEffectPass& pass, std::string& error)
        {
            pass.name = block.name;
            const auto fail = [&](std::size_t line, std::string_view reason)
            {
                error = FormatShaderError(line, reason);
                return false;
            };

            for (const auto& setting : block.settings)
            {
                // 読む名前は、後で読み込む .scrsh が宣言するかもしれないので、ここでは確かめない
                if (setting.key == "Input")
                {
                    for (const auto& name : setting.values)
                        pass.inputs.push_back(TextureCatalog::Find(name));
                    continue;
                }
                if (setting.key != "Output")
                    return fail(setting.line, "a screen Pass accepts only Input and Output, not '" + setting.key + "'");

                for (const auto& name : setting.values)
                {
                    const auto id = TextureCatalog::Find(name);
                    const auto& desc = TextureCatalog::Get(id);
                    if (desc.uav == DXGI_FORMAT_UNKNOWN)
                        return fail(setting.line, "texture '" + name + "' cannot be written");
                    if (std::ranges::contains(pass.outputs, id))
                        return fail(setting.line, "Output lists '" + name + "' twice");
                    if (!pass.outputs.empty() && desc.divisor != TextureCatalog::Get(pass.outputs.front()).divisor)
                        return fail(setting.line, "Output textures must have the same size");
                    pass.outputs.push_back(id);
                }
                if (pass.outputs.size() > ComputePass::MAX_OUTPUTS)
                    return fail(setting.line, "a Pass can write up to 8 textures");
            }

            if (pass.outputs.empty())
                return fail(block.line, "Pass requires Output");
            if (block.FindEntry("screen").empty())
                return fail(block.line, "Pass requires '#pragma screen'");
            return CheckShaderEntries(block, { "screen" }, error);
        }

        // 利用者の関数を画素ごとに呼び、結果を書き込む CS の入口を作る
        std::string GenerateEntry(const ScreenEffectPass& pass, const std::string& function)
        {
            const auto isUint = [](DXGI_FORMAT format) { return format == DXGI_FORMAT_R16_UINT; };

            // 引数は uv、Input の順。出力が 2 つ以上なら out が続く。数が合わなければ HLSL のエラーになる
            std::string call = function + "(uv";
            for (const auto id : pass.inputs)
            {
                call += std::string(", GetResource<") + (isUint(TextureCatalog::Get(id).srv) ? "Texture2D<uint>" : "Texture2D") +
                    " >(GetScreenTextureIndex(" + std::to_string(id) + "))";
            }

            std::string outputs;
            std::string values;
            std::string stores;
            for (std::size_t index = 0; index < pass.outputs.size(); ++index)
            {
                const auto id = pass.outputs[index];
                const auto& desc = TextureCatalog::Get(id);
                const auto number = std::to_string(index);
                const auto value = "value" + number;
                const std::string type = isUint(desc.uav) ? "uint" : "float4";
                outputs += "    RWTexture2D<" + type + "> output" + number + " = ResourceDescriptorHeap[hestiaOutputs[" +
                    std::to_string(index / 4) + "][" + std::to_string(index % 4) + "]];\n";
                values += "    " + type + " " + value + ";\n";
                if (pass.outputs.size() > 1)
                    call += ", " + value;

                // CS は sRGB 形式へ書けないので、変換した値を書く。FinalColor は画面へ出すので、アルファも 1 にする
                const auto stored = desc.srv != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? value : "float4(LinearToSRGB(saturate(" + value +
                    ".rgb)), " + (id == ViewTextureId::FinalColor ? "1.0f" : value + ".a") + ")";
                stores += "    output" + number + "[id.xy] = " + stored + ";\n";
            }
            return "\ncbuffer DrawConstants : register(b5) { uint4 hestiaOutputs[2]; };\n"
                "[numthreads(8, 8, 1)]\nvoid _HestiaScreenMain(uint3 id : SV_DispatchThreadID)\n{\n" + outputs +
                "    uint2 size;\n    output0.GetDimensions(size.x, size.y);\n"
                "    if (any(id.xy >= size))\n        return;\n"
                "    const float2 uv = (id.xy + 0.5f) / size;\n" + values +
                "    " + (pass.outputs.size() == 1 ? "value0 = " : "") + call + ");\n" + stores + "}\n";
        }
    }

    std::unique_ptr<ScreenEffect> AssetTraits<ScreenEffect>::Load(const AssetSource& source)
    {
        std::string error;
        const auto fail = [&]
        {
            Logger::Error("ScreenEffect [" + source.path + "]: " + error);
            return nullptr;
        };

        ShaderFile file;
        std::filesystem::path path;
        if (!LoadShaderFile(source.path, "ScreenEffectShader", path, file, error) || !CheckShaderEntries(file.root, {}, error))
            return fail();
        auto layout = PropertyLayout::Create(std::move(file.properties));
        if (!layout)
            error = "invalid Properties";
        else if (!file.root.settings.empty() || !file.instanceStructName.empty())
            error = "ScreenEffectShader accepts only Properties, Textures, shared HLSL and Pass";
        else if (file.passes.empty())
            error = "ScreenEffectShader requires at least one Pass";
        if (!error.empty())
            return fail();

        // Script は名前で効果を指すので、同じ名前の別のファイルは後から読んだ方を使わない
        static std::unordered_map<std::string, AssetGuid> s_names;
        const auto [entry, added] = s_names.try_emplace(file.root.name, source.info.guid);
        if (!added && entry->second != source.info.guid)
        {
            error = "the name '" + file.root.name + "' is already used by another .scrsh";
            return fail();
        }

        // テクスチャの名前は全体で共有する。Pass の Output が使うので先に宣言する
        for (const auto& texture : file.textures)
        {
            if (!TextureCatalog::Declare(texture.name, texture.divisor, texture.format, source.path, error))
            {
                error = FormatShaderError(texture.line, error);
                return fail();
            }
        }

        auto effect = std::make_unique<ScreenEffect>();
        effect->name = file.root.name;
        const auto shared = layout->GenerateHlsl(MATERIAL_PROPERTIES) + "#include \"Shaders/Screen.hlsl\"\n" + file.root.hlsl + "\n";
        for (const auto& block : file.passes)
        {
            auto& pass = effect->passes.emplace_back();
            if (!ReadPass(block, pass, error))
                return fail();

            CompiledShader compiled;
            const auto hlsl = shared + block.hlsl + GenerateEntry(pass, block.FindEntry("screen"));
            if (!CompileShader({ path, hlsl, "_HestiaScreenMain", L"cs_6_6", { source.builtinRoot } }, compiled, error) ||
                !layout->Merge(*compiled.reflection.Get(), MATERIAL_PROPERTIES, error))
            {
                error = "Pass '" + block.name + "': " + error;
                return fail();
            }
            pass.computeShader = std::move(compiled.bytecode);
        }
        effect->layout = std::move(*layout);
        return effect;
    }

    void AssetTraits<ScreenEffect>::OnRegistered(AssetHandle<ScreenEffect> handle, ScreenEffect& effect)
    {
        effect.handle = handle;
        GraphicsSystem::RegisterScreenEffect(effect);
    }
}
