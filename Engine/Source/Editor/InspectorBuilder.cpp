/*=============================================================================

 File   : InspectorBuilder.cpp
 Desc   : Inspector の見出しを作成し、項目の登録を確定する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/InspectorBuilder.h"

#include <format>
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        class HeaderItem final : public IInspectorItem
        {
        public:
            explicit HeaderItem(std::string_view name) : m_name(name) {}

            InspectorEditState DrawUI(EntityHandle, EditorCommandHistory&) override
            {
                return InspectorUI::Header(m_name.c_str());
            }

        private:
            std::string m_name;
        };
    }

    InspectorBuilder& InspectorBuilder::Header(std::string_view name)
    {
        m_layout.m_items.push_back(std::make_unique<HeaderItem>(name));
        return *this;
    }

    InspectorLayout InspectorBuilder::Build()
    {
        // 宣言が揃った時点で、描画関数と値へのアクセスが使えることを確認する
        auto layout = std::exchange(m_layout, InspectorLayout{});
        if (!std::exchange(m_valid, true))
            return {};
        for (auto& item : layout.m_items)
        {
            if (!item->IsReady())
            {
                Reject({}, "Inspector property requires a supported widget and value access");
                m_valid = true;
                return {};
            }
        }
        return layout;
    }

    void InspectorBuilder::Reject(std::string_view name, std::string_view reason)
    {
        Logger::Error(std::format("Inspector property '{}': {}", name, reason));
        m_valid = false;
    }
}
