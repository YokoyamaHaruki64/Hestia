/*=============================================================================

 File   : ViewTextures.h
 Desc   : ビューごとのテクスチャの実体と、名前が今指す画像を管理する型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _VIEW_TEXTURES_H_
#define _VIEW_TEXTURES_H_

#include "Graphics/DX12Types.h"
#include "Graphics/TextureCatalog.h"

#include <array>
#include <cstdint>
#include <vector>

namespace Hestia
{
    class DX12Descriptors;

    /// @brief 並んだ Pass が、1 つの名前をどう使うか。枚数が 0 なら実体を作らない
    struct TextureUsage
    {
        std::uint32_t imageCount = 0;
        bool renderTarget = false;
        bool depth = false;
        bool unordered = false;
        bool keepsPrevious = false;                     // 前フレームの画像を読む Pass がある

        bool operator==(const TextureUsage&) const = default;
    };
    using TextureUsages = std::array<TextureUsage, MAX_VIEW_TEXTURES>;      // TextureId で引く

    /// @brief GPU 資源 1 つと、記録済みバリアの後の状態
    struct ViewImage
    {
        ComPtr<ID3D12Resource> resource;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        std::uint32_t srv = 0;                          // Shader-Visible ヒープの番号
        std::uint32_t uav = 0;
        int rtv = -1;                                   // DX12Descriptors の位置。作り直しでも同じ位置を使う
        std::array<int, 4> dsvs{ -1, -1, -1, -1 };      // 配列の要素ごと。配列でなければ先頭だけ
    };

    /// @brief 1 つのビューが持つ画面用のテクスチャの実体と、名前ごとの「今の画像」
    /// @note 同じ名前へ書き直すときと前フレームを読むときは、1 つの名前が複数の画像を持ち、指す先だけを切り替える
    class ViewTextures
    {
    public:
        /// @brief 画面の大きさを決める。実体は次の Prepare で作り直す
        void SetSize(int width, int height);

        /// @return 実体が、今の大きさと使い方に合っていない場合 true。Recreate が要る
        bool NeedsRecreate(const TextureUsages& usages) const { return m_sizeChanged || usages != m_usages; }

        /// @brief 使う名前の実体だけを作り直す。前フレームの画像はなくなる
        /// @pre 既存の資源を GPU が使い終わっている
        void Recreate(ID3D12Device* device, DX12Descriptors& descriptors, const TextureUsages& usages);

        /// @brief 描くフレームの先頭で、前フレームの画像を決めて「今の画像」を空にする
        /// @param frame 描画したフレームごとに 1 増える番号。直前の番号で描いていなければ、前フレームは使えない
        /// @param viewProjection 今のフレームの行列。次のフレームで前の行列として返す
        void BeginFrame(std::uint64_t frame, const Matrix4x4_SIMD& viewProjection);

        /// @brief 名前が今指す画像を返す。前フレームを指す名前なら、前フレームで最初に書かれた画像
        /// @return このフレームでまだ書かれていないか、前フレームが使えなければ nullptr
        ViewImage* FindImage(TextureId id);
        const ViewImage* FindImage(TextureId id) const { return const_cast<ViewTextures*>(this)->FindImage(id); }

        /// @brief 描き足す画像を返す。このフレームで初めてなら、空いている画像を今の画像にする
        ViewImage& BeginRender(TextureId id);

        /// @brief CS が全体を書き直す画像を返す。今の画像は読めるまま残し、空いている画像を新しい今の画像にする
        ViewImage& BeginWrite(TextureId id);

        /// @brief 名前が今指す画像の状態を、違うときだけ変える
        void Transition(ID3D12GraphicsCommandList* commandList, TextureId id, D3D12_RESOURCE_STATES state);

        /// @brief その名前のテクスチャの画素数
        std::array<std::uint32_t, 2> GetSize(TextureId id) const;
        /// @brief 前に描いたフレームの行列。続けて描いていなければ今の行列
        const Matrix4x4_SIMD& GetPreviousViewProjection() const { return m_previousViewProjection; }
        const D3D12_VIEWPORT& GetViewport() const { return m_viewport; }
        const D3D12_RECT& GetScissor() const { return m_scissor; }

    private:
        static constexpr std::uint32_t MAX_IMAGES = 128;    // 1 つのビューの画像の数の上限。Descriptor をこの数だけ先に確保する
        static constexpr std::uint32_t NO_IMAGE = UINT32_MAX;

        // 1 つの名前が指す画像。m_images の添字
        struct NameState
        {
            std::uint32_t offset = 0;                   // この名前の画像の先頭。枚数は m_usages にある
            std::uint32_t current = NO_IMAGE;
            std::uint32_t first = NO_IMAGE;             // このフレームで最初に書かれ、次のフレームが読む画像
            std::uint32_t previous = NO_IMAGE;          // どちらも、前フレームを読む Pass がある名前だけが使う
        };

        // 画像 1 枚と、使い方に必要な Descriptor を作る
        void CreateImage(ID3D12Device* device, DX12Descriptors& descriptors, TextureId id, ViewImage& image);

        std::vector<ViewImage> m_images;                // 名前の順に、枚数分を続けて並べる
        std::array<NameState, MAX_VIEW_TEXTURES> m_names;
        TextureUsages m_usages{};                       // 今の実体を作ったときの使い方
        std::uint32_t m_descriptorStart = UINT32_MAX;   // 前半の MAX_IMAGES 個が SRV、後半が UAV
        bool m_sizeChanged = false;
        Matrix4x4_SIMD m_viewProjection = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD m_previousViewProjection = Matrix4x4_SIMD::Identity();
        std::uint64_t m_lastFrame = 0;                  // 最後に描いたフレームの番号。0 は作り直した直後
        D3D12_VIEWPORT m_viewport{};
        D3D12_RECT m_scissor{};
    };
}

#endif // _VIEW_TEXTURES_H_
