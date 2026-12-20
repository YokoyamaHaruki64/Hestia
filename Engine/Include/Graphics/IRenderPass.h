/*=============================================================================

 File   : IRenderPass.h
 Desc   : 描画Passの処理段階と共通コマンドを定義する

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _I_RENDER_PASS_H_
#define _I_RENDER_PASS_H_

#include "Graphics/DX12Types.h"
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
        DXRenderTarget* color = nullptr;
        DXRenderTarget* shadowMap = nullptr;            // 影を描かないビューでは null
    };

    using SortKey = std::uint64_t;

    /// @brief 描画パスへ振り分けた RenderItem と Shader Pass の組
    struct DrawCommand
    {
        std::size_t renderItemIndex;
        const MaterialShaderPass* shaderPass; // AssetSystem が所有する Pass を記録完了まで借用
        SortKey sortKey{};
    };

    /// @brief 1 Drawで記録するソート済みコマンド列の範囲
    struct DrawBatch
    {
        std::size_t first;
        std::size_t count;
    };

    /// @brief Recordが現在のフレームで借用するDX12の記録先と資源
    struct RenderPassRecordContext
    {
        ID3D12Device* device;
        DX12Frames& frames;
        const DX12Resources& resources;
        const DX12Descriptors& descriptors;
        DX12Pipelines& pipelines;
        PassTargets targets;
        const CameraConstants& camera;
        CameraClearMode cameraClearMode;
        const DXMaterial* backgroundMaterial = nullptr; // clearMode が Material のビューで全画面に描く。未同期なら null
        std::span<const Matrix4x4_SIMD> worldMatrices;  // CollectVisible のたびに張り直す
        std::span<const RenderItem> renderItems;        // CollectVisible のたびに張り直す
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> shadowLightAddresses; // cascadeIndex だけ変えたカスケードごとのライト定数
    };

    /// @brief 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録する
    /// @note PSO・Material・インスタンスのいずれかを設定できないバッチは記録しない
    void RecordDrawBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
        const RenderPassRecordContext& context);
}

#endif // _I_RENDER_PASS_H_
