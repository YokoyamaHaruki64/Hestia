/*=============================================================================

 File   : ShaderCompiler.h
 Desc   : HLSL を DXC でコンパイルする関数を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SHADER_COMPILER_H_
#define _SHADER_COMPILER_H_

#include <d3d12shader.h>
#include <wrl/client.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Hestia
{
    struct ShaderCompileDesc
    {
        std::filesystem::path path;                         // 診断に出す名前。同じフォルダーを include の起点にする
        std::string_view source;
        std::string_view entry;
        const wchar_t* target = L"cs_6_6";
        std::vector<std::filesystem::path> includeFolders;  // path のフォルダーの次に探す場所
    };

    struct CompiledShader
    {
        std::vector<std::byte> bytecode;
        Microsoft::WRL::ComPtr<ID3D12ShaderReflection> reflection;
    };

    /// @brief HLSL を DXC でコンパイルする。警告はログに出す
    /// @param error 失敗したときの、DXC の診断
    /// @pre メインスレッドから呼ぶ。DXC のインスタンスを使い回すため、同時には使えない
    bool CompileShader(const ShaderCompileDesc& desc, CompiledShader& out, std::string& error);
}

#endif // _SHADER_COMPILER_H_
