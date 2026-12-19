/*=============================================================================

 File   : DX12Descriptors.h
 Desc   : Descriptor Heap とビューのスロットを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_DESCRIPTORS_H_
#define _DX12_DESCRIPTORS_H_

#include "Graphics/DX12Object.h"


namespace Hestia
{
    /// @brief Backend 全体で使う RTV・DSV と Shader-Visible SRV ヒープを所有する
    class DX12Descriptors
    {
    public:
        bool Initialize(ID3D12Device* device);
        void Finalize();
        /// @brief Backend の終了まで有効な SRV インデックスを割り当てる
        /// @pre resource が null の場合、desc に SRV の型を指定する
        bool CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, uint32_t& index,
            D3D12_SHADER_RESOURCE_VIEW_DESC* desc = nullptr);
        bool CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, int& index,
            D3D12_RENDER_TARGET_VIEW_DESC* desc = nullptr);
        bool CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, int& index,
            D3D12_DEPTH_STENCIL_VIEW_DESC* desc = nullptr);

        D3D12_CPU_DESCRIPTOR_HANDLE GetRTVHandle(int rtvHeapIndex) const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeapStart;
            handle.ptr += m_rtvIncrementSize * rtvHeapIndex;
            return handle;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE GetDSVHandle(int dsvHeapIndex) const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_dsvHeapStart;
            handle.ptr += m_dsvIncrementSize * dsvHeapIndex;
            return handle;
        }
        /// @brief フレームの記録時にバインドする共通ヒープを取得する
        ID3D12DescriptorHeap* GetShaderVisibleHeap() const { return m_srvHeap.Get(); }

        /// @brief 影が無効なビューで使う共用 null SRV のインデックスを取得する
        uint32_t GetNullShadowMapIndex() const { return m_nullShadowMapIndex; }

    private:
        static constexpr int MAX_RTV_COUNT = 64;
        static constexpr int MAX_DSV_COUNT = 64;
        static constexpr uint32_t MAX_SRV_COUNT = 65'536;
        ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
        ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
        ComPtr<ID3D12DescriptorHeap> m_srvHeap;         // Bindless で Shader が直接参照する唯一の Shader-Visible ヒープ

        // RTVヒープの管理
        D3D12_CPU_DESCRIPTOR_HANDLE m_rtvHeapStart{};
        UINT m_rtvIncrementSize = 0;
        int m_rtvHeapIndex = 0;                         // 次に割り当てる位置。解放はせず Finalize まで増え続ける

        // DSVヒープの管理
        D3D12_CPU_DESCRIPTOR_HANDLE m_dsvHeapStart{};
        UINT m_dsvIncrementSize = 0;
        int m_dsvHeapIndex = 0;                         // 次に割り当てる位置。解放はしない

        // SRVヒープの管理
        D3D12_CPU_DESCRIPTOR_HANDLE m_srvHeapStart{};
        UINT m_srvIncrementSize = 0;
        uint32_t m_nextSrvIndex = 0;                    // 次に割り当てる位置。GPU が参照中の位置を上書きしないよう解放はしない
        uint32_t m_nullShadowMapIndex = UINT32_MAX;     // 影なしビューで共有する null SRV。UINT32_MAX は未作成
    };
}

#endif // _DX12_DESCRIPTORS_H_
