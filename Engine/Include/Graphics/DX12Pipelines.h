/*=============================================================================

 File   : DX12Pipelines.h
 Desc   : Root Signature、Input Layout と PSO を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_PIPELINES_H_
#define _DX12_PIPELINES_H_

#include "Graphics/DX12Object.h"
#include <unordered_map>

namespace Hestia
{
    struct MaterialShaderPass;

    /// @brief 共通 Root Signature と MaterialShader の Pass ごとの PSO を保持する。
    class DX12Pipelines
    {
    public:
        bool Initialize(ID3D12Device* device);
        void Finalize();
        /// @brief Forward または ShadowCaster の PSO を Pass の定義から取得または作成する
        /// @pre pass はキャッシュの解放まで有効な登録済み Shader に属する
        ID3D12PipelineState* GetMaterialPipeline(ID3D12Device* device, const MaterialShaderPass& pass);
        ID3D12RootSignature* GetRootSignature() const { return m_RootSignature.Get(); }

#if HESTIA_PROFILER_ENABLED
        /// @brief パイプラインキャッシュのPSO数を返す
        std::size_t GetPipelineCount() const { return m_materialPipelines.size(); }
#endif

    private:
        ComPtr<ID3D12RootSignature> m_RootSignature;
        std::unordered_map<const MaterialShaderPass*, ComPtr<ID3D12PipelineState>> m_materialPipelines;
        D3D12_INPUT_LAYOUT_DESC m_InputLayoutDesc{};
    };
}

#endif // _DX12_PIPELINES_H_
