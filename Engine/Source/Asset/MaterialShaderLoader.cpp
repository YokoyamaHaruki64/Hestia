/*=============================================================================

 File   : MaterialShaderLoader.cpp
 Desc   : .matsh を読み込み、MaterialShader の Asset を作る。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetTraits.h"
#include "Asset/LightingLibrary.h"
#include "Asset/Material.h"
#include "Asset/ShaderLoading.h"
#include "Graphics/DX12Support.h"
#include "Graphics/ShaderCompiler.h"
#include "Utility/Include/StringUtils.h"

#include <algorithm>
#include <format>
#include <map>

namespace Hestia
{
    namespace
    {
        // コンパイルする Pass 1 つ分の、設定と HLSL
        struct PassSource
        {
            MaterialShaderPass pass;
            std::string shadingModel;                   // 書かれていなければ空
            const LightingShader* lighting = nullptr;   // Forward で光を計算するときだけ使う
            std::string vertexEntry;
            std::string pixelEntry;                     // GBuffer では #pragma surface の関数。ShadowCaster は空でもよい
            std::string hlsl;
        };

        // VS から PS へ渡すエンジンの値。生成する入口と Common.hlsl の関数が読み書きする
        constexpr std::string_view VARYINGS = R"(struct _HestiaVaryings
{
    nointerpolation uint instanceID : HESTIA_INSTANCE_ID;
#ifdef HESTIA_MOTION_VECTOR
    float4 currentClip : HESTIA_CURRENT_CLIP;
    float4 previousClip : HESTIA_PREVIOUS_CLIP;
#endif
};
static _HestiaVaryings __hestia;
#define __hestia_instanceID __hestia.instanceID
)";

        template<class T>
        using Choices = std::map<std::string_view, T>;

        const Choices<RenderQueue> RENDER_QUEUES = {
            { "Background", RenderQueue::Background }, { "Geometry", RenderQueue::Geometry },
            { "AlphaTest", RenderQueue::AlphaTest }, { "Transparent", RenderQueue::Transparent },
            { "Overlay", RenderQueue::Overlay } };
        const Choices<bool> ON_OFF = { { "On", true }, { "Off", false } };

        // value が choices にあれば、対応する値を out へ書く
        template<class T>
        bool SetChoice(T& out, std::string_view value, const Choices<T>& choices)
        {
            const auto found = choices.find(value);
            if (found == choices.end())
                return false;
            out = found->second;
            return true;
        }

        // 2500 や Transparent+10 を番号にする
        bool SetRenderQueue(std::uint16_t& out, std::string_view value)
        {
            // 名前で始まるなら、後ろに残った差分だけを読む
            auto base = RenderQueue{};
            const auto sign = std::min(value.find_first_of("+-", 1), value.size());
            if (SetChoice(base, value.substr(0, sign), RENDER_QUEUES))
                value.remove_prefix(sign);

            int offset = 0;
            if (!value.empty() && !ParseNumber(value.substr(value.front() == '+' ? 1 : 0), offset))
                return false;
            const int queue = static_cast<int>(base) + offset;
            if (queue < 0 || queue > static_cast<int>(RenderQueue::Max))
                return false;
            out = static_cast<std::uint16_t>(queue);
            return true;
        }

        // 1 つの設定を反映する。名前か値を知らなければ false
        bool ApplySetting(std::string_view key, std::string_view value, PassSource& source)
        {
            auto& info = source.pass.info;
            auto& pipeline = source.pass.pipeline;
            auto& depth = pipeline.depthStencil;
            if (key == "RenderType")
                return SetChoice(info.renderType, value, { { "GBuffer", RenderType::GBuffer }, { "Forward", RenderType::Forward },
                    { "ShadowCaster", RenderType::ShadowCaster }, { "UI", RenderType::UI } });
            if (key == "RenderQueue")
                return SetRenderQueue(info.renderQueue, value);
            if (key == "SSRReceive")
                return SetChoice(info.receivesSSR, value, ON_OFF);
            if (key == "Fill")
                return SetChoice(pipeline.rasterizer.fill, value, { { "Solid", FillMode::Solid }, { "Wireframe", FillMode::Wireframe } });
            if (key == "Cull")
                return SetChoice(pipeline.rasterizer.cull, value,
                    { { "None", CullMode::None }, { "Front", CullMode::Front }, { "Back", CullMode::Back } });
            if (key == "Blend")
                return SetChoice(pipeline.blend, value,
                    { { "None", BlendMode::None }, { "Alpha", BlendMode::Alpha }, { "Additive", BlendMode::Additive } });
            if (key == "Topology")
                return SetChoice(pipeline.topology, value, { { "Triangle", PrimitiveTopologyType::Triangle },
                    { "Line", PrimitiveTopologyType::Line }, { "Point", PrimitiveTopologyType::Point } });
            if (key == "ZWrite" || key == "Zwrite")
                return SetChoice(depth.depthWrite, value, ON_OFF);
            if (key == "ZTest")
            {
                // On と Off は比較の種類を変えない。比較の種類を書くと、深度テストも有効になる
                depth.depthTest = value != "Off";
                return value == "Off" || value == "On" || SetChoice(depth.depthFunc, value, {
                    { "Less", CompareFunc::Less }, { "LessEqual", CompareFunc::LessEqual }, { "Greater", CompareFunc::Greater },
                    { "GreaterEqual", CompareFunc::GreaterEqual }, { "Equal", CompareFunc::Equal },
                    { "NotEqual", CompareFunc::NotEqual }, { "Always", CompareFunc::Always } });
            }
            if (key != "ShadingModel")
                return false;
            source.shadingModel = value;
            return true;
        }

        // 全体の設定に Pass の設定を重ね、RenderType ごとに要るものが揃っているか確かめる
        bool ReadPass(const ShaderBlock& root, const ShaderBlock& block, PassSource& out, std::string& error)
        {
            for (const auto* settings : { &root.settings, &block.settings })
            {
                for (const auto& [key, values, line] : *settings)
                {
                    if (values.size() == 1 && ApplySetting(key, values.front(), out))
                        continue;
                    error = FormatShaderError(line, "unsupported setting or value for '" + key + "'");
                    return false;
                }
            }

            auto& info = out.pass.info;
            info.name = block.name;
            const bool gbuffer = info.renderType == RenderType::GBuffer;
            const std::string pixelStage = gbuffer ? "surface" : "pixel";
            if (!CheckShaderEntries(block, { "vertex", pixelStage }, error))
                return false;
            out.vertexEntry = block.FindEntry("vertex");
            out.pixelEntry = block.FindEntry(pixelStage);

            // 満たさなかった条件のうち、最初の 1 つだけを誤りとして残す
            const auto require = [&](bool condition, std::string_view reason)
            {
                if (!condition && error.empty())
                    error = FormatShaderError(block.line, reason);
            };
            require(!out.vertexEntry.empty(), "Pass requires '#pragma vertex'");
            require(!out.pixelEntry.empty() || info.renderType == RenderType::ShadowCaster, "Pass requires '#pragma " + pixelStage + "'");
            if (gbuffer)
            {
                // 省略と「使わない」を区別し、書き忘れた面が光らない原因に気づけるようにする
                require(!out.shadingModel.empty(), "GBuffer Pass requires ShadingModel. Write None to skip lighting");
                require(info.renderQueue <= static_cast<std::uint16_t>(RenderQueue::GeometryLast) &&
                    out.pass.pipeline.blend == BlendMode::None, "GBuffer Pass must be opaque: RenderQueue up to 2500 and no Blend");
            }

            // 光の計算を名前から番号へ変える。GBuffer の DefaultLit は、.litsh を読んでいなくても番号が決まっている
            if (!out.shadingModel.empty() && out.shadingModel != "None")
            {
                const auto* lighting = LightingLibrary::Find(out.shadingModel);
                require(gbuffer || info.renderType == RenderType::Forward, "only GBuffer and Forward Passes accept ShadingModel");
                require(lighting || (gbuffer && out.shadingModel == DEFAULT_LIT_NAME),
                    "ShadingModel '" + out.shadingModel + "' does not exist or could not be loaded");
                info.shadingModel = lighting ? lighting->id : DEFAULT_LIT_ID;
                out.lighting = gbuffer ? nullptr : lighting;
            }
            return error.empty();
        }

        // [InstancedStruct] のフィールドを、World 行列の後ろへ書かれた順に隙間なく並べる
        InstanceLayout CreateInstanceLayout(const std::vector<MaterialPropertyDesc>& fields)
        {
            InstanceLayout layout;
            for (const auto& field : fields)
            {
                const auto size = std::visit([]<class T>(const T&) { return std::is_same_v<T, bool> ? 4u : std::uint32_t{ sizeof(T) }; },
                    field.defaultValue);
                layout.fields.push_back({ Material::MakePropertyID(field.name), field.name, field.defaultValue, layout.stride, size });
                layout.stride += size;
            }
            return layout;
        }

        // 全 Pass の先頭に置く、エンジンの値と Properties と Instances の宣言
        std::string GenerateDeclarations(const ShaderFile& file, const PropertyLayout& properties)
        {
            const std::string name = file.instanceStructName.empty() ? "_HestiaInstanceData" : file.instanceStructName;
            std::string fields;
            for (const auto& field : file.instanceFields)
                fields += std::format("    {} {};\n", GetHlslType(field.defaultValue), field.name);
            return std::format("{0}{1}struct {2}\n{{\n    row_major float4x4 worldMatrix;\n{3}}};\nStructuredBuffer<{2}> Instances : register(t0);\n",
                VARYINGS, properties.GenerateHlsl(MATERIAL_PROPERTIES), name, fields);
        }

        // 利用者の HLSL に、利用者の VS と PS を包んでエンジンの値を受け渡す入口を足す
        bool GenerateHlsl(const std::string& userHlsl, PassSource& source, std::string& error)
        {
            // Forward は .litsh の本文を先に置き、EvaluateForwardLighting を使えるようにする
            const auto& info = source.pass.info;
            const bool gbuffer = info.renderType == RenderType::GBuffer;
            auto& hlsl = source.hlsl;
            hlsl = gbuffer ? "#define HESTIA_MOTION_VECTOR 1\n" : source.lighting ? source.lighting->forwardSource : "";
            hlsl += userHlsl;

            ShaderFunction vertex;
            ShaderFunction pixel;
            const bool hasPixel = !source.pixelEntry.empty();
            if (!FindShaderFunction(hlsl, source.vertexEntry, vertex) || (hasPixel && !FindShaderFunction(hlsl, source.pixelEntry, pixel)))
                error = "shader entries must be defined directly in the .matsh HLSL";
            else if (pixel.arguments.contains(','))
                error = "'" + source.pixelEntry + "' must take no arguments or only the vertex output";
            // この関数を通らないと Motion Vector が間違い、映り込みがずれるだけで原因に気づきにくい
            else if (gbuffer && (!hlsl.contains("TransformWorldToClip") || !hlsl.contains("TransformLocalToWorld")))
                error = "GBuffer Pass must compute its position with TransformLocalToWorld and TransformWorldToClip";
            if (!error.empty())
                return false;

            // エンジンの値は、PS が引数を取らないときも両方の Stage で並びが揃うよう先頭に置く
            if (vertex.instanceID.empty())
            {
                vertex.instanceID = "_hestiaID";
                vertex.parameters += std::string(vertex.parameters.empty() ? "" : ", ") + "uint _hestiaID : SV_InstanceID";
            }
            hlsl += std::format(R"(
struct _HestiaVertexOutput
{{
    _HestiaVaryings engine;
    {} user {};
}};
_HestiaVertexOutput _HestiaVertexMain({})
{{
    __hestia.instanceID = {};
    _HestiaVertexOutput output;
    output.user = {}({});
    output.engine = __hestia;
    return output;
}}
)", vertex.returnType, vertex.semantic, vertex.parameters, vertex.instanceID, source.vertexEntry, vertex.arguments);
            if (!hasPixel)
                return true;

            // GBuffer では、利用者が返す SurfaceData を GBuffer の形式に詰める
            auto result = source.pixelEntry + (pixel.arguments.empty() ? "()" : "(input.user)");
            if (gbuffer)
            {
                pixel.returnType = "GBufferOutput";
                pixel.semantic.clear();
                result = std::format("EncodeGBuffer({}, {}u, GetScreenUV(__hestia.previousClip) - GetScreenUV(__hestia.currentClip))",
                    result, info.shadingModel | (info.receivesSSR ? 0x100 : 0));
            }
            hlsl += std::format(R"(
{}{} _HestiaPixelMain(_HestiaVertexOutput input) {}
{{
    __hestia = input.engine;
    return {};
}}
)", pixel.attributes, pixel.returnType, pixel.semantic, result);
            return true;
        }

        // VS の入力が Mesh の形式と合うか確かめ、要る頂点 Stream を集める
        bool CollectVertexStreams(ID3D12ShaderReflection& reflection, std::vector<VertexStream>& streams, std::string& error)
        {
            struct MeshInput
            {
                const char* semantic;
                BYTE mask;
                VertexStream stream;
            };
            static constexpr MeshInput MESH_INPUTS[] = {
                { "POSITION", 0b0111, VertexStream::Position },
                { "NORMAL", 0b0111, VertexStream::NormalTangent },
                { "TANGENT", 0b1111, VertexStream::NormalTangent },
                { "TEXCOORD", 0b0011, VertexStream::PrimaryTexCoord },
                { "COLOR", 0b1111, VertexStream::Color }
            };

            D3D12_SHADER_DESC desc{};
            CheckDX12Result(reflection.GetDesc(&desc), "Failed to reflect a vertex shader.");
            for (UINT index = 0; index < desc.InputParameters; ++index)
            {
                D3D12_SIGNATURE_PARAMETER_DESC parameter{};
                CheckDX12Result(reflection.GetInputParameterDesc(index, &parameter), "Failed to reflect a vertex input.");
                if (parameter.SystemValueType != D3D_NAME_UNDEFINED)
                    continue;

                const auto input = std::ranges::find_if(MESH_INPUTS, [&](const MeshInput& candidate)
                {
                    return _stricmp(parameter.SemanticName, candidate.semantic) == 0 && parameter.SemanticIndex == 0 &&
                        parameter.Mask == candidate.mask && parameter.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32;
                });
                if (input == std::end(MESH_INPUTS))
                {
                    error = std::format("vertex input '{}{}' does not match the Mesh streams", parameter.SemanticName, parameter.SemanticIndex);
                    return false;
                }
                // NORMAL と TANGENT は同じ Stream に入っている
                if (!std::ranges::contains(streams, input->stream))
                    streams.push_back(input->stream);
            }
            return true;
        }
    }

    std::unique_ptr<MaterialShader> CompileMaterialShader(const std::filesystem::path& path, ShaderFile file,
        const std::filesystem::path& builtinRoot, std::string& error)
    {
        if (!file.textures.empty())
            error = "MaterialShader does not accept Textures";
        else if (file.passes.empty())
            error = "MaterialShader requires at least one Pass";
        if (!error.empty() || !CheckShaderEntries(file.root, {}, error))
            return nullptr;

        PropertyLayout properties(std::move(file.properties));
        bool usesInstances = false;
        std::vector<MaterialShaderPass> passes;
        const auto shared = GenerateDeclarations(file, properties) + file.root.hlsl + "\n";
        for (const auto& block : file.passes)
        {
            // Stage をコンパイルし、使う Property の配置と、Instances を使うかを全 Pass でまとめて記録する
            PassSource source;
            const auto compile = [&](std::string_view entry, const wchar_t* target, CompiledShader& compiled)
            {
                ShaderCompileDesc desc{ path, source.hlsl, entry, target, { builtinRoot } };
                if (source.lighting)
                    desc.includeFolders.push_back(source.lighting->sourceFolder);
                if (!CompileShader(desc, compiled, error) || !properties.Merge(*compiled.reflection.Get(), MATERIAL_PROPERTIES, error))
                    return false;
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                usesInstances |= SUCCEEDED(compiled.reflection->GetResourceBindingDescByName("Instances", &binding));
                return true;
            };

            auto& pipeline = source.pass.pipeline;
            CompiledShader vertex;
            CompiledShader pixel;
            if (!ReadPass(file.root, block, source, error) || !GenerateHlsl(shared + block.hlsl, source, error) ||
                !compile("_HestiaVertexMain", L"vs_6_6", vertex) ||
                !CollectVertexStreams(*vertex.reflection.Get(), pipeline.requiredVertexStreams, error) ||
                (!source.pixelEntry.empty() && !compile("_HestiaPixelMain", L"ps_6_6", pixel)))
            {
                error = "Pass '" + block.name + "': " + error;
                return nullptr;
            }
            pipeline.vertexShader = std::move(vertex.bytecode);
            pipeline.pixelShader = std::move(pixel.bytecode);
            passes.push_back(std::move(source.pass));
        }
        return MaterialShader::Create(std::move(file.root.name), std::move(properties), std::move(passes),
            CreateInstanceLayout(file.instanceFields), usesInstances);
    }

    std::unique_ptr<MaterialShader> AssetTraits<MaterialShader>::Load(const AssetSource& source)
    {
        return LoadShader<MaterialShader>(source, "MaterialShader",
            [](const AssetSource& source, const std::filesystem::path& path, ShaderFile& file, std::string& error)
            {
                return CompileMaterialShader(path, std::move(file), source.builtinRoot, error);
            });
    }
}
