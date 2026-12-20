/*=============================================================================

 File   : MetaTool.cpp
 Desc   : Assetルートを走査し、不足しているメタデータを作成する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "Engine/Include/Asset/AssetMetadata.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#include <iostream>

int wmain(int argc, wchar_t* argv[])
{
    // ダイアログを使わないため親ウィンドウなしで、ファイル操作の失敗を標準エラーへ出す
    Hestia::WinFileSystem::Init(nullptr, [](std::string_view message)
    {
        std::cerr << "MetaTool: " << message << '\n';
    });

    // 拡張子の引数を先に揃え、走査の入力として借用する
    std::vector<std::string> extensions;
    for (int index = 1; index < argc; ++index)
    {
        if (std::wstring_view(argv[index]) != L"--ext" || index + 1 >= argc)
        {
            std::cerr << "Usage: MetaTool [--ext .extension]...\n";
            return 2;
        }
        extensions.push_back(Hestia::PathToUtf8(argv[++index]));
    }

    // カレントディレクトリの Assets を走査し、不足した .meta を作成する。拡張子の指定がなければ全対応拡張子
    std::vector<std::string_view> filter(extensions.begin(), extensions.end());
    std::vector<Hestia::AssetInfo> entries;
    std::vector<std::string> rejected;
    std::vector<std::string> warnings;
    std::string error;
    const bool succeeded = Hestia::AssetMetadata::Scan("Assets", filter, entries, rejected, warnings, error);
    for (const auto& warning : warnings)
        std::cerr << "MetaTool: " << warning << '\n';
    if (!succeeded)
    {
        std::cerr << "MetaTool: " << error << '\n';
        return 1;
    }

    // 除いた項目があれば、残りの .meta は作成したうえで失敗として報告する
    for (const auto& reason : rejected)
        std::cerr << "MetaTool: " << reason << '\n';
    return rejected.empty() ? 0 : 1;
}
