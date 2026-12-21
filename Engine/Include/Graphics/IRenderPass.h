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

#include "Profiler/ProfilerConfig.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Hestia
{
    class DX12Frames;
    class DX12Resources;
    class DX12Descriptors;
    class DX12Pipelines;
    class RenderTarget;
    class RenderWorld;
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

    /// @brief 収集した可視物。パスのビューごとの作業データとして持ち、容量をフレームをまたいで残す
    struct VisibleSet
    {
        std::vector<uint32_t> indices;                  // カリングの作業配列
        std::vector<Matrix4x4_SIMD> worldMatrices;      // items の objectIndex が指す可視オブジェクトの行列
        std::vector<RenderItem> items;                  // commands の renderItemIndex が指す解決済み SubMesh
        std::vector<DrawCommand> commands;
    };

    /// @brief Frame Setup で確定する 1 ビュー分の描画設定。パスの実行中は読むだけ
    struct RenderView
    {
        const RenderTarget* target = nullptr;           // 描画先の識別キー。メインスレッド所有のため値は読まない
        PassTargets targets;                            // color は確保できたビューだけを積むため非 null
        CameraConstants camera;
        CameraClearMode clearMode;
        const DXMaterial* backgroundMaterial = nullptr; // clearMode が Material のビューで全画面に描く。未同期なら null
        bool renderUI = false;
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;                        // 今フレームの Upload 領域に書いたカメラ定数
        D3D12_GPU_VIRTUAL_ADDRESS lightAddress = 0;                         // Forward 用のライト定数
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> shadowLightAddresses{};    // cascadeIndex だけ変えたカスケードごとのライト定数
        std::array<Matrix4x4_SIMD, 4> shadowViewProjections{};             // カリングと Shader で共用する光源側の行列
    };

    /// @brief パスの実行が読む、Frame Setup で確定したフレームの資源と計画
    /// @note PSO と Material 定数は Frame Setup で解決済み。記録先の frames だけは書き込む（記録器への分離は後の段階）
    struct PassExecuteContext
    {
        ID3D12Device* device;
        DX12Frames& frames;
        const DX12Resources& resources;
        const DX12Descriptors& descriptors;
        const DX12Pipelines& pipelines;
        const RenderWorld& world;
        std::span<const RenderView> views;
#if HESTIA_PROFILE_COUNTERS
        std::string_view lightName;
#endif
    };

    /// @brief 種類ごとに 1 つ持つ描画パス。ビューは引数で受け取る
    class IRenderPass
    {
    public:
        virtual ~IRenderPass() = default;

        /// @brief 1 ビュー分を準備して記録する
        /// @param viewIndex context.views の添字。パスはビューごとの作業データをこの添字で選ぶ
        /// @note 読むのは context だけで、書くのは自分のビューごとの作業データと記録先だけ
        virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex) = 0;
    };

    /// @brief 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録する
    /// @note PSO・Material・インスタンスのいずれかを設定できないバッチは記録しない
    void RecordDrawBatches(const VisibleSet& visible, std::span<const DrawBatch> batches,
        const PassExecuteContext& context);
}

#endif // _I_RENDER_PASS_H_
