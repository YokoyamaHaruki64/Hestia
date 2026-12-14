/*=============================================================================

 File   : IRenderPass.h
 Desc   : 描画Passの処理段階と共通コマンドを定義する

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _I_RENDER_PASS_H_
#define _I_RENDER_PASS_H_

#include "Graphics/DX12Object.h"
#include "Graphics/Camera.h"

#include <span>
#include <cstdint>

namespace Hestia
{
    class DX12Frames;
    class DX12Resources;
    class DX12Descriptors;
    class DX12Pipelines;
    struct DXMaterial;
    struct DXRenderTarget;
    struct MaterialShaderPass;

    /// @brief 描画Pass間で共有する描画先ターゲット
    struct PassTargets
    {
        DXRenderTarget* m_color = nullptr;
        DXRenderTarget* m_shadowMap = nullptr;
    };

    using SortKey = std::uint64_t;

    /// @brief 描画パスへ振り分けた RenderItem と Shader Pass の組
    struct DrawCommand
    {
        std::size_t m_renderItemIndex;
        const MaterialShaderPass* m_shaderPass; // AssetSystem が所有する Pass を記録完了まで借用
        SortKey m_sortKey{};
    };

    /// @brief 1 Drawで記録するソート済みコマンド列の範囲
    struct DrawBatch
    {
        std::size_t m_first;
        std::size_t m_count;
    };

    /// @brief Recordが現在のフレームで借用するDX12の記録先と資源
    struct RenderPassRecordContext
    {
        ID3D12Device* m_device;
        DX12Frames& m_frames;
        const DX12Resources& m_resources;
        const DX12Descriptors& m_descriptors;
        DX12Pipelines& m_pipelines;
        PassTargets m_targets;
        const CameraConstants& m_camera;
        CameraClearMode m_cameraClearMode;
        bool m_renderUI = false;
        const DXMaterial* m_skyMaterial = nullptr;
        std::span<const RenderObjectData> m_renderObjects;
        std::span<const RenderItem> m_renderItems;
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> m_shadowLightAddresses;
    };

    /// @brief BackendがBuild、Sort、Recordの順で実行する論理的な描画段階
    class IRenderPass
    {
    public:
        virtual ~IRenderPass() = default;

        /// @brief パスに渡された描画対象を処理し、比較に使うキーを生成する
        virtual void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
            std::span<const RenderObjectData> objects) = 0;

        /// @brief Build結果の順序とバッチ範囲を確定する
        virtual void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) = 0;

        /// @brief Context の共有描画データと確定済みバッチから CommandList へ記録する
        virtual void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context) = 0;
    };
}

#endif // _I_RENDER_PASS_H_
