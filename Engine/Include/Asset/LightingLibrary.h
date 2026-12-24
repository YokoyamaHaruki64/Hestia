/*=============================================================================

 File   : LightingLibrary.h
 Desc   : 起動時に読んだ.litshと、その設定値の一覧

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LIGHTING_LIBRARY_H_
#define _LIGHTING_LIBRARY_H_

#include <string_view>
#include <vector>

#include "Asset/LightingShader.h"

namespace Hestia
{
    /// @brief 起動時に読んだ全 .litsh の一覧
    /// @note Main からだけ使う。.matsh より先に Initialize する
    class LightingLibrary
    {
    public:
        /// @brief 登録済みの .litsh をすべて読んで番号を割り当てる
        /// @note 名前の重複と読み込みの失敗は Error を記録し、そのファイルだけを使わない。
        /// DefaultLit を読めない場合と、番号が足りない場合は Fatal で終了する
        static void Initialize();
        static void Finalize();

        /// @return 名前の .litsh / 登録されていない: nullptr
        static const LightingShader* Find(std::string_view name);

    private:
        inline static std::vector<const LightingShader*> s_shaders;     // 番号の順。AssetSystem から借用
    };
}

#endif // _LIGHTING_LIBRARY_H_
