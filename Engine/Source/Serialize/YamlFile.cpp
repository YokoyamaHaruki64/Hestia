/*=============================================================================

 File   : YamlFile.cpp
 Desc   : Assetで共有するYAMLのファイル入出力と値変換

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Serialize/YamlFile.h"
#include "Asset/AssetMetadata.h"
#include "Utility/Include/RapidYamlIO.h"
#include "Utility/Include/StringUtils.h"

#include <charconv>
#include <cmath>
#include <limits>

namespace Hestia
{
    std::optional<ryml::Tree> YamlReader::Read(const std::filesystem::path& path, std::string& error)
    {
        // 構文エラーは Asset の読み込み失敗として呼び出し元へ返す
        ryml::Tree tree;
        if (!ReadYamlFile(path, tree, error))
            return std::nullopt;
        return tree;
    }

    std::optional<SerializedValue> ReadYamlValue(ryml::ConstNodeRef node)
    {
        if (!node.readable())
            return std::nullopt;

        // GUID は YAML の map で文字列と区別する
        if (node.is_seq())
        {
            SerializedValue::Array items;
            items.reserve(node.num_children());
            for (const auto child : node.children())
            {
                auto item = ReadYamlValue(child);
                if (!item)
                    return std::nullopt;
                items.push_back(std::move(*item));
            }
            return SerializedValue{ std::move(items) };
        }
        // guid キーだけを持つ map は GUID、それ以外の map は名前と値の組として受け付ける
        if (node.is_map())
        {
            const auto guid = node.find_child("guid");
            if (node.num_children() == 1 && guid.readable() && guid.has_val())
            {
                const auto ref = AssetMetadata::ParseGuid(YamlView(guid.val()));
                return ref ? std::optional{ SerializedValue{ ref } } : std::nullopt;
            }

            SerializedValue::Map fields;
            for (const auto child : node.children())
            {
                auto item = ReadYamlValue(child);
                if (!item)
                    return std::nullopt;
                fields.push_back({ std::string(YamlView(child.key())), std::move(*item) });
            }
            return SerializedValue{ std::move(fields) };
        }

        // スカラーは null を空 GUID、引用符付きを文字列とし、それ以外は bool・整数・浮動小数の順に試す
        if (!node.has_val())
            return std::nullopt;
        if (node.val_is_null())
            return SerializedValue{ AssetGuid{} };

        const auto text = YamlView(node.val());
        if (node.is_val_quoted())
            return SerializedValue{ std::string(text) };
        if (text == "true" || text == "false")
            return SerializedValue{ text == "true" };

        int64_t signedValue = 0;
        uint64_t unsignedValue = 0;
        double floatingValue = 0;
        if (ReadYamlNumber(text, signedValue))
            return SerializedValue{ signedValue };
        if (ReadYamlNumber(text, unsignedValue))
            return SerializedValue{ unsignedValue };
        if (ReadYamlNumber(text, floatingValue))
            return SerializedValue{ floatingValue };
        // from_chars が扱わない YAML の無限大と NaN 表記。どれにも当たらなければ文字列とする
        if (text == ".inf" || text == "-.inf")
            return SerializedValue{ text.front() == '-' ? -std::numeric_limits<double>::infinity() :
                std::numeric_limits<double>::infinity() };
        if (text == ".nan")
            return SerializedValue{ std::numeric_limits<double>::quiet_NaN() };
        return SerializedValue{ std::string(text) };
    }

    namespace
    {
        // 保存値の型ごとに、ReadYamlValue で読み戻せる表記で書き込む
        struct WriteYamlValueVisitor
        {
            ryml::NodeRef node;     // 書き込み先。Tree が所有する

            void operator()(const SerializedValue::Array& items)
            {
                node |= ryml::SEQ | ryml::FLOW_SL;
                for (const auto& element : items)
                    std::visit(WriteYamlValueVisitor{ node.append_child() }, element.value);
            }
            void operator()(const SerializedValue::Map& fields)
            {
                node |= ryml::MAP | ryml::FLOW_SL;
                for (const auto& field : fields)
                    std::visit(WriteYamlValueVisitor{ node[node.tree()->to_arena(ryml::to_csubstr(field.name))] }, field.value.value);
            }
            void operator()(const std::string& item)
            {
                node.save(ryml::csubstr(item.data(), item.size()), ryml::VAL_DQUO);
            }
            void operator()(bool item) { node.set_val(item ? "true" : "false"); }
            void operator()(int64_t item) { node.save(item); }
            void operator()(uint64_t item) { node.save(item); }

            void operator()(const AssetGuid& item)
            {
                // 空の GUID は null、それ以外は文字列と区別するため { guid: ... } の map で書く
                if (!item)
                {
                    node.set_val("null");
                    return;
                }

                node |= ryml::MAP | ryml::FLOW_SL;
                node["guid"].save(ryml::to_csubstr(AssetMetadata::FormatGuid(item)));
            }

            void operator()(double item)
            {
                // 指数表記で精度を保ち、整数に見える値も浮動小数として保存する
                if (std::isnan(item))
                    node.set_val(".nan");
                else if (std::isinf(item))
                    node.set_val(std::signbit(item) ? "-.inf" : ".inf");
                else
                {
                    char buffer[32];
                    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), item,
                        std::chars_format::scientific);
                    node.save(ryml::csubstr(buffer, static_cast<size_t>(result.ptr - buffer)));
                }
            }
        };
    }

    void WriteYamlValue(ryml::NodeRef node, const SerializedValue& value)
    {
        std::visit(WriteYamlValueVisitor{ node }, value.value);
    }
}
