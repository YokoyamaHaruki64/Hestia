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

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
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

        bool IsDigit(char c) { return c >= '0' && c <= '9'; }

        bool IsIdentifierStart(char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

        bool IsWordCharacter(char c) { return IsIdentifierStart(c) || IsDigit(c) || c == '.' || c == '+' || c == '-'; }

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

        // Properties と [InstancedStruct] に書ける型の名前。大文字と小文字は区別しない
        const std::pair<std::string_view, MaterialPropertyValue> VALUE_TYPES[] = {
            { "bool", false }, { "int", std::int32_t{} }, { "float", 0.0f }, { "range", 0.0f },
            { "float2", Vector2{} }, { "float3", Vector3{} }, { "float4", Vector4{} },
            { "vector2", Vector2{} }, { "vector3", Vector3{} }, { "vector4", Vector4{} },
            { "color", Color{} }, { "hdrcolor", HDRColor{} },
            { "float3x3", Matrix3x3{} }, { "float4x4", Matrix4x4{} },
            { "matrix3x3", Matrix3x3{} }, { "matrix4x4", Matrix4x4{} },
            { "texture2d", AssetHandle<Texture>{} }, { "2d", AssetHandle<Texture>{} },
        };

        // 次の字句を 1 つ先に読みながら、構文を順に読む
        class Parser
        {
        public:
            Parser(std::string_view source, std::string& error)
                : m_source(source), m_error(error), m_token(ReadToken(source, 0))
            {
            }

            bool ReadFile(ShaderFile& file);

        private:
            // エラーを記録して false を返す
            bool Fail(const Token& token, std::string_view reason);
            void Advance() { m_token = ReadToken(m_source, m_token.End()); }
            std::size_t GetLine(std::size_t offset) const { return std::ranges::count(m_source.substr(0, offset), '\n') + 1; }

            // text と一致すれば読み進める。Expect は一致しなければエラーにする
            bool Consume(std::string_view text);
            bool Expect(std::string_view text);

            bool ReadIdentifier(std::string& out, std::string_view expected);
            bool ReadString(std::string& out);
            template<class T> bool ReadNumber(T& out);
            template<std::size_t Count> bool ReadTuple(std::array<float, Count>& out);

            // 型の名前を読み、value をその型の 0 にする
            bool ReadType(MaterialPropertyValue& value, std::string_view& type);
            // value の型で既定値を読む。Texture は名前を読む
            bool ReadValue(MaterialPropertyValue& value, std::string& textureName);

            // 設定と HLSL の並びを } まで読む。file は、ファイル全体の範囲を読むときだけ渡す
            bool ReadBlock(ShaderBlock& block, ShaderFile* file);
            bool ReadProperties(std::vector<MaterialPropertyDesc>& properties);
            bool ReadInstanceStruct(ShaderFile& file);
            bool ReadTextures(std::vector<ShaderTexture>& textures);
            bool ReadSetting(std::vector<ShaderSetting>& settings);
            bool ReadHlsl(ShaderBlock& block);
            // 入口の #pragma の行なら block へ記録し、isEntry を true にする
            bool ReadEntry(std::string_view line, std::size_t lineOffset, ShaderBlock& block, bool& isEntry);

            std::string_view m_source;
            std::string& m_error;
            Token m_token;
        };

        bool Parser::Fail(const Token& token, std::string_view reason)
        {
            m_error = FormatShaderError(GetLine(token.offset),
                token.kind == TokenKind::Invalid ? "unterminated comment or quoted string" : reason);
            return false;
        }

        bool Parser::Consume(std::string_view text)
        {
            if (m_token.text != text)
                return false;
            Advance();
            return true;
        }

        bool Parser::Expect(std::string_view text)
        {
            return Consume(text) || Fail(m_token, "expected '" + std::string(text) + "'");
        }

        bool Parser::ReadIdentifier(std::string& out, std::string_view expected)
        {
            if (!IsIdentifier(m_token.text))
                return Fail(m_token, "expected " + std::string(expected));
            out = m_token.text;
            Advance();
            return true;
        }

        bool Parser::ReadString(std::string& out)
        {
            if (m_token.kind != TokenKind::Quoted)
                return Fail(m_token, "expected a double-quoted string");

            // 囲みを外し、\" と \\ を元の文字に戻す
            const auto text = m_token.text.substr(1, m_token.text.size() - 2);
            out.clear();
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                if (text[index] == '\\' && index + 1 < text.size() && (text[index + 1] == '\\' || text[index + 1] == '"'))
                    ++index;
                out.push_back(text[index]);
            }
            Advance();
            return true;
        }

        template<class T>
        bool Parser::ReadNumber(T& out)
        {
            // from_chars が受け付けない、先頭の + と末尾の f を外す
            auto text = m_token.text;
            if (text.starts_with('+') && !text.starts_with("+-"))
                text.remove_prefix(1);
            if (std::is_same_v<T, float> && (text.ends_with('f') || text.ends_with('F')))
                text.remove_suffix(1);

            const auto* end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, out);
            if (m_token.kind != TokenKind::Word || result.ec != std::errc{} || result.ptr != end ||
                !std::isfinite(static_cast<float>(out)))
                return Fail(m_token, "invalid numeric literal");
            Advance();
            return true;
        }

        template<std::size_t Count>
        bool Parser::ReadTuple(std::array<float, Count>& out)
        {
            for (std::size_t index = 0; index < Count; ++index)
            {
                if (!Expect(index == 0 ? "(" : ",") || !ReadNumber(out[index]))
                    return false;
            }
            return Expect(")");
        }

        bool Parser::ReadType(MaterialPropertyValue& value, std::string_view& type)
        {
            type = m_token.text;
            const auto found = std::ranges::find_if(VALUE_TYPES, [&](const auto& candidate)
            {
                return std::ranges::equal(candidate.first, type, {}, {}, [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
            });
            if (found == std::end(VALUE_TYPES))
                return Fail(m_token, "unsupported property type '" + std::string(type) + "'");
            value = found->second;
            Advance();
            return true;
        }

        bool Parser::ReadValue(MaterialPropertyValue& value, std::string& textureName)
        {
            return std::visit([&]<class T>(T& item)
            {
                if constexpr (std::is_same_v<T, bool>)
                {
                    item = Consume("true");
                    return item || Consume("false") || Fail(m_token, "expected 'true' or 'false'");
                }
                else if constexpr (std::is_same_v<T, std::int32_t> || std::is_same_v<T, float>)
                    return ReadNumber(item);
                else if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                    return ReadString(textureName);
                else
                {
                    // 残りの型は、書いた順の float だけでできている
                    static_assert(std::is_trivially_copyable_v<T>);
                    std::array<float, sizeof(T) / sizeof(float)> values;
                    if (!ReadTuple(values))
                        return false;
                    std::memcpy(&item, values.data(), sizeof(T));
                    return true;
                }
            }, value);
        }

        bool Parser::ReadFile(ShaderFile& file)
        {
            // MaterialShader "name" { ... } の後には何も書けない
            if (!ReadIdentifier(file.kind, "a shader kind such as MaterialShader"))
                return false;
            const Token name = m_token;
            if (!ReadString(file.root.name))
                return false;
            if (file.root.name.empty())
                return Fail(name, file.kind + " name is empty");
            file.root.line = GetLine(name.offset);
            return ReadBlock(file.root, &file) &&
                (m_token.kind == TokenKind::End || Fail(m_token, "unexpected token after the " + file.kind + " block"));
        }

        bool Parser::ReadBlock(ShaderBlock& block, ShaderFile* file)
        {
            if (!Expect("{"))
                return false;
            while (!Consume("}"))
            {
                bool succeeded = false;
                if (m_token.text == "HLSL_BEGIN" || m_token.text == "SHARED_HLSL_BEGIN")
                    succeeded = ReadHlsl(block);
                else if (file && Consume("Properties"))
                    succeeded = ReadProperties(file->properties);
                else if (file && Consume("Textures"))
                    succeeded = ReadTextures(file->textures);
                else if (file && Consume("["))
                    succeeded = ReadInstanceStruct(*file);
                else if (file && m_token.text == "Pass")
                {
                    // Pass の名前は省略できる。識別子でも文字列でも書ける
                    auto& pass = file->passes.emplace_back();
                    pass.line = GetLine(m_token.offset);
                    Advance();
                    succeeded = (m_token.text == "{" || (m_token.kind == TokenKind::Quoted ? ReadString(pass.name) :
                        ReadIdentifier(pass.name, "a Pass name"))) && ReadBlock(pass, nullptr);
                }
                else
                    succeeded = ReadSetting(block.settings);
                if (!succeeded)
                    return false;
            }
            return true;
        }

        bool Parser::ReadProperties(std::vector<MaterialPropertyDesc>& properties)
        {
            // _Name ("表示名", 型) = 既定値 の並び。末尾の ; は省略できる
            if (!Expect("{"))
                return false;
            while (!Consume("}"))
            {
                const Token start = m_token;
                MaterialPropertyDesc property;
                std::string_view type;
                if (!ReadIdentifier(property.name, "a property identifier"))
                    return false;
                if (std::ranges::contains(properties, property.name, &MaterialPropertyDesc::name))
                    return Fail(start, "duplicate property name '" + property.name + "'");
                if (!Expect("(") || !ReadString(property.displayName) || !Expect(",") || !ReadType(property.defaultValue, type))
                    return false;

                // Range は値の型を float のままにして、入力欄に使う範囲も持つ
                if (type.starts_with('R') || type.starts_with('r'))
                {
                    std::array<float, 2> range;
                    if (!ReadTuple(range))
                        return false;
                    if (range[0] > range[1])
                        return Fail(start, "Range minimum exceeds its maximum");
                    property.range = range;
                }
                if (!Expect(")") || !Expect("=") || !ReadValue(property.defaultValue, property.defaultTexture))
                    return false;
                Consume(";");
                properties.push_back(std::move(property));
            }
            return true;
        }

        bool Parser::ReadInstanceStruct(ShaderFile& file)
        {
            // [InstancedStruct] struct Name { 型 名前 = 既定値; ... };
            const Token start = m_token;
            if (!Expect("InstancedStruct") || !Expect("]") || !Expect("struct"))
                return false;
            if (!file.instanceStructName.empty())
                return Fail(start, "duplicate InstancedStruct");
            if (!ReadIdentifier(file.instanceStructName, "an instance struct name") || !Expect("{"))
                return false;

            while (!Consume("}"))
            {
                // HLSL の構造体にそのまま書ける型だけを使える
                const Token typeToken = m_token;
                ShaderInstanceField field;
                std::string_view type;
                if (!ReadType(field.defaultValue, type) || type != GetHlslType(field.defaultValue))
                    return Fail(typeToken, "unsupported instance field type");

                const Token name = m_token;
                if (!ReadIdentifier(field.name, "an instance field identifier"))
                    return false;
                if (field.name == "worldMatrix")
                    return Fail(name, "the engine uses the reserved worldMatrix field");
                if (std::ranges::contains(file.instanceFields, field.name, &ShaderInstanceField::name))
                    return Fail(name, "duplicate instance field name");

                std::string unused;
                if ((Consume("=") && !ReadValue(field.defaultValue, unused)) || !Expect(";"))
                    return false;
                file.instanceFields.push_back(std::move(field));
            }
            Consume(";");
            return true;
        }

        bool Parser::ReadTextures(std::vector<ShaderTexture>& textures)
        {
            // Name (1/2, RGBA16Float) の並び
            if (!Expect("{"))
                return false;
            while (!Consume("}"))
            {
                const Token start = m_token;
                ShaderTexture texture{ .line = GetLine(start.offset) };
                std::int32_t numerator = 1;
                std::int32_t divisor = 1;
                if (!ReadIdentifier(texture.name, "a texture name") || !Expect("(") || !ReadNumber(numerator) ||
                    (Consume("/") && !ReadNumber(divisor)))
                    return false;
                if (numerator != 1 || divisor < 1)
                    return Fail(start, "texture size must be 1 or 1/N of the screen");
                texture.divisor = static_cast<std::uint32_t>(divisor);
                if (!Expect(",") || !ReadIdentifier(texture.format, "a texture format") || !Expect(")"))
                    return false;
                Consume(";");
                textures.push_back(std::move(texture));
            }
            return true;
        }

        bool Parser::ReadSetting(std::vector<ShaderSetting>& settings)
        {
            const Token start = m_token;
            ShaderSetting setting{ .line = GetLine(start.offset) };
            if (!ReadIdentifier(setting.key, "a setting or a block"))
                return false;
            if (std::ranges::contains(settings, setting.key, &ShaderSetting::key))
                return Fail(start, "duplicate setting '" + setting.key + "'");
            if (!Expect("="))
                return false;
            do
            {
                if (m_token.kind != TokenKind::Word)
                    return Fail(m_token, "expected a setting value");
                setting.values.emplace_back(m_token.text);
                Advance();
            } while (Consume(","));
            settings.push_back(std::move(setting));
            return Expect(";");
        }

        bool Parser::ReadHlsl(ShaderBlock& block)
        {
            // HLSL の中身は解釈せず、行の先頭に書かれた終わりの印と、入口の #pragma だけを探す
            const Token begin = m_token;
            const std::string_view endMarker = begin.text == "HLSL_BEGIN" ? "HLSL_END" : "SHARED_HLSL_END";
            if (block.hasHlsl)
                return Fail(begin, "duplicate HLSL block");
            block.hasHlsl = true;

            for (auto offset = begin.End(); offset < m_source.size();)
            {
                const auto next = std::min(m_source.find('\n', offset), m_source.size() - 1) + 1;
                const auto line = m_source.substr(offset, next - offset);
                const auto indent = std::min(line.find_first_not_of(" \t"), line.size());
                const auto content = line.substr(indent);
                if (content.starts_with(endMarker) &&
                    (content.size() == endMarker.size() || !IsWordCharacter(content[endMarker.size()])))
                {
                    m_token = ReadToken(m_source, offset + indent + endMarker.size());
                    return true;
                }

                bool isEntry = false;
                if (content.starts_with('#') && !ReadEntry(line, offset, block, isEntry))
                    return false;
                block.hlsl += isEntry ? std::string_view("\n") : line;
                offset = next;
            }
            return Fail(begin, "expected '" + std::string(endMarker) + "' at the beginning of a line");
        }

        bool Parser::ReadEntry(std::string_view line, std::size_t lineOffset, ShaderBlock& block, bool& isEntry)
        {
            // DSL が扱わない pragma は、HLSL のものとしてそのまま残す
            constexpr std::array<std::string_view, 7> STAGES{ "vertex", "pixel", "surface", "screen",
                "direct", "indirect_diffuse", "indirect_specular" };
            const auto pragma = ReadToken(line, ReadToken(line, 0).End());
            const auto stage = ReadToken(line, pragma.End());
            isEntry = pragma.text == "pragma" && std::ranges::contains(STAGES, stage.text);
            if (!isEntry)
                return true;

            const auto function = ReadToken(line, stage.End());
            const Token position{ TokenKind::Word, {}, lineOffset };
            if (!IsIdentifier(function.text) || ReadToken(line, function.End()).kind != TokenKind::End)
                return Fail(position, "expected one function name after '#pragma " + std::string(stage.text) + "'");
            if (!block.FindEntry(stage.text).empty())
                return Fail(position, "duplicate '#pragma " + std::string(stage.text) + "'");
            block.entries.push_back({ std::string(stage.text), std::string(function.text), GetLine(lineOffset) });
            return true;
        }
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
        ShaderFile file;
        error.clear();
        if (!Parser(source, error).ReadFile(file))
            return false;
        out = std::move(file);
        return true;
    }

    bool FindShaderFunction(std::string_view hlsl, std::string_view name, ShaderFunction& out)
    {
        // 関数の外にある「型 名前(引数) {」の並びを定義とみなす
        int braces = 0;
        Token previous;
        std::size_t attributes = std::string_view::npos;
        for (auto token = ReadToken(hlsl, 0); token.kind != TokenKind::End && token.kind != TokenKind::Invalid;
            previous = token, token = ReadToken(hlsl, token.End()))
        {
            if (token.text == "{")
                ++braces;
            else if (token.text == "}")
                --braces;
            if (token.text == "}" || token.text == ";")
                attributes = std::string_view::npos;
            else if (braces == 0 && token.text == "[" && !IsIdentifier(previous.text) && attributes == std::string_view::npos)
                attributes = token.offset;
            if (braces != 0 || token.text != name || !IsIdentifier(previous.text))
                continue;
            const auto open = ReadToken(hlsl, token.End());
            if (open.text != "(")
                continue;

            // 引数ごとに、セマンティクス・配列・既定値より前の最後の識別子を名前とみなす
            ShaderFunction function;
            std::string_view argument;
            bool named = false;
            int depth = 1;
            auto parameter = ReadToken(hlsl, open.End());
            for (; parameter.kind != TokenKind::End && parameter.kind != TokenKind::Invalid;
                parameter = ReadToken(hlsl, parameter.End()))
            {
                const auto text = parameter.text;
                named |= depth == 1 && (text == ":" || text == "=" || text == "[");
                if (depth == 1 && text == ":" &&
                    _stricmp(std::string(ReadToken(hlsl, parameter.End()).text).c_str(), "SV_InstanceID") == 0)
                    function.instanceID = argument;
                if (text == "(" || text == "<" || text == "[")
                    ++depth;
                else if (text == ")" || text == ">" || text == "]")
                    --depth;
                else if (depth == 1 && !named && IsIdentifier(text))
                    argument = text;

                if (depth == 0 || (depth == 1 && text == ","))
                {
                    if (!argument.empty() && argument != "void")
                    {
                        function.arguments += (function.argumentCount++ == 0 ? "" : ", ") + std::string(argument);
                        function.parameters = hlsl.substr(open.End(), parameter.offset - open.End());
                    }
                    argument = {};
                    named = false;
                    if (depth == 0)
                        break;
                }
            }

            // 戻り値のセマンティクスの後に本体がなければ、宣言か呼び出しなので読み飛ばす
            auto body = ReadToken(hlsl, parameter.End());
            if (body.text == ":")
            {
                const auto semantic = ReadToken(hlsl, body.End());
                function.semantic = semantic.text;
                body = ReadToken(hlsl, semantic.End());
            }
            if (body.text != "{")
                continue;
            function.returnType = previous.text;
            if (attributes < previous.offset)
                function.attributes = hlsl.substr(attributes, previous.offset - attributes);
            out = std::move(function);
            return true;
        }
        return false;
    }
}
