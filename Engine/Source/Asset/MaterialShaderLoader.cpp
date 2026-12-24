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
#include "Log/Logger.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <map>

namespace Hestia
{
    namespace
    {
        // Pass の設定を読み終えた状態。HLSL の生成に使う
        struct PassSource
        {
            MaterialShaderPass pass;
            std::string shadingModel;                   // 書かれていなければ空
            const LightingShader* lighting = nullptr;   // Forward で光を計算するときだけ使う
            std::string vertexEntry;
            std::string pixelEntry;                     // GBuffer では #pragma surface の関数。ShadowCaster は空でもよい
        };

        template<class T>
        using Choices = std::map<std::string_view, T>;

        const Choices<RenderQueue> RENDER_QUEUES = {
            { "Background", RenderQueue::Background }, { "Geometry", RenderQueue::Geometry },
            { "AlphaTest", RenderQueue::AlphaTest }, { "Transparent", RenderQueue::Transparent },
            { "Overlay", RenderQueue::Overlay } };
        const Choices<bool> ON_OFF = { { "On", true }, { "Off", false } };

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
            const auto sign = value.find_first_of("+-", 1);
            auto base = RenderQueue{};
            const bool named = SetChoice(base, value.substr(0, sign), RENDER_QUEUES);
            const auto digits = named ? value.substr(std::min(sign, value.size())) : value;

            int offset = 0;
            const auto* begin = digits.data() + (digits.starts_with('+') ? 1 : 0);
            const auto* end = digits.data() + digits.size();
            const auto result = std::from_chars(begin, end, offset);
            if (!(named && digits.empty()) && (result.ec != std::errc{} || result.ptr != end))
                return false;
            const int queue = static_cast<int>(base) + offset;
            if (queue < 0 || queue > static_cast<int>(RenderQueue::Max))
                return false;
            out = static_cast<std::uint16_t>(queue);
            return true;
        }

        // 1 つの設定を反映する。known は、知らない名前なら false になる
        bool ApplySetting(std::string_view key, std::string_view value, PassSource& source, bool& known)
        {
            auto& info = source.pass.info;
            auto& pipeline = source.pass.pipeline;
            auto& depth = pipeline.depthStencil;
            if (key == "RenderType")
                return SetChoice(info.renderType, value, { { "GBuffer", RenderType::GBuffer }, { "Forward", RenderType::Forward },
                    { "ShadowCaster", RenderType::ShadowCaster }, { "UI", RenderType::UI } });
            if (key == "RenderQueue")
                return SetRenderQueue(info.renderQueue, value);
            if (key == "ShadingModel")
            {
                source.shadingModel = value;
                return true;
            }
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
            known = false;
            return false;
        }

        // 全体の設定に Pass の設定を重ね、RenderType ごとに要るものが揃っているか確かめる
        bool ReadPass(const ShaderBlock& root, const ShaderBlock& block, PassSource& out, std::string& error)
        {
            for (const auto* settings : { &root.settings, &block.settings })
            {
                for (const auto& setting : *settings)
                {
                    bool known = true;
                    if (setting.values.size() == 1 && ApplySetting(setting.key, setting.values.front(), out, known))
                        continue;
                    error = FormatShaderError(setting.line, known ? "unsupported value for '" + setting.key + "'" :
                        "unsupported setting '" + setting.key + "'");
                    return false;
                }
            }

            const auto fail = [&](std::string_view reason)
            {
                error = FormatShaderError(block.line, reason);
                return false;
            };
            auto& info = out.pass.info;
            info.name = block.name;
            const bool gbuffer = info.renderType == RenderType::GBuffer;
            out.vertexEntry = block.FindEntry("vertex");
            out.pixelEntry = block.FindEntry(gbuffer ? "surface" : "pixel");
            if (!block.hasHlsl)
                return fail("Pass requires an HLSL block");
            if (!CheckShaderEntries(block, { "vertex", gbuffer ? "surface" : "pixel" }, error))
                return false;
            if (out.vertexEntry.empty())
                return fail("Pass requires '#pragma vertex'");
            if (out.pixelEntry.empty() && info.renderType != RenderType::ShadowCaster)
                return fail(gbuffer ? "GBuffer Pass requires '#pragma surface'" : "Pass requires '#pragma pixel'");

            // 省略と「使わない」を区別し、書き忘れた面が光らない原因に気づけるようにする
            if (gbuffer && out.shadingModel.empty())
                return fail("GBuffer Pass requires ShadingModel. Write None to skip lighting");
            if (gbuffer && (info.renderQueue > static_cast<std::uint16_t>(RenderQueue::GeometryLast) ||
                out.pass.pipeline.blend != BlendMode::None))
                return fail("GBuffer Pass must be opaque: RenderQueue up to 2500 and no Blend");
            if (out.shadingModel.empty() || out.shadingModel == "None")
                return true;

            // 光の計算を名前から番号へ変える。GBuffer の DefaultLit は、.litsh を読んでいなくても番号が決まっている
            if (!gbuffer && info.renderType != RenderType::Forward)
                return fail("only GBuffer and Forward Passes accept ShadingModel");
            const auto* lighting = LightingLibrary::Find(out.shadingModel);
            if (!lighting && !(gbuffer && out.shadingModel == DEFAULT_LIT_NAME))
                return fail("ShadingModel '" + out.shadingModel + "' does not exist or could not be loaded");
            info.shadingModel = lighting ? lighting->id : DEFAULT_LIT_ID;
            out.lighting = gbuffer ? nullptr : lighting;
            return true;
        }

        // [InstancedStruct] の並びと、World を単位行列にした既定の中身を決める
        bool CreateInstanceLayout(const ShaderFile& file, InstanceLayout& layout, std::string& error)
        {
            for (const auto& field : file.instanceFields)
            {
                const auto id = Material::MakePropertyID(field.name);
                if (std::ranges::contains(layout.fields, id, &InstanceFieldDesc::id))
                {
                    error = "colliding instance property IDs";
                    return false;
                }
                const auto size = std::visit([]<class T>(const T&) { return std::is_same_v<T, bool> ? 4u : std::uint32_t{ sizeof(T) }; },
                    field.defaultValue);
                layout.fields.push_back({ id, field.name, field.defaultValue, layout.stride, size });
                layout.stride += size;
            }
            // Root SRV で渡せる StructuredBuffer の 1 要素の上限
            if (layout.stride > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES)
            {
                error = "instance stride exceeds the StructuredBuffer limit";
                return false;
            }

            layout.defaultTemplate.resize(layout.stride);
            const auto world = Matrix4x4::Identity();
            std::memcpy(layout.defaultTemplate.data(), &world, sizeof(world));
            for (const auto& field : layout.fields)
                WriteInstanceField(layout.defaultTemplate.data() + field.offset, field.defaultValue);
            return true;
        }

        // 全 Pass の先頭に置く、Properties と Instances の宣言
        std::string GenerateDeclarations(const ShaderFile& file, const PropertyLayout& properties)
        {
            const std::string name = file.instanceStructName.empty() ? "_HestiaInstanceData" : file.instanceStructName;
            std::string source = properties.GenerateHlsl(MATERIAL_PROPERTIES) + "struct " + name + " { row_major float4x4 worldMatrix;";
            for (const auto& field : file.instanceFields)
                source += " " + std::string(GetHlslType(field.defaultValue)) + " " + field.name + ";";
            return source + " };\nStructuredBuffer<" + name + "> Instances : register(t0);\nstatic uint __hestia_instanceID;\n";
        }

        // GBuffer の Pass に足す、前フレームの行列と座標の受け渡し。Common.hlsl の変換関数が書き込む
        constexpr std::string_view MOTION_VECTOR_DECLARATIONS =
            "#define HESTIA_MOTION_VECTOR 1\n"
            "struct _HestiaPreviousWorld { row_major float4x4 worldMatrix; };\n"
            "#define PreviousWorlds(index) _HestiaPreviousWorlds[index].worldMatrix\n"
            "StructuredBuffer<_HestiaPreviousWorld> _HestiaPreviousWorlds : register(t1);\n"
            "static float4 __hestia_previousWorld;\n"
            "static float4 __hestia_currentClip;\n"
            "static float4 __hestia_previousClip;\n";

        // 利用者の VS と PS を包み、エンジンの値を受け渡す入口を作る。
        // PS が引数を取らないときも両方の Stage で並びが揃うよう、エンジンの値は構造体の先頭に置く
        bool GenerateEntries(const PassSource& source, std::string& hlsl, std::string& error)
        {
            const auto& info = source.pass.info;
            const bool gbuffer = info.renderType == RenderType::GBuffer;
            const bool hasPixel = !source.pixelEntry.empty();
            ShaderFunction vertex;
            ShaderFunction pixel;
            if (!FindShaderFunction(hlsl, source.vertexEntry, vertex) || (hasPixel && !FindShaderFunction(hlsl, source.pixelEntry, pixel)))
            {
                error = "shader entries must be defined directly in the .matsh HLSL";
                return false;
            }
            if (pixel.argumentCount > 1)
            {
                error = "'" + source.pixelEntry + "' must take no arguments or only the vertex output";
                return false;
            }
            // この関数を通らないと Motion Vector が間違い、映り込みがずれるだけで原因に気づきにくい
            if (gbuffer && (hlsl.find("TransformWorldToClip") == std::string::npos ||
                hlsl.find("TransformLocalToWorld") == std::string::npos))
            {
                error = "GBuffer Pass must compute its position with TransformLocalToWorld and TransformWorldToClip";
                return false;
            }

            const auto semantic = [](const ShaderFunction& function)
            {
                return function.semantic.empty() ? std::string{} : " : " + function.semantic;
            };
            auto parameters = vertex.parameters;
            auto instanceID = vertex.instanceID;
            if (instanceID.empty())
            {
                instanceID = "__hestia_id";
                parameters += std::string(parameters.empty() ? "" : ", ") + "uint __hestia_id : SV_InstanceID";
            }

            hlsl += "\nstruct _HestiaVertexOutput\n{\n";
            if (hasPixel)
                hlsl += "    nointerpolation uint instanceID : HESTIA_INSTANCE_ID;\n";
            if (gbuffer)
                hlsl += "    float4 currentClip : HESTIA_CURRENT_CLIP;\n    float4 previousClip : HESTIA_PREVIOUS_CLIP;\n";
            hlsl += "    " + vertex.returnType + " user" + semantic(vertex) + ";\n};\n"
                "_HestiaVertexOutput _HestiaVertexMain(" + parameters + ")\n{\n"
                "    __hestia_instanceID = " + instanceID + ";\n    _HestiaVertexOutput output;\n"
                "    output.user = " + source.vertexEntry + "(" + vertex.arguments + ");\n";
            if (hasPixel)
                hlsl += "    output.instanceID = __hestia_instanceID;\n";
            if (gbuffer)
                hlsl += "    output.currentClip = __hestia_currentClip;\n    output.previousClip = __hestia_previousClip;\n";
            hlsl += "    return output;\n}\n";
            if (!hasPixel)
                return true;

            // GBuffer では、利用者が返す SurfaceData を GBuffer の形式に詰める
            const auto call = source.pixelEntry + "(" + (pixel.argumentCount == 0 ? "" : "input.user") + ")";
            const auto metadata = info.shadingModel | (info.receivesSSR ? 0x100u : 0u);
            hlsl += pixel.attributes + (gbuffer ? "GBufferOutput" : pixel.returnType) + " _HestiaPixelMain(_HestiaVertexOutput input)" +
                (gbuffer ? std::string{} : semantic(pixel)) + "\n{\n    __hestia_instanceID = input.instanceID;\n    return " +
                (gbuffer ? "EncodeGBuffer(" + call + ", " + std::to_string(metadata) +
                    "u, GetScreenUV(input.previousClip) - GetScreenUV(input.currentClip))" : call) + ";\n}\n";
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
                    return _stricmp(parameter.SemanticName, candidate.semantic) == 0;
                });
                if (input == std::end(MESH_INPUTS) || parameter.SemanticIndex != 0 || parameter.Mask != input->mask ||
                    parameter.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32)
                {
                    error = "vertex input '" + std::string(parameter.SemanticName) + std::to_string(parameter.SemanticIndex) +
                        "' does not match the Mesh streams";
                    return false;
                }
                // NORMAL と TANGENT は同じ Stream に入っている
                if (!std::ranges::contains(streams, input->stream))
                    streams.push_back(input->stream);
            }
            return true;
        }

        // Instances を読む Stage なら、GPU 側の 1 要素の大きさが CPU 側の計算と合うか確かめる
        bool CheckInstances(ID3D12ShaderReflection& reflection, std::uint32_t stride, bool& used, std::string& error)
        {
            D3D12_SHADER_INPUT_BIND_DESC binding{};
            if (FAILED(reflection.GetResourceBindingDescByName("Instances", &binding)))
                return true;
            used = true;
            // StructuredBuffer では、NumSamples に 1 要素の大きさが入る
            if (binding.Type == D3D_SIT_STRUCTURED && binding.NumSamples == stride)
                return true;
            error = "Instances has an incompatible stride (expected " + std::to_string(stride) + ", reflected " +
                std::to_string(binding.NumSamples) + ")";
            return false;
        }
    }

    std::unique_ptr<MaterialShader> CompileMaterialShader(const std::filesystem::path& path, ShaderFile file,
        const std::filesystem::path& builtinRoot, std::string& error)
    {
        auto properties = PropertyLayout::Create(std::move(file.properties));
        InstanceLayout instances;
        if (!properties)
            error = "invalid Properties";
        else if (!file.textures.empty())
            error = "MaterialShader does not accept Textures";
        else if (file.passes.empty())
            error = "MaterialShader requires at least one Pass";
        if (!error.empty() || !CheckShaderEntries(file.root, {}, error) || !CreateInstanceLayout(file, instances, error))
            return nullptr;

        bool usesInstances = false;
        std::vector<MaterialShaderPass> passes;
        const auto shared = GenerateDeclarations(file, *properties) + file.root.hlsl + "\n";
        for (const auto& block : file.passes)
        {
            PassSource source;
            if (!ReadPass(file.root, block, source, error))
                return nullptr;

            // Forward は .litsh の本文を先に置き、EvaluateForwardLighting を使えるようにする
            ShaderCompileDesc desc{ .path = path, .includeFolders = { builtinRoot } };
            std::string hlsl;
            if (source.pass.info.renderType == RenderType::GBuffer)
                hlsl = MOTION_VECTOR_DECLARATIONS;
            else if (source.lighting)
            {
                hlsl = source.lighting->forwardSource;
                desc.includeFolders.push_back(source.lighting->sourceFolder);
            }
            hlsl += shared + block.hlsl;
            const auto failPass = [&]
            {
                error = "Pass '" + block.name + "': " + error;
                return nullptr;
            };
            if (!GenerateEntries(source, hlsl, error))
                return failPass();
            desc.source = hlsl;

            // Stage ごとにコンパイルし、使う Property と Instances の配置を全 Pass で共有するものと照合する
            const auto compile = [&](std::string_view entry, const wchar_t* target, CompiledShader& compiled)
            {
                desc.entry = entry;
                desc.target = target;
                return CompileShader(desc, compiled, error) &&
                    properties->Merge(*compiled.reflection.Get(), MATERIAL_PROPERTIES, error) &&
                    CheckInstances(*compiled.reflection.Get(), instances.stride, usesInstances, error);
            };
            auto& pipeline = source.pass.pipeline;
            CompiledShader vertex;
            CompiledShader pixel;
            if (!compile("_HestiaVertexMain", L"vs_6_6", vertex) ||
                !CollectVertexStreams(*vertex.reflection.Get(), pipeline.requiredVertexStreams, error) ||
                (!source.pixelEntry.empty() && !compile("_HestiaPixelMain", L"ps_6_6", pixel)))
                return failPass();
            pipeline.vertexShader = std::move(vertex.bytecode);
            pipeline.pixelShader = std::move(pixel.bytecode);
            passes.push_back(std::move(source.pass));
        }
        return MaterialShader::Create(std::move(file.root.name), std::move(*properties), std::move(passes),
            std::move(instances), usesInstances);
    }

    std::unique_ptr<MaterialShader> AssetTraits<MaterialShader>::Load(const AssetSource& source)
    {
        std::string error;
        std::filesystem::path path;
        ShaderFile file;
        std::unique_ptr<MaterialShader> shader;
        if (LoadShaderFile(source.path, "MaterialShader", path, file, error))
            shader = CompileMaterialShader(path, std::move(file), source.builtinRoot, error);
        if (!shader)
            Logger::Error("MaterialShader [" + source.path + "]: " + error);
        return shader;
    }
}
