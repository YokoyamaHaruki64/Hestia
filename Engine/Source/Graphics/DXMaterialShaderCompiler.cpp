/*=============================================================================

 File   : DXMaterialShaderCompiler.cpp
 Desc   : DXC で MaterialShader をコンパイルし、DX12 Reflection を統合する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DXMaterialShaderCompiler.h"

#include <d3d12shader.h>
#include <dxcapi.h>

#include "Asset/MaterialShaderParser.h"
#include "Asset/Material.h"
#include "Graphics/DX12Types.h"
#include "Log/Logger.h"

#pragma comment(lib, "dxcompiler.lib")

namespace Hestia
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        // CPU Asset へ Bytecode をコピーするまで DXC の出力を保持
        struct CompiledShaderStage
        {
            ComPtr<IDxcBlob> bytecode;
            ComPtr<IDxcBlob> reflectionData;
            ComPtr<ID3D12ShaderReflection> reflection;
        };

        // DXC の Utils・Compiler・IncludeHandler を保持し、1 Stage 分のコンパイルを行う
        class DXCCompiler
        {
        public:
            // 初回だけ DXC のインスタンスを作成する。作成済みなら何もしない
            bool Initialize()
            {
                if (m_initialized)
                    return true;

                // DXCUtilsはコンパイルオプションの構築とReflectionの生成に使用する
                if (FAILED(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(m_utils.GetAddressOf()))))
                {
                    Logger::Error("Failed to create DXC Utils instance");
                    return false;
                }

                // DXCCompiler3はIDxcCompilerの後継で、より柔軟なコンパイルオプションを提供する
                if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(m_compiler.GetAddressOf()))))
                {
                    Logger::Error("Failed to create DXC Compiler instance");
                    return false;
                }

                // デフォルトのIncludeHandlerを構築する
                if (FAILED(m_utils->CreateDefaultIncludeHandler(m_includeHandler.GetAddressOf())))
                {
                    Logger::Error("Failed to create DXC Include Handler");
                    return false;
                }

                m_initialized = true;
                return true;

            }

            // 生成済みの HLSL を指定 Entry と Profile でコンパイルし、DXIL と Reflection を取り出す
            bool Compile(
                const std::filesystem::path& path,
                std::string_view source,
                const std::string& entry,
                const wchar_t* profile, // "vs_6_6" or "ps_6_6"
                CompiledShaderStage& stage,
                const std::filesystem::path& builtinRoot
            )
            {
                // ソースと同じディレクトリを優先し、共有 HLSL を SDK 側からも探す
                const std::wstring entryPoint(entry.begin(), entry.end());
                const std::wstring includeDir = path.parent_path().native();
                LPCWSTR flags[] = { L"-Zpr", L"-I", includeDir.c_str(), L"-I", builtinRoot.c_str() };
                const UINT32 flagCount = builtinRoot.empty() ? 3 : static_cast<UINT32>(std::size(flags));

                // コンパイルオプションを構築
                ComPtr<IDxcCompilerArgs> args;
                if (FAILED(m_utils->BuildArguments(
                    path.c_str(),
                    entryPoint.c_str(),
                    profile,                                        
                    flags, flagCount,
                    nullptr, 0,                                     // defines
                    args.GetAddressOf())))
                    return false;

                const DxcBuffer input{ source.data(), source.size(), DXC_CP_UTF8 };
                ComPtr<IDxcResult> result;

                // コンパイル実行
                if (FAILED(m_compiler->Compile(
                    &input,
                    args->GetArguments(),
                    args->GetCount(),
                    m_includeHandler.Get(),
                    IID_PPV_ARGS(result.GetAddressOf()))))
                {
                    Logger::Error("Failed to invoke DXC Compiler");
                    return false;
                }

                // コンパイル結果のステータスと診断メッセージを取得
                HRESULT status;
                if (FAILED(result->GetStatus(&status)))
                {
                    Logger::Error("Failed to get DXC compilation status");
                    return false;
                }

                // 診断メッセージをログに出力する。エラーがあれば失敗として返す
                ComPtr<IDxcBlobUtf8> diagnostics;
                if (SUCCEEDED(
                    result->GetOutput(DXC_OUT_ERRORS,
                    IID_PPV_ARGS(diagnostics.GetAddressOf()), nullptr)) &&
                    diagnostics && diagnostics->GetStringLength() > 0)
                {
                    const std::string_view message(diagnostics->GetStringPointer(), diagnostics->GetStringLength());
                    if (FAILED(status))
                        Logger::Error(message);
                    else
                        Logger::Warning(message);
                }

                if (FAILED(status))
                    return false;

                // DXIL と DX12 Reflection を取り出し、Reflection はロード中だけ使用
                if (FAILED(result->GetOutput(DXC_OUT_OBJECT,
                    IID_PPV_ARGS(stage.bytecode.GetAddressOf()), nullptr)) ||
                    !stage.bytecode)
                {
                    Logger::Error("Failed to get DXC compiled bytecode");
                    return false;
                }

                if (FAILED(result->GetOutput(DXC_OUT_REFLECTION,
                    IID_PPV_ARGS(stage.reflectionData.GetAddressOf()), nullptr)) || !stage.reflectionData)
                {
                    Logger::Error("Failed to get DXC reflection data");
                    return false;
                }

                const DxcBuffer reflectionData{
                    stage.reflectionData->GetBufferPointer(), stage.reflectionData->GetBufferSize(), 0 };

                if (FAILED(m_utils->CreateReflection(
                    &reflectionData, IID_PPV_ARGS(stage.reflection.GetAddressOf()))))
                {
                    Logger::Error("Failed to create DX12 reflection from DXC output");
                    return false;
                }

                return true;
            }

        private:
            bool m_initialized = false;                 // 3 つの DXC インスタンスをすべて作成できたか

            ComPtr<IDxcUtils> m_utils;
            ComPtr<IDxcCompiler3> m_compiler;
            ComPtr<IDxcIncludeHandler> m_includeHandler;

        };

        // --- ここまでコンパイラ ---

        // エラーを記録して false を返し、失敗経路を 1 行で書けるようにする
        bool FailMessage(std::string_view message)
        {
            Logger::Error(message);
            return false;
        }

        constexpr std::string_view TEXTURE_INDEX_PREFIX = "__hestia_srv_"; // Texture の SRV インデックス変数名の接頭辞。Reflection で Property 名へ戻す

        // Property 宣言から PerMaterial CBuffer と Texture 取得関数の HLSL を生成する
        std::string GeneratePropertyDeclarations(std::span<const ParsedMaterialShaderProperty> properties)
        {
            // Common.hlsl を読み込まない Shader も DXC 1.9 でコンパイルできるよう、関数経由で取得する
            std::string declarations =
                "Texture2D _HestiaGetTexture2D(uint index) { return ResourceDescriptorHeap[index]; }\n";
            if (properties.empty())
                return declarations;

            // 数値と Texture の SRV インデックスを全 Stage 共通の CBuffer に配置する
            declarations += "cbuffer PerMaterial : register(b" +
                std::to_string(MATERIAL_CONSTANT_BUFFER_REGISTER) + ")\n{\n";
            std::string textureMacros;
            for (const auto& property : properties)
            {
                const auto& name = property.desc.name;
                if (std::holds_alternative<AssetHandle<Texture>>(property.desc.defaultValue))
                {
                    const auto indexName = std::string(TEXTURE_INDEX_PREFIX) + name;
                    declarations += "    uint " + indexName + ";\n";
                    textureMacros += "#define " + name + " _HestiaGetTexture2D(" + indexName + ")\n";
                }
                else
                    declarations += "    " + property.hlslType + " " + name + ";\n";
            }

            declarations += "};\n" + textureMacros;
            return declarations;
        }

        // Stage の Reflection から PerMaterial の配置を Property へ記録し、Stage 間の不一致を検出する
        bool MergeMaterialReflection(ID3D12ShaderReflection& reflection,
            std::span<MaterialPropertyDesc> properties, uint32_t& constantBufferSize)
        {
            // Stage が参照する CBuffer のレジスタを検証する
            D3D12_SHADER_DESC shaderDesc{};
            if (FAILED(reflection.GetDesc(&shaderDesc)))
                return FailMessage("Failed to get shader description");

            for (UINT index = 0; index < shaderDesc.BoundResources; ++index)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                if (FAILED(reflection.GetResourceBindingDesc(index, &binding)))
                    return FailMessage("Failed to get resource binding description");

                if (binding.Type != D3D_SIT_CBUFFER)
                    continue;

                // b4 は Root Signature から廃止し、旧シェーダーをロード時点で検出する
                if (binding.Space == 0 && binding.BindPoint == 4)
                    return FailMessage("b4 is no longer supported. Use Instances at t0.");

                const bool isMaterialSlot =
                    binding.Space == 0 && binding.BindPoint == MATERIAL_CONSTANT_BUFFER_REGISTER;
                if (isMaterialSlot != (std::string_view(binding.Name) == "PerMaterial"))
                    return FailMessage("PerMaterial CBuffer register mismatch");
            }

            // 未使用の CBuffer は Reflection に含まれないため、
            // GetResourceBindingDescByName("PerMaterial"...)が失敗した場合も成功扱い
            D3D12_SHADER_INPUT_BIND_DESC materialBinding{};
            if (FAILED(reflection.GetResourceBindingDescByName("PerMaterial", &materialBinding)))
                return true;

            // ConstantBufferの取得
            auto* buffer = reflection.GetConstantBufferByName("PerMaterial");
            D3D12_SHADER_BUFFER_DESC bufferDesc{};
            if (FAILED(buffer->GetDesc(&bufferDesc)))
                return FailMessage("Failed to get PerMaterial constant buffer description");

            // ConstantBufferのサイズを統合
            constantBufferSize = std::max(constantBufferSize, bufferDesc.Size);

            // 最初に使われた Stage の Offset／Size／行列方向を記録し、以降は一致を検証
            for (UINT index = 0; index < bufferDesc.Variables; ++index)
            {
                // 変数の取得
                auto* variable = buffer->GetVariableByIndex(index);
                D3D12_SHADER_VARIABLE_DESC variableDesc{};
                if (FAILED(variable->GetDesc(&variableDesc)))
                    return FailMessage("Failed to get variable description for PerMaterial constant buffer");

                // D3D_SVF_USED が立っていない変数をスキップする
                if ((variableDesc.uFlags & D3D_SVF_USED) == 0)
                    continue;

                // Texture は生成した uint 変数名、数値は Property 名と照合する
                const std::string_view variableName(variableDesc.Name);
                const auto property = std::ranges::find_if(properties, [variableName](const auto& candidate)
                {
                    if (std::holds_alternative<AssetHandle<Texture>>(candidate.defaultValue))
                        return variableName.starts_with(TEXTURE_INDEX_PREFIX) &&
                            variableName.substr(TEXTURE_INDEX_PREFIX.size()) == candidate.name;

                    return variableName == candidate.name;
                });
                if (property == properties.end())
                    return FailMessage("Property [" + std::string(variableName) + "] not found in MaterialShader properties");

                D3D12_SHADER_TYPE_DESC type{};
                if (FAILED(variable->GetType()->GetDesc(&type)))
                    return FailMessage("Failed to get type description for property [" + std::string(variableName) + "]");

                if (std::holds_alternative<AssetHandle<Texture>>(property->defaultValue) &&
                    (type.Class != D3D_SVC_SCALAR || type.Type != D3D_SVT_UINT || variableDesc.Size != sizeof(uint32_t)))
                    return FailMessage("Texture index [" + std::string(variableName) + "] must be a 32-bit uint");

                // 初回は未使用の初期値のままなので、記録済みの配置だけを比較する
                if (property->offset != UINT32_MAX && property->offset != variableDesc.StartOffset)
                    return FailMessage("Property [" + std::string(variableDesc.Name) + "] has an offset that does not match the existing offset");

                if (property->size != 0 && property->size != variableDesc.Size)
                    return FailMessage("Property [" + std::string(variableDesc.Name) + "] has a size that does not match the existing size");

                const bool rowMajor = type.Class == D3D_SVC_MATRIX_ROWS;
                if (property->size != 0 &&
                    property->offset != UINT32_MAX &&
                    property->rowMajor != rowMajor)
                    return FailMessage("Property [" + std::string(variableDesc.Name) + "] has a row_major setting that does not match the existing setting");

                // 更新
                property->offset = variableDesc.StartOffset;
                property->size = variableDesc.Size;
                property->rowMajor = rowMajor;
            }

            return true;
        }

        // HESTIA_INSTANCE_ID 入力を宣言しているかと、最適化後も実際に読んでいるかを調べる
        bool UsesInstanceId(ID3D12ShaderReflection& reflection, bool& declared)
        {
            D3D12_SHADER_DESC desc{};
            if (FAILED(reflection.GetDesc(&desc)))
                return false;

            // 最適化によって未読になった入力は VS へ伝えない
            for (UINT i = 0; i < desc.InputParameters; ++i)
            {
                D3D12_SIGNATURE_PARAMETER_DESC parameter{};
                if (SUCCEEDED(reflection.GetInputParameterDesc(i, &parameter)) &&
                    std::string_view(parameter.SemanticName) == "HESTIA_INSTANCE_ID")
                {
                    declared = true;
                    return parameter.ReadWriteMask != 0;
                }
            }
            return false;
        }

        // Instances を参照する Stage について、t0 の StructuredBuffer とストライドが一致するか検証する
        bool VerifyInstanceBinding(ID3D12ShaderReflection& reflection, uint32_t stride, bool& usesInstances)
        {
            // Instances を参照しない Stage は検証しない
            D3D12_SHADER_INPUT_BIND_DESC binding{};
            if (FAILED(reflection.GetResourceBindingDescByName("Instances", &binding)))
                return true;
            // StructuredBuffer では NumSamples にストライドが入る
            if (binding.Type != D3D_SIT_STRUCTURED || binding.BindPoint != 0 || binding.Space != 0 ||
                binding.NumSamples != stride)
                return FailMessage("Instances at t0 has an incompatible StructuredBuffer stride (expected " +
                    std::to_string(stride) + ", reflected " + std::to_string(binding.NumSamples) + ")");

            usesInstances = true;
            return true;
        }

        // VS 入力のセマンティクスと形式を検証し、Pass が要求する頂点 Stream を集める
        bool CollectRequiredVertexStreams(ID3D12ShaderReflection& reflection, std::vector<VertexStream>& streams)
        {
            struct MeshInput
            {
                const char* m_name;
                BYTE mask;            // ComponentMaskと比較 要はいくつの数値で構成されるか。最大4つなので0b1111で表現
                VertexStream m_stream;
            };

            static constexpr MeshInput meshInputs[] = {
                { "POSITION", 0b0111, VertexStream::Position },
                { "NORMAL",   0b0111, VertexStream::NormalTangent },
                { "TANGENT",  0b1111, VertexStream::NormalTangent },
                { "TEXCOORD", 0b0011, VertexStream::PrimaryTexCoord },
                { "COLOR",    0b1111, VertexStream::Color }
            };

            // Reflection の入力を実際の Mesh Stream の形式と対応付ける
            D3D12_SHADER_DESC desc{};
            if (FAILED(reflection.GetDesc(&desc)))
                return FailMessage("Failed to get shader description for required vertex streams");

            // VS 入力を検証し、対応する Stream を集める
            for (UINT index = 0; index < desc.InputParameters; ++index)
            {
                // 入力パラメータの取得
                D3D12_SIGNATURE_PARAMETER_DESC parameter{};
                if (FAILED(reflection.GetInputParameterDesc(index, &parameter)))
                    return FailMessage("Failed to get input parameter description for required vertex streams");

                // SystemValueTypeが定義されている場合はSV_Positionなどのシステム値であり、MeshStreamとは対応しない
                if (parameter.SystemValueType != D3D_NAME_UNDEFINED)
                    continue;

                const MeshInput* input = nullptr;
                for (const auto& candidate : meshInputs)
                {
                    // SemanticNameが一致するか確認(大文字小文字を区別しない)
                    if (_stricmp(parameter.SemanticName, candidate.m_name) == 0)
                    {
                        input = &candidate;
                        break;
                    }
                }

                if (!input)
                    return FailMessage("Vertex input semantic [ " + std::string(parameter.SemanticName) + " ] is not supported");

                if (parameter.SemanticIndex != 0)
                    return FailMessage("Vertex input semantic [ " + std::string(parameter.SemanticName) + " ] has a non-zero semantic index, which is not supported");

                if (parameter.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32)
                    return FailMessage("Vertex input semantic [ " + std::string(parameter.SemanticName) + " ] has a component type that is not float32, which is not supported");

                if (parameter.Mask != input->mask)
                    return FailMessage("Vertex input semantic [ " + std::string(parameter.SemanticName) + " ] has a mask that does not match the expected format");

                // NORMAL と TANGENT はどちらも同じ Stream を要求する
                if (std::ranges::find(streams, input->m_stream) == streams.end())
                    streams.push_back(input->m_stream);
            }

            return true;
        }

        // DXC の出力 Blob を CPU Asset が所有するバイト列へコピーする
        void CopyBytecode(IDxcBlob& bytecode, std::vector<std::byte>& out)
        {
            const auto* begin = static_cast<const std::byte*>(bytecode.GetBufferPointer());
            out.assign(begin, begin + bytecode.GetBufferSize());
        }

    }

    bool DXMaterialShaderCompiler::Compile(const std::filesystem::path& sourcePath,
        const ParsedMaterialShader& parsed, Result& out, std::string& error, const std::filesystem::path& builtinRoot)
    {
        // エラー報告用のラムダ。呼び出し元に false を返す
        const auto fail = [&error](std::string_view message)
        {
            error = message;
            return false;
        };

        // コンパイル前に対応している Pass の形式か確認する
        for (const ParsedMaterialShaderPass& pass : parsed.passes)
        {
            // GBuffer Pass はまだ実装していない
            if (pass.passDesc.info.renderType == RenderType::GBuffer)
                return fail("GBuffer Pass compilation is not implemented");

            // ShadingModel はまだどの Pass でも使えない
            if (pass.shadingModel != "None")
                return fail("MaterialShader Pass does not support ShadingModel yet");
        }

        // 全 Stage に同じ構造体を生成し、既定値を密な StructuredBuffer 配置で書く
        Result compiled;
        auto& layout = compiled.instanceLayout;
        auto declarations = GeneratePropertyDeclarations(parsed.properties);
        const auto name = parsed.instanceStructName.empty()
            ? std::string_view("_HestiaInstanceData") : std::string_view(parsed.instanceStructName);
        declarations += "struct " + std::string(name) + " { row_major float4x4 worldMatrix;";
        for (const auto& field : parsed.instanceFields)
        {
            const auto id = Material::MakePropertyID(field.name);
            if (std::ranges::find(layout.fields, id, &InstanceFieldDesc::id) != layout.fields.end())
                return fail("colliding instance property IDs");
            const auto size = std::visit([](const auto& value) -> uint32_t
            {
                return std::is_same_v<std::decay_t<decltype(value)>, bool> ? 4u : sizeof(value);
            }, field.defaultValue);
            // Root SRV に使える StructuredBuffer は最大 2048 バイト
            if (layout.stride + size > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES)
                return fail("instance stride exceeds the StructuredBuffer limit");

            layout.fields.push_back({ id, field.name, field.defaultValue, layout.stride, size });
            layout.stride += size;
            declarations += " " + field.hlslType + " " + field.name + ";";
        }
        declarations += " };\nStructuredBuffer<" + std::string(name) + "> Instances : register(t0);\n";
        declarations += "static uint __hestia_instanceID;\n";
        layout.defaultTemplate.resize(layout.stride);
        const auto world = Matrix4x4::Identity();
        std::memcpy(layout.defaultTemplate.data(), &world, sizeof(world));
        for (const auto& field : layout.fields)
            WriteInstanceField(layout.defaultTemplate.data() + field.offset, field.defaultValue);

        // 生成した宣言を共有 HLSL の前に置き、Property 定義を Reflection 統合の初期値にする
        const std::string sharedSource = declarations + parsed.sharedHlsl + "\n";
        compiled.properties.reserve(parsed.properties.size());
        for (const ParsedMaterialShaderProperty& property : parsed.properties)
            compiled.properties.push_back(property.desc);

        // DXC のインスタンスは初回の呼び出しで作成し、以降の Compile で再利用する。スレッドセーフではないため、Compile はメインスレッドからだけ呼ぶ（Asset の読み込みはメインスレッドで行う）
        static DXCCompiler compiler;
        if (!compiler.Initialize())
            return fail("could not initialize DXC");

        // Pass ごとに VS／PS をコンパイルし、ReflectionをShader共通レイアウトに統合する
        compiled.passes.reserve(parsed.passes.size());
        for (const ParsedMaterialShaderPass& pass : parsed.passes)
        {
            const std::string passSource = sharedSource + pass.hlsl;
            CompiledShaderStage vertex;
            CompiledShaderStage pixel;
            bool forwardToPixel = false;
            if (!pass.pixelEntry.empty())
            {
                // PS の Reflection を先に読み、ID が必要な場合にだけ VS から供給する
                auto psSource = passSource;
                if (!InsertInstanceId(psSource, pass.pixelEntry, false, false))
                    return fail("pixel entry must be defined directly in the .matsh HLSL");
                if (!compiler.Compile(sourcePath, psSource, pass.pixelEntry, L"ps_6_6", pixel, builtinRoot))
                    return fail("could not compile pixel entry '" + pass.pixelEntry + "'");
                bool declared = false;
                forwardToPixel = UsesInstanceId(*pixel.reflection.Get(), declared);
                // 宣言だけで読まれない ID は VS から供給しないため、挿入なしで PS を作り直す
                if (declared && !forwardToPixel)
                {
                    pixel = {};
                    if (!compiler.Compile(sourcePath, passSource, pass.pixelEntry, L"ps_6_6", pixel, builtinRoot))
                        return fail("could not remove unused pixel instance ID");
                }
            }

            // VS へ ID の受け取りを挿入し、PS が使う場合だけ出力へ渡す
            auto vsSource = passSource;
            if (!InsertInstanceId(vsSource, pass.vertexEntry, true, forwardToPixel))
                return fail("vertex entry must be defined directly in the .matsh HLSL");
            if (!compiler.Compile(sourcePath, vsSource, pass.vertexEntry, L"vs_6_6", vertex, builtinRoot))
                return fail("could not compile vertex entry '" + pass.vertexEntry + "'");

            MaterialShaderPass passDesc = pass.passDesc;
            auto& pipeline = passDesc.pipeline;
            if (!CollectRequiredVertexStreams(*vertex.reflection.Get(), pipeline.requiredVertexStreams))
                return fail("Pass vertex inputs do not match the Mesh streams");

            // Stage ごとに実際のストライドを照合し、空や背景の Shader を識別する
            if (!VerifyInstanceBinding(*vertex.reflection.Get(), layout.stride, compiled.usesInstances) ||
                (pixel.reflection &&
                    !VerifyInstanceBinding(*pixel.reflection.Get(), layout.stride, compiled.usesInstances)))
                return fail("incompatible Instances binding or StructuredBuffer stride");

            if (!MergeMaterialReflection(*vertex.reflection.Get(), compiled.properties, compiled.constantBufferSize) ||
                (pixel.reflection &&
                    !MergeMaterialReflection(*pixel.reflection.Get(), compiled.properties, compiled.constantBufferSize)))
                return fail("incompatible material bindings or constant buffer layout");

            // 検証を通った Stage の DXIL を Pass 記述へコピーする
            CopyBytecode(*vertex.bytecode.Get(), pipeline.vertexShader);
            if (pixel.bytecode)
                CopyBytecode(*pixel.bytecode.Get(), pipeline.pixelShader);
            compiled.passes.push_back(std::move(passDesc));
        }

        // 全Passのコンパイルに成功してから結果を返す
        out = std::move(compiled);
        error.clear();
        return true;
    }
}
