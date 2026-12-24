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
    /// @brief 画面用のテクスチャの名前の番号。全ビューで共通で、シェーダーも同じ番号で引く
    using TextureId = std::uint32_t;

    inline constexpr TextureId MAX_VIEW_TEXTURES = 128;     // 名前の数の上限。Core.hlsl の textureIndices の大きさと一致させる
    inline constexpr TextureId NO_TEXTURE = UINT32_MAX;

    /// @brief エンジンが用意する名前の番号。Core.hlsl の #define と一致させる
    namespace ViewTextureId
    {
        enum : TextureId
        {
            SceneColor,
            SceneDepth,
            PreviousSceneColor,
            FinalColor,             // 表示・UI・BackBuffer へのコピーが使う
            GBuffer0,
            GBuffer1,
            GBuffer2,
            GBuffer3,
            MaterialMetadata,
            MotionVector,
            IndirectDiffuse,        // 半解像度。a は奥行きで、0 なら環境色を使う
            IndirectSpecular,       // a は反射光の割合。残りは環境色を使う
            ShadowMap,              // カスケードごとの深度配列。大きさは画面に依らない
            Count
        };
    }

    /// @brief 1 つの名前の形式と大きさ。UNKNOWN の形式の使い方はできない
    struct ViewTextureDesc
    {
        std::string name;
        std::string owner;                              // 宣言した .scrsh のパス。エンジンのものは空
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;       // 資源の形式。UNKNOWN は、名前が使われただけで宣言がまだない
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

    /// @brief 画面用のテクスチャの名前の一覧。エンジンの名前に、.scrsh の Textures で宣言した名前を足していく
    /// @note 実体は持たない。実体は、並んだ Pass に合わせてビューごとに ViewTextures が作る。
    /// Find と Declare はメインスレッドから呼ぶ。Get は、番号を受け取った後ならどのスレッドからでも呼べる
    class TextureCatalog
    {
    public:
        /// @brief 名前の番号を返す。初めての名前には番号を割り当て、宣言は後からでもよい
        /// @note 数の上限（固定の設計値）を超えたら Fatal で終了する
        static TextureId Find(std::string_view name);

        /// @brief 名前の形式と大きさを決める。同じ owner からは何度でも宣言し直せる
        /// @param format RGBA16Float などの形式の名前
        /// @param owner 宣言した .scrsh のパス
        /// @return エンジンか他の .scrsh が使っている名前や、知らない形式: false
        static bool Declare(std::string_view name, std::uint32_t divisor, std::string_view format,
            const std::string& owner, std::string& error);

        static const ViewTextureDesc& Get(TextureId id);
    };
}

#endif // _TEXTURE_CATALOG_H_
