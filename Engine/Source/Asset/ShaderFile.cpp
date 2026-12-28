/*=============================================================================

 File   : ShaderFile.cpp
 Desc   : シェーダーの DSL の構文を読む。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/ShaderFile.h"

#include "Asset/PropertyLayout.h"
#include "Utility/Include/StringUtils.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <regex>
#include <type_traits>
#include <utility>

namespace Hestia
{
    namespace
    {
        enum class TokenKind
        {
            End,
            Invalid,    // コメントか文字列が閉じていない
            Word,       // 識別子か数値。符号と小数点も含む
            Quoted,     // " で囲まれた文字列
            Symbol      // 1 文字の記号
        };

        struct Token
        {
            TokenKind kind = TokenKind::End;
            std::string_view text;          // 元のソースを指す
            std::size_t offset = 0;         // 元のソースの先頭からのバイト位置

            std::size_t End() const { return offset + text.size(); }
        };

        // Properties と [InstancedStruct] に書ける型の名前と、その型の 0。大文字と小文字は区別しない
        const std::map<std::string_view, MaterialPropertyValue> VALUE_TYPES = {
            { "bool", false }, { "int", std::int32_t{} }, { "float", 0.0f }, { "range", 0.0f },
            { "float2", Vector2{} }, { "float3", Vector3{} }, { "float4", Vector4{} },
            { "vector2", Vector2{} }, { "vector3", Vector3{} }, { "vector4", Vector4{} },
            { "color", Color{} }, { "hdrcolor", HDRColor{} },
            { "float3x3", Matrix3x3{} }, { "float4x4", Matrix4x4{} },
            { "matrix3x3", Matrix3x3{} }, { "matrix4x4", Matrix4x4{} },
            { "texture2d", AssetHandle<Texture>{} }, { "2d", AssetHandle<Texture>{} },
        };

        // 識別子と数値に使える文字を見分ける
        bool IsDigit(char c) { return c >= '0' && c <= '9'; }
        bool IsIdentifierStart(char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
        bool IsWordCharacter(char c) { return IsIdentifierStart(c) || IsDigit(c) || c == '.' || c == '+' || c == '-'; }

        // 関数や変数の名前に使える文字列か
        bool IsIdentifier(std::string_view text)
        {
            return !text.empty() && IsIdentifierStart(text.front()) &&
                std::ranges::all_of(text, [](char c) { return IsIdentifierStart(c) || IsDigit(c); });
        }

        // offset から先の最初の字句を返す。空白とコメントは飛ばす
        Token ReadToken(std::string_view source, std::size_t offset)
        {
            for (;;)
            {
                offset = std::min(source.find_first_not_of(" \t\r\n\f\v", offset), source.size());
                const auto rest = source.substr(offset);
                if (rest.starts_with("//"))
                    offset = std::min(source.find('\n', offset), source.size());
                else if (rest.starts_with("/*"))
                {
                    const auto end = source.find("*/", offset + 2);
                    if (end == std::string_view::npos)
                        return { TokenKind::Invalid, rest, offset };
                    offset = end + 2;
                }
                else
                    break;
            }
            if (offset == source.size())
                return { TokenKind::End, {}, offset };

            auto end = offset + 1;
            if (source[offset] == '"')
            {
                while (end < source.size() && source[end] != '"' && source[end] != '\n')
                    end += source[end] == '\\' ? 2 : 1;
                if (end >= source.size() || source[end] != '"')
                    return { TokenKind::Invalid, source.substr(offset), offset };
                return { TokenKind::Quoted, source.substr(offset, end + 1 - offset), offset };
            }
            if (!IsWordCharacter(source[offset]))
                return { TokenKind::Symbol, source.substr(offset, 1), offset };
            while (end < source.size() && IsWordCharacter(source[end]))
                ++end;
            return { TokenKind::Word, source.substr(offset, end - offset), offset };
        }

        // 次の字句を 1 つ先に読みながら、構文を順に読む。
        // 誤りを見つけたら残りのソースを捨てる。後の読み取りは末尾に着いたものとして終わるので、途中で成否を確かめない
        class Parser
        {
        public:
            explicit Parser(std::string_view source) : m_source(source), m_token(ReadToken(source, 0)) {}

            // 最初に見つけた誤り。なければ空
            const std::string& GetError() const { return m_error; }

            // MaterialShader "name" { ... } を読む。後には何も書けない
            ShaderFile ReadFile()
            {
                ShaderFile file;
                file.kind = ReadIdentifier("a shader kind such as MaterialShader");
                const Token name = m_token;
                file.root.name = ReadString();
                if (file.root.name.empty())
                    Fail(name, file.kind + " name is empty");
                ReadBlock(file.root, &file);
                if (m_token.kind != TokenKind::End)
                    Fail(m_token, "unexpected token after the " + file.kind + " block");
                return file;
            }

        private:
            // 最初の誤りだけを記録し、残りのソースを捨てる
            void Fail(const Token& token, std::string_view reason)
            {
                if (m_error.empty())
                    m_error = FormatShaderError(GetLine(token.offset),
                        token.kind == TokenKind::Invalid ? "unterminated comment or quoted string" : reason);
                m_source = {};
                m_token = {};
            }

            // offset の行番号を返す
            std::size_t GetLine(std::size_t offset) const { return std::ranges::count(m_source.substr(0, offset), '\n') + 1; }

            // 今の字句を返し、次へ進む
            Token Advance() { return std::exchange(m_token, ReadToken(m_source, m_token.End())); }

            // text と一致すれば読み進める
            bool Consume(std::string_view text)
            {
                const bool matched = m_token.text == text;
                if (matched)
                    Advance();
                return matched;
            }

            // text と一致しなければ誤りにする
            void Expect(std::string_view text)
            {
                if (!Consume(text))
                    Fail(m_token, "expected '" + std::string(text) + "'");
            }

            // 並びの終わりの } を読む。誤りを見つけた後も true を返し、繰り返しを抜けさせる
            bool ConsumeEnd() { return Consume("}") || !m_error.empty(); }

            // 識別子を読む。expected は、ここに書くべきものの説明
            std::string ReadIdentifier(std::string_view expected)
            {
                if (!IsIdentifier(m_token.text))
                    Fail(m_token, "expected " + std::string(expected));
                return std::string(Advance().text);
            }

            // " で囲まれた文字列を読み、\" と \\ を元の文字に戻す
            std::string ReadString()
            {
                if (m_token.kind != TokenKind::Quoted)
                    Fail(m_token, "expected a double-quoted string");
                const auto text = Advance().text;
                std::string result;
                for (std::size_t index = 1; index + 1 < text.size(); ++index)
                {
                    if (text[index] == '\\' && (text[index + 1] == '\\' || text[index + 1] == '"'))
                        ++index;
                    result.push_back(text[index]);
                }
                return result;
            }

            // 数値を読む。先頭の + と末尾の f は外す
            template<class T>
            T ReadNumber()
            {
                const Token token = Advance();
                auto text = token.text;
                if (text.starts_with('+') && !text.starts_with("+-"))
                    text.remove_prefix(1);
                if (std::is_same_v<T, float> && (text.ends_with('f') || text.ends_with('F')))
                    text.remove_suffix(1);

                T value{};
                if (!ParseNumber(text, value) || !std::isfinite(static_cast<float>(value)))
                    Fail(token, "invalid numeric literal");
                return value;
            }

            // (1, 2, 3) の形の数値の組を読む
            template<std::size_t Count>
            std::array<float, Count> ReadTuple()
            {
                std::array<float, Count> values;
                for (std::size_t index = 0; index < Count; ++index)
                {
                    Expect(index == 0 ? "(" : ",");
                    values[index] = ReadNumber<float>();
                }
                Expect(")");
                return values;
            }

            // 型の名前を読み、その型の 0 を返す
            MaterialPropertyValue ReadType()
            {
                const Token type = Advance();
                const auto found = VALUE_TYPES.find(ToLowerAscii(type.text));
                if (found != VALUE_TYPES.end())
                    return found->second;
                Fail(type, "unsupported type '" + std::string(type.text) + "'");
                return {};
            }

            // 宣言した型で既定値を読む。Texture は名前を読む
            void ReadDefault(MaterialPropertyDesc& property)
            {
                std::visit([&]<class T>(T& value)
                {
                    if constexpr (std::is_same_v<T, bool>)
                    {
                        value = Consume("true");
                        if (!value && !Consume("false"))
                            Fail(m_token, "expected 'true' or 'false'");
                    }
                    else if constexpr (std::is_same_v<T, std::int32_t> || std::is_same_v<T, float>)
                        value = ReadNumber<T>();
                    else if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                        property.defaultTexture = ReadString();
                    else
                        value = std::bit_cast<T>(ReadTuple<sizeof(T) / sizeof(float)>());   // 残りの型は float だけを並べたもの
                }, property.defaultValue);
            }

            // 設定と HLSL の並びを } まで読む。file は、ファイル全体の範囲を読むときだけ渡す
            void ReadBlock(ShaderBlock& block, ShaderFile* file)
            {
                Expect("{");
                while (!ConsumeEnd())
                {
                    if (m_token.text == "HLSL_BEGIN" || m_token.text == "SHARED_HLSL_BEGIN")
                        ReadHlsl(block);
                    else if (file && Consume("Properties"))
                        ReadProperties(file->properties);
                    else if (file && Consume("Textures"))
                        ReadTextures(file->textures);
                    else if (file && Consume("["))
                        ReadInstanceStruct(*file);
                    else if (file && m_token.text == "Pass")
                    {
                        // Pass の名前は省略できる。識別子でも文字列でも書ける
                        auto& pass = file->passes.emplace_back();
                        pass.line = GetLine(Advance().offset);
                        if (m_token.text != "{")
                            pass.name = m_token.kind == TokenKind::Quoted ? ReadString() : ReadIdentifier("a Pass name");
                        ReadBlock(pass, nullptr);
                    }
                    else
                        ReadSetting(block.settings);
                }
            }

            // _Name ("表示名", 型) = 既定値 の並びを読む。末尾の ; は省略できる
            void ReadProperties(std::vector<MaterialPropertyDesc>& properties)
            {
                Expect("{");
                while (!ConsumeEnd())
                {
                    const Token start = m_token;
                    MaterialPropertyDesc property{ .name = ReadIdentifier("a property identifier") };
                    if (std::ranges::contains(properties, property.name, &MaterialPropertyDesc::name))
                        Fail(start, "duplicate property name '" + property.name + "'");
                    Expect("(");
                    property.displayName = ReadString();
                    Expect(",");

                    // Range は値の型を float のままにして、入力欄に使う範囲も持つ
                    const Token type = m_token;
                    property.defaultValue = ReadType();
                    if (ToLowerAscii(type.text) == "range")
                    {
                        const auto range = ReadTuple<2>();
                        if (range[0] > range[1])
                            Fail(start, "Range minimum exceeds its maximum");
                        property.range = range;
                    }
                    Expect(")");
                    Expect("=");
                    ReadDefault(property);
                    Consume(";");
                    properties.push_back(std::move(property));
                }
            }

            // [InstancedStruct] struct Name { 型 名前 = 既定値; ... }; を読む
            void ReadInstanceStruct(ShaderFile& file)
            {
                if (!file.instanceStructName.empty())
                    Fail(m_token, "duplicate InstancedStruct");
                Expect("InstancedStruct");
                Expect("]");
                Expect("struct");
                file.instanceStructName = ReadIdentifier("an instance struct name");
                Expect("{");
                while (!ConsumeEnd())
                {
                    // HLSL の構造体にそのまま書ける型だけを使える
                    const Token type = m_token;
                    MaterialPropertyDesc field{ .defaultValue = ReadType() };
                    if (type.text != GetHlslType(field.defaultValue))
                        Fail(type, "unsupported instance field type");

                    const Token name = m_token;
                    field.name = ReadIdentifier("an instance field identifier");
                    if (field.name == "worldMatrix")
                        Fail(name, "the engine uses the reserved worldMatrix field");
                    if (std::ranges::contains(file.instanceFields, field.name, &MaterialPropertyDesc::name))
                        Fail(name, "duplicate instance field name");
                    if (Consume("="))
                        ReadDefault(field);
                    Expect(";");
                    file.instanceFields.push_back(std::move(field));
                }
                Consume(";");
            }

            // Name (1/2, RGBA16Float) の並びを読む
            void ReadTextures(std::vector<ShaderTexture>& textures)
            {
                Expect("{");
                while (!ConsumeEnd())
                {
                    const Token start = m_token;
                    ShaderTexture texture{ .name = ReadIdentifier("a texture name"), .line = GetLine(start.offset) };
                    Expect("(");
                    const auto numerator = ReadNumber<std::uint32_t>();
                    if (Consume("/"))
                        texture.divisor = ReadNumber<std::uint32_t>();
                    if (numerator != 1 || texture.divisor == 0)
                        Fail(start, "texture size must be 1 or 1/N of the screen");
                    Expect(",");
                    texture.format = ReadIdentifier("a texture format");
                    Expect(")");
                    Consume(";");
                    textures.push_back(std::move(texture));
                }
            }

            // key = value, value; を読む
            void ReadSetting(std::vector<ShaderSetting>& settings)
            {
                const Token start = m_token;
                ShaderSetting setting{ .key = ReadIdentifier("a setting or a block"), .line = GetLine(start.offset) };
                if (std::ranges::contains(settings, setting.key, &ShaderSetting::key))
                    Fail(start, "duplicate setting '" + setting.key + "'");
                Expect("=");
                do
                {
                    if (m_token.kind != TokenKind::Word)
                        Fail(m_token, "expected a setting value");
                    setting.values.emplace_back(Advance().text);
                } while (Consume(","));
                Expect(";");
                settings.push_back(std::move(setting));
            }

            // HLSL の中身は解釈せず、行の先頭に書かれた終わりの印と、入口の #pragma だけを探す
            void ReadHlsl(ShaderBlock& block)
            {
                const Token begin = m_token;
                const std::string endMarker = begin.text == "HLSL_BEGIN" ? "HLSL_END" : "SHARED_HLSL_END";
                if (!block.hlsl.empty())
                    Fail(begin, "duplicate HLSL block");
                for (auto offset = begin.End(); offset < m_source.size();)
                {
                    const auto next = std::min(m_source.find('\n', offset), m_source.size() - 1) + 1;
                    const auto line = m_source.substr(offset, next - offset);
                    const auto first = ReadToken(line, 0);
                    if (first.text == endMarker)
                    {
                        m_token = ReadToken(m_source, offset + first.End());
                        return;
                    }

                    // 入口の行は空にして残し、後の行の番号を保つ
                    const bool isEntry = first.text == "#" && ReadEntry(line, offset, block);
                    block.hlsl += isEntry ? "\n" : line;
                    offset = next;
                }
                Fail(begin, "expected '" + endMarker + "' at the beginning of a line");
            }

            // 入口の #pragma の行なら、block へ記録して true を返す。ほかの #pragma は HLSL のものとして残す
            bool ReadEntry(std::string_view line, std::size_t lineOffset, ShaderBlock& block)
            {
                constexpr std::array<std::string_view, 7> STAGES{ "vertex", "pixel", "surface", "screen",
                    "direct", "indirect_diffuse", "indirect_specular" };
                const auto pragma = ReadToken(line, ReadToken(line, 0).End());
                const auto stage = ReadToken(line, pragma.End());
                if (pragma.text != "pragma" || !std::ranges::contains(STAGES, stage.text))
                    return false;

                ShaderEntry entry{ .stage = std::string(stage.text), .line = GetLine(lineOffset) };
                const auto function = ReadToken(line, stage.End());
                entry.function = function.text;
                if (!IsIdentifier(entry.function) || ReadToken(line, function.End()).kind != TokenKind::End)
                    Fail({ .offset = lineOffset }, "expected one function name after '#pragma " + entry.stage + "'");
                if (!block.FindEntry(entry.stage).empty())
                    Fail({ .offset = lineOffset }, "duplicate '#pragma " + entry.stage + "'");
                block.entries.push_back(std::move(entry));
                return true;
            }

            std::string_view m_source;
            Token m_token;          // 次に読む字句
            std::string m_error;
        };
    }

    std::string ShaderBlock::FindEntry(std::string_view stage) const
    {
        const auto found = std::ranges::find(entries, stage, &ShaderEntry::stage);
        return found != entries.end() ? found->function : std::string{};
    }

    std::string FormatShaderError(std::size_t line, std::string_view reason)
    {
        return "Line " + std::to_string(line) + ": " + std::string(reason);
    }

    bool ParseShaderFile(std::string_view source, ShaderFile& out, std::string& error)
    {
        if (source.starts_with("\xef\xbb\xbf"))
            source.remove_prefix(3);
        Parser parser(source);
        out = parser.ReadFile();
        error = parser.GetError();
        return error.empty();
    }

    bool FindShaderFunction(std::string_view hlsl, const std::string& name, ShaderFunction& out)
    {
        // コメントを除き、字句の後ろに空白を 1 つずつ置いた形に揃える
        std::string text;
        for (auto token = ReadToken(hlsl, 0); token.kind != TokenKind::End && token.kind != TokenKind::Invalid;
            token = ReadToken(hlsl, token.End()))
            text.append(token.text).push_back(' ');

        // [属性] 型 名前(引数) : 意味 { の並びを定義とみなす。宣言と呼び出しには { が続かない
        std::smatch match;
        const std::regex definition(R"(((?:\[ [^\]]*\] )*)(\w+) )" + name + R"( \( (?:void )?([^;{}]*)\) (: \w+ )?\{)");
        if (!std::regex_search(text, match, definition))
            return false;
        out = { match[1], match[2], match[3], match[4] };

        // 引数の名前は型の後ろにあり、セマンティクス・既定値・配列・次の引数のどれかか、末尾の前に来る
        const std::regex argument(R"([\w>] (\w+) (?=[:=\[,]|$))");
        for (std::sregex_iterator found(out.parameters.begin(), out.parameters.end(), argument), end; found != end; ++found)
            out.arguments += (out.arguments.empty() ? "" : ", ") + found->str(1);
        if (std::regex_search(out.parameters, match, std::regex(R"((\w+) : SV_InstanceID\b)", std::regex::icase)))
            out.instanceID = match[1];
        return true;
    }
}
