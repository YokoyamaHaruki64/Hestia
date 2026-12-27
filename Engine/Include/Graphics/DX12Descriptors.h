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
    /// @note Create～View は、index が NO_DESCRIPTOR なら新しい位置を割り当て、位置があれば同じ場所へ作り直す。
    /// 作り直すのは、GPU が古い Descriptor を使い終わってからにする。位置の上限（固定の設計値）を超えたら Fatal で終了する
    class DX12Descriptors
    {
    public:
        void Initialize(ID3D12Device* device);
        void Finalize();

        void CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
            const D3D12_SHADER_RESOURCE_VIEW_DESC* desc = nullptr);
        void CreateUnorderedAccessView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
            const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc = nullptr);
        void CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
            const D3D12_RENDER_TARGET_VIEW_DESC* desc = nullptr);
        void CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
            const D3D12_DEPTH_STENCIL_VIEW_DESC* desc = nullptr);

        D3D12_CPU_DESCRIPTOR_HANDLE GetRTVHandle(std::uint32_t index) const { return m_rtv.At(index); }
        D3D12_CPU_DESCRIPTOR_HANDLE GetDSVHandle(std::uint32_t index) const { return m_dsv.At(index); }
        /// @brief フレームの記録時にバインドする共通ヒープを取得する
        ID3D12DescriptorHeap* GetShaderVisibleHeap() const { return m_srv.heap.Get(); }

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
        // index が NO_DESCRIPTOR なら新しい位置を割り当て、その位置の書き込み先を返す。上限を超えたら exceeded で Fatal
        static D3D12_CPU_DESCRIPTOR_HANDLE AcquireSlot(Heap& heap, std::uint32_t& index, std::string_view exceeded);

        static constexpr uint32_t MAX_RTV_COUNT = 256;
        static constexpr uint32_t MAX_DSV_COUNT = 128;
        static constexpr uint32_t MAX_SRV_COUNT = 65'536;
        Heap m_rtv;
        Heap m_dsv;
        Heap m_srv;                                     // Bindless で Shader が直接参照する唯一の Shader-Visible ヒープ。SRV と UAV を置く
    };
}

#endif // _DX12_DESCRIPTORS_H_
