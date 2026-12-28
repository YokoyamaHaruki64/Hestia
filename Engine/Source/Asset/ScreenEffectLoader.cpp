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

#include <algorithm>
#include <format>
#include <unordered_map>

namespace Hestia
{
    namespace
    {
        // Input と Output の名前を番号に変え、CS で書ける組み合わせか確かめる
        bool ReadPass(const ShaderBlock& block, ScreenEffectPass& pass, std::string& error)
        {
            // 満たさなかった条件のうち、最初の 1 つだけを誤りとして残す
            const auto require = [&](bool condition, std::string_view reason)
            {
                if (!condition && error.empty())
                    error = FormatShaderError(block.line, reason);
            };

            pass.name = block.name;
            for (const auto& setting : block.settings)
            {
                require(setting.key == "Input" || setting.key == "Output",
                    "a screen Pass accepts only Input and Output, not '" + setting.key + "'");
                for (const auto& name : setting.values)
                    (setting.key == "Input" ? pass.inputs : pass.outputs).push_back(TextureCatalog::Find(name));
            }

            // Input の名前は、後で読み込む .scrsh が宣言するかもしれないので、ここでは確かめない
            require(!pass.outputs.empty(), "Pass requires Output");
            require(pass.outputs.size() <= ComputePass::MAX_OUTPUTS, "a Pass can write up to 8 textures");
            for (const auto id : pass.outputs)
            {
                const auto& desc = TextureCatalog::Get(id);
                require(desc.uav != DXGI_FORMAT_UNKNOWN, "texture '" + desc.name + "' cannot be written");
                require(std::ranges::count(pass.outputs, id) == 1, "Output lists '" + desc.name + "' twice");
                require(desc.divisor == TextureCatalog::Get(pass.outputs.front()).divisor, "Output textures must have the same size");
            }
            require(!block.FindEntry("screen").empty(), "Pass requires '#pragma screen'");
            return error.empty() && CheckShaderEntries(block, { "screen" }, error);
        }

        // 利用者の関数を画素ごとに呼び、結果を書き込む CS の入口を作る
        std::string GenerateEntry(const ScreenEffectPass& pass, const std::string& function)
        {
            const auto getType = [](DXGI_FORMAT format) { return format == DXGI_FORMAT_R16_UINT ? "uint" : "float4"; };

            // 引数は uv、Input の順。出力が 2 つ以上なら out が続く。数が合わなければ HLSL のエラーになる
            std::string arguments = "uv";
            for (const auto id : pass.inputs)
                arguments += std::format(", GetResource<Texture2D<{}> >(GetScreenTextureIndex({}))", getType(TextureCatalog::Get(id).srv), id);

            std::string outputs;
            std::string stores;
            for (std::size_t index = 0; index < pass.outputs.size(); ++index)
            {
                const auto id = pass.outputs[index];
                const auto& desc = TextureCatalog::Get(id);
                const auto value = "value" + std::to_string(index);
                outputs += std::format("    {0} {1};\n    RWTexture2D<{0}> output{2} = ResourceDescriptorHeap[hestiaOutputs[{3}][{4}]];\n",
                    getType(desc.uav), value, index, index / 4, index % 4);
                if (pass.outputs.size() > 1)
                    arguments += ", " + value;

                // CS は sRGB 形式へ書けないので、変換した値を書く。FinalColor は画面へ出すので、アルファも 1 にする
                const auto alpha = id == ViewTextureId::FinalColor ? "1.0f" : value + ".a";
                stores += std::format("    output{}[id.xy] = {};\n", index, desc.srv != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? value :
                    std::format("float4(LinearToSRGB(saturate({}.rgb)), {})", value, alpha));
            }
            return std::format(R"(
cbuffer DrawConstants : register(b5) {{ uint4 hestiaOutputs[2]; }};
[numthreads(8, 8, 1)]
void _HestiaScreenMain(uint3 id : SV_DispatchThreadID)
{{
{}    uint2 size;
    output0.GetDimensions(size.x, size.y);
    if (any(id.xy >= size))
        return;
    const float2 uv = (id.xy + 0.5f) / size;
    {}{}({});
{}}}
)", outputs, pass.outputs.size() == 1 ? "value0 = " : "", function, arguments, stores);
        }

        // 全 Pass をコンパイルし、使う Property の配置をまとめる
        std::unique_ptr<ScreenEffect> CompileScreenEffect(const AssetSource& source, const std::filesystem::path& path,
            ShaderFile& file, std::string& error)
        {
            // Script は名前で効果を指すので、同じ名前の別のファイルは後から読んだ方を使わない
            static std::unordered_map<std::string, AssetGuid> s_names;
            if (!file.root.settings.empty() || !file.instanceStructName.empty())
                error = "ScreenEffectShader accepts only Properties, Textures, shared HLSL and Pass";
            else if (file.passes.empty())
                error = "ScreenEffectShader requires at least one Pass";
            else if (s_names.try_emplace(file.root.name, source.info.guid).first->second != source.info.guid)
                error = "the name '" + file.root.name + "' is already used by another .scrsh";
            if (!error.empty() || !CheckShaderEntries(file.root, {}, error))
                return nullptr;

            // テクスチャの名前は全体で共有する。Pass の Output が使うので先に宣言する
            for (const auto& texture : file.textures)
            {
                if (!TextureCatalog::Declare(texture.name, texture.divisor, texture.format, source.path, error))
                {
                    error = FormatShaderError(texture.line, error);
                    return nullptr;
                }
            }

            auto effect = std::make_unique<ScreenEffect>();
            effect->name = file.root.name;
            effect->layout = PropertyLayout(std::move(file.properties));
            const auto shared = effect->layout.GenerateHlsl(MATERIAL_PROPERTIES) + "#include \"Shaders/Screen.hlsl\"\n" + file.root.hlsl + "\n";
            for (const auto& block : file.passes)
            {
                auto& pass = effect->passes.emplace_back();
                CompiledShader compiled;
                if (!ReadPass(block, pass, error) ||
                    !CompileShader({ path, shared + block.hlsl + GenerateEntry(pass, block.FindEntry("screen")), "_HestiaScreenMain",
                        L"cs_6_6", { source.builtinRoot } }, compiled, error) ||
                    !effect->layout.Merge(*compiled.reflection.Get(), MATERIAL_PROPERTIES, error))
                {
                    error = "Pass '" + block.name + "': " + error;
                    return nullptr;
                }
                pass.computeShader = std::move(compiled.bytecode);
            }
            return effect;
        }
    }

    std::unique_ptr<ScreenEffect> AssetTraits<ScreenEffect>::Load(const AssetSource& source)
    {
        return LoadShader(source, "ScreenEffectShader", CompileScreenEffect);
    }

    void AssetTraits<ScreenEffect>::OnRegistered(AssetHandle<ScreenEffect>, ScreenEffect& effect)
    {
        GraphicsSystem::RegisterScreenEffect(effect);
    }
}
