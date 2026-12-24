/*=============================================================================

 File   : LightingLibrary.h
 Desc   : 起動時に読んだ.litshと、その設定値の一覧

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LIGHTING_LIBRARY_H_
#define _LIGHTING_LIBRARY_H_

#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include "Asset/LightingShader.h"
#include "Asset/PropertyValues.h"

namespace Hestia
{
    /// @brief 起動時に読んだ全 .litsh と、プロジェクトで変えた値の一覧
    /// @note Main からだけ使う。.matsh より先に Initialize する
    class LightingLibrary
    {
    public:
        struct Entry
        {
            const LightingShader* shader = nullptr;     // AssetSystem から借用
            PropertyValues values;
        };

        /// @brief 登録済みの .litsh をすべて読んで番号を割り当て、保存した値を反映する
        /// @param settingsPath 値を保存する Lighting.yaml。なければすべて既定値になる
        /// @note 名前の重複と読み込みの失敗は Error を記録し、そのファイルだけを使わない。
        /// DefaultLit を読めない場合と、番号が足りない場合は Fatal で終了する
        static void Initialize(const std::filesystem::path& settingsPath);
        static void Finalize();

        /// @return 名前の .litsh / 登録されていない: nullptr
        static const LightingShader* Find(std::string_view name);
        /// @brief 番号の順に並ぶ一覧
        static std::span<const Entry> GetEntries() { return s_entries; }

        /// @brief 値を置き換え、次のフレームから反映する
        static void SetValues(const LightingShader& shader, PropertyValues values);
        /// @brief 変えた値を Lighting.yaml へ保存する。失敗は Error を記録する
        static bool Save();

    private:
        // 保存した値を読み、宣言と合う分だけを反映する
        static void LoadOverrides();

        inline static std::vector<Entry> s_entries;
        inline static std::filesystem::path s_settingsPath;
    };
}

#endif // _LIGHTING_LIBRARY_H_
