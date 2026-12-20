/*=============================================================================

 File   : GameCodeGenerator.cpp
 Desc   : Script Assetの.cppからC++ソースとGUID付きScript登録を生成する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "Engine/Include/Asset/AssetMetadata.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WindowsHeaders.h"
#include "ScriptGeneration.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <process.h>
#include <regex>
#include <sstream>
#include <unordered_set>

namespace
{
    using Path = std::filesystem::path;

    // 更新判定に使うファイルの最終書き込み時刻とサイズ
    struct FileStamp
    {
        uint64_t time;      // FILETIME の 100ns 単位
        uint64_t size;

        bool operator==(const FileStamp&) const = default;
    };

    // キャッシュに保存する Script 1件分の解析結果
    struct CachedScript
    {
        FileStamp source{};
        FileStamp meta{};
        std::string type;               // 名前空間修飾を含む Script 型名
        Hestia::AssetGuid guid;
        bool hasFields = false;         // SERIALIZE メンバを持ち、フィールド操作を生成する
    };

    // Asset ルートからの UTF-8 相対パスで引く。パス順で保存する
    using ScriptCache = std::map<std::string, CachedScript>;

    // SERIALIZE で指定された Script メンバ
    struct ScriptField
    {
        std::string name;
        std::string options;            // SERIALIZE の括弧内。生成コードの初期化子へそのまま埋め込む
    };

    // 解析中の Script 1件分の入力と生成に使う情報
    struct ScriptSource
    {
        Path path;                      // Asset ルートを前に付けた Script .cpp のパス
        CachedScript record;
        std::string header;             // HEADER ブロックの C++。解析後は SERIALIZE(...) を空白に置き換える
        std::string source;             // SOURCE ブロックの C++
        std::vector<ScriptField> fields;
        size_t classEnd = 0;            // header 内で Script クラスを閉じる '}' の位置
        size_t headerLine = 0;          // HEADER ブロック先頭の元ファイル行。#line に使う
        size_t sourceLine = 0;          // SOURCE ブロック先頭の元ファイル行。#line に使う
        bool needsOutput = true;        // false ならキャッシュ済みの出力と解析結果を再利用する
    };

    // パス付きのエラーを MSBuild が認識する形式で出力し、false を返す
    bool ReportError(const Path& path, std::string_view error)
    {
        std::cerr << std::format("{}: error: {}\n", Hestia::PathToUtf8(path), error);
        return false;
    }

    // 名前空間修飾を含む C++ 型名として妥当か確認する
    bool IsScriptType(const std::string& name)
    {
        static const std::regex syntax("(::)?[A-Za-z_][A-Za-z_0-9]*(::[A-Za-z_][A-Za-z_0-9]*)*");
        return std::regex_match(name, syntax);
    }

    // 前後の空白・タブ・CR を除く
    std::string_view Trim(std::string_view text)
    {
        const size_t first = text.find_first_not_of(" \r\t");
        if (first == std::string_view::npos)
            return {};

        return text.substr(first, text.find_last_not_of(" \r\t") - first + 1);
    }

    // 1行を読み、先頭の BOM と行末の CR を除いて行番号を進める
    bool ReadLine(std::istream& input, std::string& line, size_t& lineNumber)
    {
        if (!std::getline(input, line))
            return false;

        ++lineNumber;
        if (lineNumber == 1 && line.starts_with("\xef\xbb\xbf"))
            line.erase(0, 3);
        if (line.ends_with('\r'))
            line.pop_back();
        return true;
    }

    // 空行を飛ばして次のディレクティブ行を読む
    bool ReadDirective(std::istream& input, size_t& lineNumber, std::string& line)
    {
        while (ReadLine(input, line, lineNumber))
        {
            if (!Trim(line).empty())
                return true;
        }
        return false;
    }

    // 終了ディレクティブまでの C++ 行を body へ集める。別のディレクティブが現れたら失敗
    bool ReadBlock(std::istream& input, size_t& lineNumber, std::string_view end,
        size_t& firstLine, std::string& body)
    {
        // 最初のC++行を記録し、診断を元ファイルの行へ戻せるようにする
        firstLine = lineNumber + 1;
        std::string line;
        while (ReadLine(input, line, lineNumber))
        {
            const auto directive = Trim(line);
            if (directive == end)
                return true;
            if (directive == "HEADER_BEGIN" || directive == "HEADER_END" ||
                directive == "SOURCE_BEGIN" || directive == "SOURCE_END")
                return false;

            body += line;
            body += '\n';
        }
        return false;
    }

    // 修飾名から末尾のクラス名を取り出す
    std::string_view ClassName(std::string_view qualifiedName)
    {
        const auto separator = qualifiedName.rfind("::");
        return separator == std::string_view::npos ? qualifiedName : qualifiedName.substr(separator + 2);
    }

    // HEADER から Script クラス直下の SERIALIZE メンバを集め、クラス末尾の位置を記録する
    bool ReadScriptFields(ScriptSource& script)
    {
        // 元の位置を維持したまま、コメントとリテラルを構造の解析対象から外す
        static const std::regex ignored(
            R"lexer(R"([^ ()\\\t\r\n]{0,16})\([\s\S]*?\)\1"|//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')lexer");
        auto syntax = script.header;
        for (std::sregex_iterator it(script.header.begin(), script.header.end(), ignored), end; it != end; ++it)
            std::fill_n(syntax.begin() + it->position(), it->length(), ' ');
        static const std::regex marker(R"(\bSERIALIZE\s*\()");
        if (!std::regex_search(syntax, marker))
            return true;

        // SERIALIZE があるときだけ Script クラスの宣言を探す
        const std::regex declaration(std::format(R"(\b(?:class|struct)\s+{}\b[^;{{]*\{{)",
            ClassName(script.record.type)));
        std::smatch type;
        if (!std::regex_search(syntax, type, declaration))
            return ReportError(script.path, "Could not find the Script class for SERIALIZE");

        // クラス本体の括弧の深さを追い、直下の SERIALIZE だけをメンバとして受け付ける
        std::unordered_set<std::string> names;
        std::size_t depth = 1;
        const auto classBegin = static_cast<size_t>(type.position() + type.length());
        const std::sregex_iterator end;
        auto next = std::sregex_iterator(syntax.begin() + classBegin, syntax.end(), marker);
        std::size_t markerPosition = next == end ? syntax.size() : classBegin + next->position();
        for (size_t index = classBegin; index < syntax.size(); ++index)
        {
            if (syntax[index] == '{')
                ++depth;
            else if (syntax[index] == '}' && --depth == 0)
            {
                script.classEnd = index;
                script.record.hasFields = !script.fields.empty();
                return true;
            }
            else if (index == markerPosition)
            {
                if (depth != 1)
                    return ReportError(script.path, "SERIALIZE must precede a Script member declaration");

                // 属性の括弧を読み、宣言の初期化子より前にある最後の識別子を使う
                const auto open = index + next->length() - 1;
                size_t close = open + 1;
                size_t parentheses = 1;
                for (; close < syntax.size(); ++close)
                {
                    if (syntax[close] == '(')
                        ++parentheses;
                    else if (syntax[close] == ')' && --parentheses == 0)
                        break;
                }
                if (close == syntax.size())
                    return ReportError(script.path, "Expected closing parenthesis for SERIALIZE");

                const auto declarationEnd = syntax.find_first_of("=;{}", close + 1);
                const auto member = Trim(std::string_view(syntax).substr(close + 1, declarationEnd - close - 1));
                static const std::regex memberName(R"(\s+([A-Za-z_][A-Za-z_0-9]*)$)");
                std::match_results<std::string_view::const_iterator> match;
                if (declarationEnd == std::string::npos ||
                    !std::regex_search(member.begin(), member.end(), match, memberName))
                    return ReportError(script.path, "Expected one Script member after SERIALIZE");

                // 名前の重複を拒否して記録し、コンパイラに渡す header から SERIALIZE(...) を消す
                // 改行は残し、#line で対応付けた行番号をずらさない
                const auto name = match[1].str();
                if (!names.insert(name).second)
                    return ReportError(script.path, "Duplicate SERIALIZE member " + name);
                script.fields.push_back({ name, std::string(Trim(
                    std::string_view(script.header).substr(open + 1, close - open - 1))) });
                for (auto position = index; position <= close; ++position)
                {
                    if (script.header[position] != '\n')
                        script.header[position] = ' ';
                }

                index = close;
                ++next;
                markerPosition = next == end ? syntax.size() : classBegin + next->position();
            }
        }
        return ReportError(script.path, "Expected closing brace for Script class");
    }

    // SERIALIZE メンバの名前索引と読み書き関数の定義を生成する
    std::string GenerateFieldAccess(const ScriptSource& script)
    {
        std::string_view type = script.record.type;
        if (type.starts_with("::"))
            type.remove_prefix(2);

        // 一つの名前索引を個別読み書きと宣言順の列挙で共用する
        std::string indices;
        std::string readCases;
        std::string writeCases;
        for (size_t index = 0; index < script.fields.size(); ++index)
        {
            const auto& field = script.fields[index];
            indices += std::format("    {{ \"{}\", {} }},\n", field.name, index);
            readCases += std::format("    case {}:\n"
                "        return {{ name, InspectorFieldKindOf<decltype(this->{})>(), {{ {} }},\n"
                "            SerializeScriptField(this->{}), GameAssetTypeOf<decltype(this->{})>() }};\n",
                index, field.name, field.options, field.name, field.name);
            writeCases += std::format("    case {}:\n    {{\n"
                "        std::optional<decltype(this->{})> decoded = "
                "DeserializeScriptField<decltype(this->{})>(value);\n"
                "        if (decoded)\n        {{\n"
                "            this->{} = std::move(*decoded);\n"
                "            return true;\n        }}\n"
                "        break;\n    }}\n", index, field.name, field.name, field.name);
        }

        return std::format(R"cpp(
namespace
{{
const std::unordered_map<std::string_view, std::size_t> hestiaScriptFields{{
{0}}};
}}

std::optional<Hestia::ScriptFieldValue> {1}::ReadSerializedField(std::string_view name) const
{{
    const auto field = hestiaScriptFields.find(name);
    if (field == hestiaScriptFields.end())
        return std::nullopt;
    return ReadSerializedFieldByIndex(field->first, field->second);
}}

std::vector<Hestia::ScriptFieldValue> {1}::ReadAllSerializedFields() const
{{
    std::vector<Hestia::ScriptFieldValue> fields(hestiaScriptFields.size());
    for (const auto& [name, index] : hestiaScriptFields)
        fields[index] = ReadSerializedFieldByIndex(name, index);
    return fields;
}}

Hestia::ScriptFieldValue {1}::ReadSerializedFieldByIndex(std::string_view name, std::size_t index) const
{{
    using Hestia::InspectorFieldKindOf;
    using Hestia::InspectorMode;
    using HestiaGame::Detail::GameAssetTypeOf;
    using HestiaGame::Detail::SerializeScriptField;
    switch (index)
    {{
{2}    }}
    std::unreachable();
}}

bool {1}::WriteSerializedField(std::string_view name, const Hestia::SerializedValue& value)
{{
    const auto field = hestiaScriptFields.find(name);
    if (field == hestiaScriptFields.end())
        return false;

    using HestiaGame::Detail::DeserializeScriptField;
    switch (field->second)
    {{
{3}    }}
    return false;
}}
)cpp", indices, type, readCases, writeCases);
    }

    // Script .cpp のディレクティブとブロックを読み、メタデータの GUID とフィールドを得る
    bool ReadScript(ScriptSource& script)
    {
        const auto path = Hestia::PathToUtf8(script.path);
        std::ifstream input(script.path, std::ios::binary);
        size_t lineNumber = 0;
        const auto fail = [&](std::string_view message)
        {
            std::cerr << std::format("{}({}): error: {}\n", path, lineNumber, message);
            return false;
        };
        if (!input)
            return fail("Could not open Script .cpp");

        // 通常はファイル名を型名に使い、先頭に型指定がある場合だけ上書きする
        std::string line;
        if (!ReadDirective(input, lineNumber, line))
            return fail("Expected HEADER_BEGIN or SCRIPT_TYPE(Type)");

        auto& typeName = script.record.type;
        typeName = Hestia::PathToUtf8(script.path.stem());
        const auto typeLine = Trim(line);
        if (typeLine != "HEADER_BEGIN")
        {
            constexpr std::string_view typeDirective = "SCRIPT_TYPE";
            if (!typeLine.starts_with(typeDirective))
                return fail("Expected HEADER_BEGIN or SCRIPT_TYPE(Type)");

            const auto type = Trim(typeLine.substr(typeDirective.size()));
            if (type.size() < 2 || type.front() != '(' || type.back() != ')')
                return fail("Expected SCRIPT_TYPE(Type)");

            typeName = Trim(type.substr(1, type.size() - 2));
            if (!ReadDirective(input, lineNumber, line))
                return fail("Expected HEADER_BEGIN after SCRIPT_TYPE");
        }

        // ディレクティブだけを検証し、ブロック内のC++はコンパイラに渡す
        if (!IsScriptType(typeName))
            return fail("Invalid Script type name; use a C++ identifier as the filename or specify SCRIPT_TYPE(Type)");

        if (Trim(line) != "HEADER_BEGIN" ||
            !ReadBlock(input, lineNumber, "HEADER_END", script.headerLine, script.header))
            return fail("Expected matching HEADER_BEGIN and HEADER_END");
        if (!ReadDirective(input, lineNumber, line) || Trim(line) != "SOURCE_BEGIN" ||
            !ReadBlock(input, lineNumber, "SOURCE_END", script.sourceLine, script.source))
            return fail("Expected matching SOURCE_BEGIN and SOURCE_END");
        if (ReadDirective(input, lineNumber, line) || input.bad())
            return fail("Unexpected input after SOURCE_END");

        // 登録に使う GUID を .meta から読む
        Hestia::AssetInfo metadata;
        std::string error;
        if (!Hestia::AssetMetadata::Read(script.path, metadata, error))
            return fail(error);

        script.record.guid = metadata.guid;
        return ReadScriptFields(script);
    }

    // 内容が変わった場合だけ、一時ファイル経由で生成ファイルを置き換える
    bool WriteChanged(const Path& path, const std::string& content)
    {
        // 同じ生成内容ではタイムスタンプを維持し、C++の再コンパイルを避ける
        std::ifstream previous(path, std::ios::binary);
        if (previous)
        {
            const std::string previousContent((std::istreambuf_iterator<char>(previous)), {});
            if (previousContent == content)
                return true;
            previous.close();
        }

        // 読み込み側から途中の内容が見えないよう、同じフォルダで置き換える
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error)
            return ReportError(path, error.message());

        auto temporary = path;
        temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << content;
        output.close();
        if (output && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
            return true;

        std::filesystem::remove(temporary, error);
        return ReportError(path, "Could not replace generated file");
    }

    // ファイルの更新時刻とサイズを読む。存在しない場合とフォルダは nullopt
    std::optional<FileStamp> ReadFileStamp(const Path& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
            (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return std::nullopt;

        return FileStamp{
            (uint64_t{data.ftLastWriteTime.dwHighDateTime} << 32) | data.ftLastWriteTime.dwLowDateTime,
            (uint64_t{data.nFileSizeHigh} << 32) | data.nFileSizeLow
        };
    }

    // キャッシュを再利用できる条件を表す見出し行を作る。作れない場合は空
    std::string CacheIdentity(const Path& assets)
    {
        // 生成器自身の再ビルドを検出するため、実行ファイルの時刻とサイズを含める
        wchar_t module[32768];  // Windows の拡張パスの最大長
        const auto length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
        if (length == 0 || length == std::size(module))
            return {};

        const auto executable = ReadFileStamp(module);
        if (!executable)
            return {};

        // 実行ファイルや生成コードに含むAsset絶対パスが変われば全件を再解析する
        return std::format("HESTIA_SCRIPT_CACHE 2 {} {} {}", executable->time, executable->size,
            Hestia::PathToUtf8(assets));
    }

    // 見出しが一致するキャッシュを読む。不整合があれば全件を再解析させるため空を返す
    ScriptCache ReadCache(const Path& path, const std::string& identity)
    {
        std::ifstream input(path, std::ios::binary);
        std::string line;
        if (identity.empty() || !std::getline(input, line) || line != identity)
            return {};

        // 1行1件を読み、形式の不一致や重複があれば全体を破棄する
        ScriptCache cache;
        while (std::getline(input, line))
        {
            std::istringstream record(line);
            std::string key;
            std::string guid;
            CachedScript script;
            if (!(record >> std::quoted(key) >> script.source.time >> script.source.size
                >> script.meta.time >> script.meta.size >> script.type >> guid >> script.hasFields) ||
                !(record >> std::ws).eof() || key.empty() || !IsScriptType(script.type))
                return {};

            script.guid = Hestia::AssetMetadata::ParseGuid(guid);
            if (!script.guid || !cache.emplace(std::move(key), std::move(script)).second)
                return {};
        }
        if (input.bad())
            return {};

        return cache;
    }

    // 解析結果のキャッシュを見出し付きで書き出す
    bool WriteCache(const Path& path, const std::string& identity, const ScriptCache& cache)
    {
        // パス順で保存し、登録順だけの変更でキャッシュを書き換えない
        std::ostringstream manifest;
        manifest << identity << '\n';
        for (const auto& [relative, record] : cache)
        {
            manifest << std::quoted(relative) << ' '
                << record.source.time << ' ' << record.source.size << ' '
                << record.meta.time << ' ' << record.meta.size << ' '
                << record.type << ' ' << Hestia::AssetMetadata::FormatGuid(record.guid)
                << ' ' << record.hasFields << '\n';
        }

        return WriteChanged(path, manifest.str());
    }

    // 型名の重複判定に使う、HestiaGame 修飾を除いた名前を返す
    std::string_view ScriptTypeKey(std::string_view type)
    {
        // HestiaGame内の型は、短い名前と明示的な修飾を同じ名前として検証する
        constexpr std::string_view gameScope = "HestiaGame::";
        if (type.starts_with("::HestiaGame::"))
            type.remove_prefix(2);
        if (type.starts_with(gameScope))
            type.remove_prefix(gameScope.size());
        return type;
    }

    // Script の相対パスから、出力先に対する生成ヘッダーの相対パスを作る
    Path GeneratedHeader(const Path& script)
    {
        auto header = Path("Scripts") / script;
        return header.replace_extension(".generated.h");
    }

    // 準備方式に応じて MetaTool で Script の .meta を補完する
    bool PrepareMetadata(const Path& assets, std::span<const Path> inputs, ScriptMetadataPreparation metadata)
    {
        if (metadata == ScriptMetadataPreparation::Existing)
            return true;

        // 監視中は登録されたScriptに不足メタデータがあるときだけAssetsを走査する
        if (metadata == ScriptMetadataPreparation::Missing && std::ranges::none_of(inputs, [&](const Path& input)
        {
            const auto path = assets / input;
            return ReadFileStamp(path) && !ReadFileStamp(Path(path).concat(L".meta"));
        }))
            return true;

        constexpr wchar_t tool[] = L"Tools\\MetaTool\\MetaTool.exe";
        const wchar_t* arguments[] = {tool, L"--ext", L".cpp", nullptr};
        return _wspawnv(_P_WAIT, tool, arguments) == 0 ||
            ReportError(tool, "MetaTool failed. Build MetaTool in Release|x64 before generating Game scripts");
    }

    // 登録対象に含まれない生成ファイルを出力先から削除する
    bool RemoveObsoleteOutputs(const Path& output, const ScriptPaths& expected)
    {
        // キャッシュを作り直した場合も専用出力先を照合すれば削除済みのScriptを判定できる
        const auto scripts = output / "Scripts";
        std::error_code error;
        const bool exists = std::filesystem::exists(scripts, error);
        if (error)
            return ReportError(scripts, error.message());
        if (!exists)
            return true;

        std::filesystem::recursive_directory_iterator file(scripts, error);
        const std::filesystem::recursive_directory_iterator end;
        while (!error && file != end)
        {
            const auto& path = file->path();
            const auto& name = path.native();
            if ((name.ends_with(L".generated.h") || name.ends_with(L".generated.cpp")) &&
                !expected.contains(path) && file->is_regular_file(error))
            {
                std::filesystem::remove(path, error);
            }
            if (!error)
                file.increment(error);
        }
        return !error || ReportError(scripts, error.message());
    }

    // Asset ルート配下を指す相対の .cpp パスか確認する
    bool IsScriptPath(const Path& relative)
    {
        return !relative.empty() && !relative.has_root_path() && *relative.begin() != L".." &&
            Hestia::ToLowerAscii(Hestia::PathToUtf8(relative.extension())) == ".cpp";
    }

    // 1行1件の Script 相対パス一覧を読む
    bool ReadInputList(const Path& path, std::vector<Path>& inputs)
    {
        std::ifstream list(path, std::ios::binary);
        if (!list)
            return ReportError(path, "Could not open input list");

        std::string line;
        size_t lineNumber = 0;
        while (ReadLine(list, line, lineNumber))
        {
            const auto name = Trim(line);
            if (name.empty())
                continue;

            auto relative = Hestia::PathFromUtf8(name).lexically_normal();
            if (!IsScriptPath(relative))
            {
                std::cerr << std::format("{}({}): error: Expected an Asset-relative .cpp path\n",
                    Hestia::PathToUtf8(path), lineNumber);
                return false;
            }
            inputs.push_back(std::move(relative));
        }
        return !list.bad() || ReportError(path, "Could not read input list");
    }

    // Game DLL の入力記録ファイルのパスを作る
    Path GameBuildRecordPath(Path binary)
    {
        return binary.replace_extension(L".inputs");
    }

    // path が directory 配下にあるかを大文字小文字を区別せずに判定する
    bool IsWithin(const Path& path, const Path& directory)
    {
        const auto& name = path.native();
        const auto& prefix = directory.native();
        return name.size() > prefix.size() && name[prefix.size()] == L'\\' &&
            CompareStringOrdinal(name.data(), static_cast<int>(prefix.size()), prefix.data(),
                static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
    }

    // MSBuild の tracking log から、ビルドで読み込まれた入力パスを集める
    bool ReadTrackedInputs(const Path& log, ScriptPaths& inputs)
    {
        // VC++ の tracking log は UTF-16LE。^ 行にもリンクに渡した入力が載る
        std::ifstream input(log, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), {});
        if (!bytes.starts_with("\xff\xfe") || bytes.size() % sizeof(wchar_t) != 0)
            return false;

        // BOM を除いた本文から、改行と '|' で区切られたパスを集める
        std::wstring contents(bytes.size() / sizeof(wchar_t) - 1, L'\0');
        std::memcpy(contents.data(), bytes.data() + sizeof(wchar_t), bytes.size() - sizeof(wchar_t));
        for (size_t start = 0; start < contents.size();)
        {
            if (contents[start] == L'^')
                ++start;
            const auto end = contents.find_first_of(L"\r\n|", start);
            if (start != end)
                inputs.emplace(Path(contents.substr(start, end - start)).lexically_normal());
            start = end == std::wstring::npos ? contents.size() : end + 1;
        }
        return !contents.empty();
    }

    // Game DLL のビルドに使った入力の時刻とサイズを記録する。失敗時は記録を更新しない
    bool RecordGameBuild(const Path& binary, const Path& list, const Path& logs, const Path& generated)
    {
        // ビルド開始時に書き込まれた記録ファイルの時刻を開始時刻として使う
        const auto recordPath = GameBuildRecordPath(binary);
        const auto started = ReadFileStamp(recordPath);
        const auto output = ReadFileStamp(binary);
        if (!started || !output)
            return false;

        // 入力一覧と、コンパイラ・リンカが実際に読んだファイルを合わせる
        ScriptPaths inputs;
        std::ifstream input(list, std::ios::binary);
        std::string line;
        size_t lineNumber = 0;
        while (ReadLine(input, line, lineNumber))
        {
            if (!line.empty())
                inputs.emplace(Hestia::PathFromUtf8(line).lexically_normal());
        }
        if (inputs.empty() || input.bad() ||
            !ReadTrackedInputs(logs / L"CL.read.1.tlog", inputs) ||
            !ReadTrackedInputs(logs / L"link.read.1.tlog", inputs))
            return false;

        // ビルド中に更新された入力があれば、DLL と一致しないため記録しない
        const auto intermediate = list.parent_path().lexically_normal();
        const auto generatedRoot = generated.lexically_normal();
        std::ostringstream record;
        record << "HESTIA_GAME_BUILD 1\n" << output->time << ' ' << output->size << '\n';
        for (const auto& path : inputs)
        {
            // 中間生成物は DLL の有効性に影響しない。生成ソースは次回照合の対象に残す
            if (IsWithin(path, intermediate))
                continue;
            const auto stamp = ReadFileStamp(path);
            if (!stamp || (stamp->time > started->time && !IsWithin(path, generatedRoot)))
                return false;

            record << stamp->time << ' ' << stamp->size << ' ' <<
                std::quoted(Hestia::PathToUtf8(path)) << '\n';
        }
        return WriteChanged(recordPath, record.str());
    }

    // 記録した DLL と入力がすべて変わっていなければ true
    bool IsGameBuildCurrent(const Path& binary)
    {
        std::ifstream input(GameBuildRecordPath(binary), std::ios::binary);
        std::string header;
        FileStamp expected{};
        if (!std::getline(input, header) || header != "HESTIA_GAME_BUILD 1" ||
            !(input >> expected.time >> expected.size) || ReadFileStamp(binary) != expected)
            return false;

        // 同じ入力が揃っているときだけ MSBuild を省く
        std::string path;
        size_t count = 0;
        while (input >> std::ws && !input.eof())
        {
            if (!(input >> expected.time >> expected.size >> std::quoted(path)) ||
                ReadFileStamp(Hestia::PathFromUtf8(path)) != expected)
                return false;
            ++count;
        }
        return count != 0 && input.eof() && !input.bad();
    }
}

bool ScriptPathLess::operator()(const Path& left, const Path& right) const
{
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
}

bool GenerateScripts(const ScriptGenerationPaths& paths, std::span<const Path> inputs,
    ScriptMetadataPreparation metadata, const ScriptPaths& changed)
{
    const auto started = std::chrono::steady_clock::now();

    // 監視とビルドの間で、メタデータ補完から出力の確定までを直列化する
    std::unique_ptr<void, decltype(&CloseHandle)> lock(nullptr, CloseHandle);
    if (!paths.cache.empty())
    {
        std::error_code error;
        std::filesystem::create_directories(paths.cache.parent_path(), error);
        if (error)
            return ReportError(paths.cache, error.message());

        const auto lockPath = paths.cache.parent_path() / "ScriptGeneration.lock";
        const auto handle = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return ReportError(lockPath, "Could not open generation lock");

        lock.reset(handle);
        OVERLAPPED range{};
        if (!LockFileEx(lock.get(), LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &range))
            return ReportError(lockPath, "Could not acquire generation lock");
    }

    // 入力パスを確認し、生成先が同じになる重複登録もここで拒否する
    ScriptPaths inputPaths;
    for (const auto& relative : inputs)
    {
        if (!IsScriptPath(relative))
            return ReportError(relative, "Expected an Asset-relative .cpp path");
        if (!inputPaths.insert(relative).second)
            return ReportError(relative, "Duplicate Script path");
    }
    if (!PrepareMetadata(paths.assets, inputs, metadata))
        return false;

    // 変更がないScriptは出力と登録情報を再利用し、重複は登録対象全体で検証する
    const auto identity = paths.cache.empty() ? std::string{} : CacheIdentity(paths.assets);
    const auto cache = ReadCache(paths.cache, identity);
    std::vector<ScriptSource> scripts;
    scripts.reserve(inputs.size());
    std::unordered_set<std::string> types;
    std::unordered_set<Hestia::AssetGuid, Hestia::AssetGuid::Hash> guids;
    for (const auto& relative : inputs)
    {
        auto& script = scripts.emplace_back();
        script.path = paths.assets / relative;
        const auto metaPath = Path(script.path).concat(L".meta");
        const auto source = ReadFileStamp(script.path);
        if (!source)
            return ReportError(script.path, "Could not find Script .cpp");
        const auto meta = ReadFileStamp(metaPath);
        if (!meta)
            return ReportError(metaPath, "Could not find Script metadata");

        auto& record = script.record;
        record.source = *source;
        record.meta = *meta;
        const auto previous = cache.find(Hestia::PathToUtf8(relative));
        if (previous != cache.end() && previous->second.source == *source &&
            previous->second.meta == *meta && !changed.contains(relative))
        {
            auto header = paths.output / GeneratedHeader(relative);
            if (ReadFileStamp(header) && ReadFileStamp(header.replace_extension(".cpp")))
            {
                record = previous->second;
                script.needsOutput = false;
            }
        }

        if (script.needsOutput && !ReadScript(script))
            return false;
        if (!types.emplace(ScriptTypeKey(record.type)).second || !guids.insert(record.guid).second)
            return ReportError(script.path, "Duplicate Script type or GUID");
    }

    // 個別の生成コードと現在の登録順を反映し、全出力が揃ってからキャッシュを確定する
    // 失敗時はキャッシュを消し、不揃いの出力を次回に再利用しない
    const auto invalidateCache = [&]()
    {
        if (!paths.cache.empty())
        {
            std::error_code error;
            std::filesystem::remove(paths.cache, error);
            if (error)
                ReportError(paths.cache, error.message());
        }
        return false;
    };

    std::string includes = "#include \"GameCore/Include/Runtime/GameSetup.h\"\n"
        "#include \"GameCore/Include/Runtime/World.h\"\n#include <type_traits>\n";
    std::string registrations;
    ScriptPaths expected;
    ScriptCache updatedCache;
    for (size_t index = 0; index < scripts.size(); ++index)
    {
        auto& script = scripts[index];
        const auto& record = script.record;
        const auto& relative = inputs[index];
        const auto header = GeneratedHeader(relative);
        auto source = header;
        source.replace_extension(".cpp");
        if (script.needsOutput)
        {
            const auto original = Hestia::PathToUtf8(script.path);
            std::string headerIncludes;
            std::string sourceIncludes;
            std::string fieldAccess;
            // SERIALIZE があればクラス末尾へフィールド操作の宣言を挿入し、#line で元ファイルの行へ戻す
            if (record.hasFields)
            {
                headerIncludes = "#include \"GameCore/Include/Runtime/SerializeController.h\"\n";
                sourceIncludes = "#include \"Engine/Include/Serialize/SerializeFields.h\"\n"
                    "#include <unordered_map>\n#include <utility>\n";
                const auto closingLine = script.headerLine + std::count(script.header.begin(),
                    script.header.begin() + script.classEnd, '\n');
                script.header.insert(script.classEnd, std::format(
                    "\nprivate:\n"
                    "    friend struct ::HestiaGame::Detail::SerializeController;\n"
                    "    std::optional<Hestia::ScriptFieldValue> ReadSerializedField(std::string_view name) const;\n"
                    "    std::vector<Hestia::ScriptFieldValue> ReadAllSerializedFields() const;\n"
                    "    bool WriteSerializedField(std::string_view name, const Hestia::SerializedValue& value);\n"
                    "    Hestia::ScriptFieldValue ReadSerializedFieldByIndex(std::string_view name, std::size_t index) const;\n"
                    "#line {} \"{}\"\n", closingLine, original));
                fieldAccess = std::format("\n#line 1 \"{}\"\n{}", Hestia::PathToUtf8(source), GenerateFieldAccess(script));
            }
            if (!WriteChanged(paths.output / header, std::format("#pragma once\n{}#line {} \"{}\"\n{}",
                    headerIncludes, script.headerLine, original, script.header)) ||
                !WriteChanged(paths.output / source, std::format("#include \"{}\"\n{}#line {} \"{}\"\n{}{}",
                    Hestia::PathToUtf8(header.filename()), sourceIncludes, script.sourceLine, original,
                    script.source, fieldAccess)))
                return invalidateCache();
        }

        // 登録関数へ include と GUID 付きの RegisterScript を追加する
        includes += std::format("#include \"{}\"\n", Hestia::PathToUtf8(header));
        const auto controller = record.hasFields ? std::format(
            ", &Detail::SerializeController::Read<{0}>, &Detail::SerializeController::ReadAll<{0}>,"
            " &Detail::SerializeController::Write<{0}>", record.type) : std::string{};
        registrations += std::format("        // GUID: {}\n"
            "        static_assert(std::is_default_constructible_v<{}>, "
            "\"Scene Script must be default constructible\");\n"
            "        if (!World::RegisterScript<{}>(Hestia::AssetGuid{{ {{ 0x{:016x}ull, 0x{:016x}ull }} }}, \"{}\"{}))\n"
            "            return false;\n", Hestia::AssetMetadata::FormatGuid(record.guid), record.type, record.type,
            record.guid.words[0], record.guid.words[1], ClassName(record.type), controller);
        if (!paths.cache.empty())
        {
            expected.insert(paths.output / header);
            expected.insert(paths.output / source);
            updatedCache.emplace(Hestia::PathToUtf8(relative), std::move(script.record));
        }
    }

    // 登録関数を書き出し、不要な出力を削除してからキャッシュを保存する
    const auto setup = includes + "\nnamespace HestiaGame::Setup\n{\n    bool RegisterScripts()\n    {\n" +
        registrations + "        return true;\n    }\n}\n";
    if (!WriteChanged(paths.output / "GameSetup.generated.cpp", setup))
        return invalidateCache();
    if (!paths.cache.empty() &&
        (!RemoveObsoleteOutputs(paths.output, expected) || !WriteCache(paths.cache, identity, updatedCache)))
        return invalidateCache();

    // 監視モードでも生成が完了した時点で表示する
    const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - started;
    std::cout << std::format("GameCodeGenerator: Script generation took {:.2f} ms\n", elapsed.count()) << std::flush;
    return true;
}

int wmain(int argc, wchar_t* argv[])
{
    // Game DLL の最新判定と入力記録は、Engine と MSBuild から呼ばれる
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-build")
        return IsGameBuildCurrent(argv[2]) ? 0 : 1;
    if (argc == 6 && std::wstring_view(argv[1]) == L"--record-build")
    {
        if (!RecordGameBuild(argv[2], argv[3], argv[4], argv[5]))
            std::cout << "GameCodeGenerator: Game build inputs could not be recorded; the next Play will check with MSBuild\n";
        return 0;
    }

    // Project ルートで起動し、既定の Asset・出力・キャッシュのパスで監視または生成する
    const auto root = std::filesystem::current_path();
    const ScriptGenerationPaths projectPaths{
        root / "Assets", root / "GeneratedScript", root / "Cache" / "GameCodeGenerator" / "ScriptInputs.cache"
    };
    std::vector<Path> inputs;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--watch")
        return WatchScripts(projectPaths);
    if (argc == 3 && std::wstring_view(argv[1]) == L"--project")
    {
        return ReadInputList(argv[2], inputs) &&
            GenerateScripts(projectPaths, inputs, ScriptMetadataPreparation::Scan) ? 0 : 1;
    }
    // パスを直接指定する生成では、キャッシュとメタデータの補完を使わない
    if (argc == 4)
    {
        return ReadInputList(argv[2], inputs) &&
            GenerateScripts({argv[1], argv[3], {}}, inputs, ScriptMetadataPreparation::Existing) ? 0 : 1;
    }

    std::cerr << "Usage: GameCodeGenerator --watch | --project <input-list> | "
        "<asset-root> <input-list> <output-directory> | --check-build <dll> | "
        "--record-build <dll> <input-list> <tracking-directory> <generated-directory>\n";
    return 2;
}
