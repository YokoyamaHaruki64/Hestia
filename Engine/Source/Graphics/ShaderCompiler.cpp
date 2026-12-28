/*=============================================================================

 File   : ShaderCompiler.cpp
 Desc   : HLSL を DXC でコンパイルし、DXIL と Reflection を取り出す。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/ShaderCompiler.h"

#include <dxcapi.h>

#include "Graphics/DX12Support.h"
#include "Log/Logger.h"

#pragma comment(lib, "dxcompiler.lib")

namespace Hestia
{
    using Microsoft::WRL::ComPtr;

    namespace
    {
        struct DXC
        {
            ComPtr<IDxcUtils> utils;
            ComPtr<IDxcCompiler3> compiler;
            ComPtr<IDxcIncludeHandler> includeHandler;

            DXC()
            {
                CheckDX12Result(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(utils.GetAddressOf())), "Failed to create DXC Utils.");
                CheckDX12Result(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(compiler.GetAddressOf())), "Failed to create DXC.");
                CheckDX12Result(utils->CreateDefaultIncludeHandler(includeHandler.GetAddressOf()), "Failed to create the DXC include handler.");
            }
        };
    }

    bool CompileShader(const ShaderCompileDesc& desc, CompiledShader& out, std::string& error)
    {
        static DXC s_dxc;

        // 行列は行優先で渡す。include は、ソースと同じフォルダーを先に探す
        const std::wstring entry(desc.entry.begin(), desc.entry.end());
        const auto folder = desc.path.parent_path();
        std::vector<LPCWSTR> flags{ L"-Zpr", L"-I", folder.c_str() };
        for (const auto& include : desc.includeFolders)
            flags.insert(flags.end(), { L"-I", include.c_str() });
        ComPtr<IDxcCompilerArgs> args;
        CheckDX12Result(s_dxc.utils->BuildArguments(desc.path.c_str(), entry.c_str(), desc.target, flags.data(),
            static_cast<UINT32>(flags.size()), nullptr, 0, args.GetAddressOf()), "Failed to build DXC arguments.");

        const DxcBuffer input{ desc.source.data(), desc.source.size(), DXC_CP_UTF8 };
        ComPtr<IDxcResult> result;
        CheckDX12Result(s_dxc.compiler->Compile(&input, args->GetArguments(), args->GetCount(), s_dxc.includeHandler.Get(),
            IID_PPV_ARGS(result.GetAddressOf())), "Failed to invoke DXC.");

        // 診断は、失敗ならエラーとして返し、成功なら警告としてログに出す
        HRESULT status = E_FAIL;
        ComPtr<IDxcBlobUtf8> diagnostics;
        result->GetStatus(&status);
        result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(diagnostics.GetAddressOf()), nullptr);
        const std::string message = diagnostics && diagnostics->GetStringLength() > 0 ? diagnostics->GetStringPointer() : "";
        if (FAILED(status))
        {
            error = "could not compile '" + std::string(desc.entry) + "'\n" + message;
            return false;
        }
        if (!message.empty())
            Logger::Warning(message);

        ComPtr<IDxcBlob> bytecode;
        ComPtr<IDxcBlob> reflection;
        CheckDX12Result(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(bytecode.GetAddressOf()), nullptr), "Failed to get DXIL.");
        CheckDX12Result(result->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(reflection.GetAddressOf()), nullptr), "Failed to get shader reflection.");
        const DxcBuffer reflectionData{ reflection->GetBufferPointer(), reflection->GetBufferSize(), 0 };
        CheckDX12Result(s_dxc.utils->CreateReflection(&reflectionData, IID_PPV_ARGS(out.reflection.ReleaseAndGetAddressOf())),
            "Failed to create shader reflection.");
        const auto* begin = static_cast<const std::byte*>(bytecode->GetBufferPointer());
        out.bytecode.assign(begin, begin + bytecode->GetBufferSize());
        return true;
    }
}
