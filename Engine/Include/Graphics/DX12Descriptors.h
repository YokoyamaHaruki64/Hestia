/*=============================================================================

 File   : DX12Descriptors.h
 Desc   : Descriptor Heap とビューのスロットを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_DESCRIPTORS_H_
#define _DX12_DESCRIPTORS_H_

#include "Graphics/DX12Types.h"

namespace Hestia
{
    /// @brief Backend 全体で使う RTV・DSV と Shader-Visible SRV ヒープを所有する
    class DX12Descriptors
    {
    public:
        void Initialize(ID3D12Device* device);
        void Finalize();
        /// @brief Backend の終了まで有効な SRV インデックスを割り当てる
        /// @pre resource が null の場合、desc に SRV の型を指定する
        /// @note スロットの上限（固定の設計値）を超えた場合は Fatal で終了する
        void CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, uint32_t& index,
            D3D12_SHADER_RESOURCE_VIEW_DESC* desc = nullptr);
        /// @brief 連続した番号をまとめて確保し、先頭を返す。同じ番号へは Write で何度でも上書きできる
        std::uint32_t AllocateRange(std::uint32_t count);
        /// @brief 確保済みの番号へ SRV・UAV を書く。resource が null なら読むと 0 になる Descriptor を置く
        /// @pre GPU がその番号の古い Descriptor を使い終わっている
        void WriteShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t index,
            const D3D12_SHADER_RESOURCE_VIEW_DESC& desc);
        void WriteUnorderedAccessView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t index,
            const D3D12_UNORDERED_ACCESS_VIEW_DESC& desc);
        /// @brief RTV・DSV を作成する。index が -1 なら新しいスロットを割り当て、0 以上なら同じスロットへ作り直す
        /// @note スロットの上限を超えた場合は Fatal で終了する
        void CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, int& index,
            const D3D12_RENDER_TARGET_VIEW_DESC* desc = nullptr);
        void CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, int& index,
            D3D12_DEPTH_STENCIL_VIEW_DESC* desc = nullptr);

        D3D12_CPU_DESCRIPTOR_HANDLE GetRTVHandle(int index) const { return m_rtv.At(static_cast<uint32_t>(index)); }
        D3D12_CPU_DESCRIPTOR_HANDLE GetDSVHandle(int index) const { return m_dsv.At(static_cast<uint32_t>(index)); }
        /// @brief フレームの記録時にバインドする共通ヒープを取得する
        ID3D12DescriptorHeap* GetShaderVisibleHeap() const { return m_srv.heap.Get(); }

        /// @brief 影が無効なビューで使う共用 null SRV のインデックスを取得する
        uint32_t GetNullShadowMapIndex() const { return m_nullShadowMapIndex; }

    private:
        // 作成順にスロットを割り当てる Descriptor ヒープ
        struct Heap
        {
            ComPtr<ID3D12DescriptorHeap> heap;
            D3D12_CPU_DESCRIPTOR_HANDLE start{};
            UINT increment = 0;
            uint32_t capacity = 0;
            uint32_t next = 0;  // 次に割り当てる位置。GPU が参照中の位置を上書きしないよう解放はせず Finalize まで増え続ける

            D3D12_CPU_DESCRIPTOR_HANDLE At(uint32_t index) const { return { start.ptr + static_cast<SIZE_T>(increment) * index }; }
        };

        // 種類と容量を指定してヒープを作成する
        static void CreateHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity,
            D3D12_DESCRIPTOR_HEAP_FLAGS flags, std::string_view error, Heap& heap);
        // index が -1 のときだけ新しいスロットを割り当てる。上限を超えたら exceeded で Fatal
        static void AcquireSlot(Heap& heap, int& index, std::string_view exceeded);

        static constexpr uint32_t MAX_RTV_COUNT = 256;
        static constexpr uint32_t MAX_DSV_COUNT = 128;
        static constexpr uint32_t MAX_SRV_COUNT = 65'536;
        Heap m_rtv;
        Heap m_dsv;
        Heap m_srv;                                     // Bindless で Shader が直接参照する唯一の Shader-Visible ヒープ
        uint32_t m_nullShadowMapIndex = UINT32_MAX;     // 影なしビューで共有する null SRV。UINT32_MAX は未作成
    };
}

#endif // _DX12_DESCRIPTORS_H_
