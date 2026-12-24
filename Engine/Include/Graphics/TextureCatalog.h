/*=============================================================================

 File   : TextureCatalog.h
 Desc   : 画面用のテクスチャの名前と形式の一覧を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TEXTURE_CATALOG_H_
#define _TEXTURE_CATALOG_H_

#include <dxgiformat.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace Hestia
{
    /// @brief 画面用のテクスチャの名前の番号。全ビューで共通
    using TextureId = std::uint32_t;

    inline constexpr TextureId MAX_VIEW_TEXTURES = 128;     // 名前の数の上限
    inline constexpr TextureId NO_TEXTURE = UINT32_MAX;

    /// @brief エンジンが用意する名前の番号
    namespace ViewTextureId
    {
        enum : TextureId
        {
            SceneDepth,
            FinalColor,             // 表示・UI・BackBuffer へのコピーが使う
            ShadowMap,              // カスケードごとの深度配列。大きさは画面に依らない
            Count
        };
    }

    /// @brief 1 つの名前の形式と大きさ。UNKNOWN の形式の使い方はできない
    struct ViewTextureDesc
    {
        std::string name;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;       // 資源の形式
        DXGI_FORMAT srv = DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT uav = DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT rtv = DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT dsv = DXGI_FORMAT_UNKNOWN;
        std::uint32_t divisor = 1;                      // 画面の大きさを割る数
        std::uint32_t fixedSize = 0;                    // 0 以外は、画面に依らない一辺の画素数
        std::uint16_t arraySize = 1;                    // 2 以上は深度の配列。4 まで
        TextureId previousOf = NO_TEXTURE;              // 前フレームの画像を指す名前なら、元の名前の番号
        bool optional = false;                          // 書く Pass がなくてもエラーにしない
        std::array<float, 4> clearColor{};              // 作成時の最適クリア値と一致させる
    };

    /// @brief 画面用のテクスチャの名前の一覧
    /// @note 実体は持たない。実体は、並んだ Pass に合わせてビューごとに ViewTextures が作る
    class TextureCatalog
    {
    public:
        static const ViewTextureDesc& Get(TextureId id);
    };
}

#endif // _TEXTURE_CATALOG_H_
