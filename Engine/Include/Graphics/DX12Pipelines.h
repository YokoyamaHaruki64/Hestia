/*=============================================================================

 File   : DX12Pipelines.h
 Desc   : Root Signature、Input Layout と PSO を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_PIPELINES_H_
#define _DX12_PIPELINES_H_

#include "Graphics/DX12Types.h"
#include <algorithm>
#include <unordered_map>

namespace Hestia
{
    class MaterialShader;
    struct MaterialShaderPass;

    /// @brief 共通 Root Signature と MaterialShader の Pass ごとの PSO を保持する。
    class DX12Pipelines
    {
    public:
        /// @brief 共通の Root Signature と InputLayout を作る。D3D12 の失敗は Fatal
        void Initialize(ID3D12Device* device);
        void Finalize();
        /// @brief Forward または ShadowCaster の PSO を Pass の定義から作成する。作成済みなら何もしない
        /// @pre pass はキャッシュの解放まで有効な登録済み Shader に属する
        /// @note Frame Setup でだけ呼ぶ。記録中は FindMaterialPipeline で読むだけにする
        void PrepareMaterialPipeline(ID3D12Device* device, const MaterialShader& shader, const MaterialShaderPass& pass);
        /// @brief Frame Setup で作成済みの PSO を返す
        /// @return 作成済みの PSO / 対象外の Pass、作成に失敗した Pass、未作成の Pass: null
        ID3D12PipelineState* FindMaterialPipeline(const MaterialShader& shader, const MaterialShaderPass& pass) const;

        /// @brief CS の PSO を作る。作成済みなら何もしない。失敗は Fatal
        /// @param shader Bytecode。先頭の番地をキーにするため、キャッシュの解放まで動かさない
        /// @note Frame Setup でだけ呼ぶ
        void PrepareComputePipeline(ID3D12Device* device, std::span<const std::byte> shader, const std::string& name);
        /// @return PrepareComputePipeline で作成済みの PSO / 未作成: null
        ID3D12PipelineState* FindComputePipeline(std::span<const std::byte> shader) const;
        ID3D12RootSignature* GetRootSignature() const { return m_rootSignature.Get(); }

#if HESTIA_PROFILER_ENABLED
        /// @brief パイプラインキャッシュのうち作成に成功したPSO数を返す
        std::size_t GetPipelineCount() const
        {
            return static_cast<std::size_t>(std::ranges::count_if(m_materialPipelines,
                [](const auto& entry) { return entry.second != nullptr; }));
        }
#endif

    private:
        ComPtr<ID3D12RootSignature> m_rootSignature;    // 全 Pass 共通の Root Signature
        // 上位 24 ビットに Shader の Handle の index、下位 8 ビットに Shader 内の Pass の番号
        static std::uint32_t MakePipelineKey(const MaterialShader& shader, const MaterialShaderPass& pass);

        std::unordered_map<std::uint32_t, ComPtr<ID3D12PipelineState>> m_materialPipelines; // キーは MakePipelineKey。作成に失敗した Pass は null で記録し再試行しない
        std::unordered_map<const std::byte*, ComPtr<ID3D12PipelineState>> m_computePipelines;
        D3D12_INPUT_LAYOUT_DESC m_inputLayoutDesc{};    // 全 Stream の要素定義。Pass の要求 Stream だけを抜き出して使う
    };
}

#endif // _DX12_PIPELINES_H_
