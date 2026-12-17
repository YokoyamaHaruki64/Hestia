/*=============================================================================

 File   : DX12Backend.h
 Desc   : GraphicsSystem と DX12 の機能クラスを接続する。

------------------------------------------------------------------------------

 Date   : 2026/09/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_BACKEND_H_
#define _DX12_BACKEND_H_

#include "Utility/Include/WindowsHeaders.h"
#include "Graphics/DX12Device.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Presentation.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/RenderWorld.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
#include "Graphics/Camera.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include <memory>
#include <optional>
#include <span>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace Hestia
{
    /// @brief GraphicsSystem からの要求を受け、各機能クラスの初期化順と連携を管理する。
    class DX12Backend
    {
        struct FrameView
        {
            const RenderTarget* m_target = nullptr;
            DXRenderTarget* m_colorTarget = nullptr;
            DXRenderTarget* m_shadowMap = nullptr;
            CameraConstants m_camera;
            CameraClearMode m_clearMode;
            bool m_renderUI = false;
#if HESTIA_PROFILE_COUNTERS
            std::string m_name;
#endif
            D3D12_GPU_VIRTUAL_ADDRESS m_cameraAddress = 0;
            D3D12_GPU_VIRTUAL_ADDRESS m_lightAddress = 0;
            std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> m_shadowLightAddresses{};
            std::array<Matrix4x4_SIMD, 4> m_shadowViewProjections{};
        };

        bool m_IsInitialized = false;
        HWND m_window = nullptr;
        SIZE m_clientSize{};
        bool m_presentMain = false;
        RenderTarget m_fallbackTarget{ 1600, 900 };
        const RenderTarget* m_gameTarget = &m_fallbackTarget;
        const RenderTarget* m_presentTarget = &m_fallbackTarget;
        const Material* m_missingMaterial = nullptr;
        AssetHandle<Texture> m_skyTexture;
        const DXMaterial* m_skyMaterial = nullptr;
        DX12Device m_device;
        DX12Descriptors m_descriptors;
        DX12Presentation m_presentation;
        DX12Resources m_resources;
        DX12Pipelines m_pipelines;
        DX12Frames m_frames;
        std::vector<std::unique_ptr<IOverlayHook>> m_overlayHooks;
        std::vector<IOverlayHook*> m_rawOverlayHooks;
        ShadowPass m_shadowPass;
        ForwardRenderPass m_forwardPass;
        UIRenderPass m_uiPass;
        RenderWorld m_world;
        std::vector<const DXMaterial*> m_resolvedMaterials;
        std::vector<DrawCommand> m_commands;
        std::vector<FrameView> m_views;
        std::vector<Matrix4x4_SIMD> m_worldMatrices;
        std::vector<RenderItem> m_renderItems;

    public:
        static constexpr size_t MAX_DRAW_COUNT = 1000000;

        DX12Backend() = default;
        ~DX12Backend()
        {
            Finalize();
        };

        void SetGameTarget(const RenderTarget* target)
        {
            m_gameTarget = target ? target : &m_fallbackTarget;
            m_presentTarget = m_gameTarget;
        }
        void SetPresentTarget(const RenderTarget* target) { m_presentTarget = target; }
        void SetMissingMaterial(const Material* material) { m_missingMaterial = material; }
        void SyncMaterial(const MaterialSyncData& data) { m_resources.SyncMaterial(data); }
        /// @brief 資源と Material の同期後に永続描画列を更新する
        void UpsertStatic(const StaticRenderableData& data);
        void RemoveStatic(EntityHandle entity) { m_world.RemoveStatic(entity); }
        void ClearStatic() { m_world.ClearStatic(); }
        void SetSkyTexture(AssetHandle<Texture> handle) { m_skyTexture = handle; }
        void AddOverlayHook(std::unique_ptr<IOverlayHook> hook);
        void ClearOverlayHooks();

        bool Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {});
#if HESTIA_TEST
        /// @brief 初期化前にスモークテストのアダプタとTimestamp計測有無を指定する
        void ConfigureTimestampSmokeTest(bool forceWarp, bool enableTimestamps)
        {
            m_forceWarp = forceWarp;
            m_testTimestamps = enableTimestamps;
        }
#endif
        void Finalize();
        void Update();
        bool ResizeBackBuffer(int width, int height);
        bool ResizeScreen(int width, int height);
        bool ResizeRenderTarget(const RenderTarget* target, int width, int height);
        bool WaitForGPU() { return m_device.WaitForGPU(); }

        /// @brief カメラ提出一覧を受け取り、1フレーム分の描画・オーバーレイ・Presentを実行する
        void RenderFrame(RenderFramePacket& packet, std::size_t slotIndex);

        /// @brief 描画先の表示状態とカメラ定数を確定してフレームの記録を開始する
        /// @pre packet は EndDraw まで変更せず保持する
        bool BeginDraw(const RenderFramePacket& packet, const CameraConstants& gameCamera,
            CameraClearMode clearMode = CameraClearMode::ClearColor,
            const std::optional<DirectionalLightData>& directionalLight = {});

        void Draw();
        void EndDraw();

        /// @brief CPU Mesh の Stream と Index を Default Heap Buffer へ登録
        bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief RGBA8 Texture を作成して画素を同じ Direct Queue へ送信
        bool UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch);

        ID3D12GraphicsCommandList* GetCommandList()
        {
            return m_frames.GetCommandList();
        }

        ID3D12Device* GetDevice()
        {
            return m_device.GetDevice();
        }

        ID3D12CommandQueue* GetCommandQueue()
        {
            return m_device.GetQueue();
        }

    private:
#if HESTIA_PROFILER_ENABLED
        void CollectMemoryStats();

        MemoryStats m_memorySample;
        ProfileClock::time_point m_nextMemorySample{};
#endif
#if HESTIA_TEST
        bool m_forceWarp = false;
        bool m_testTimestamps = false;
#endif
        bool BeginFrameInternal(std::span<const CameraSubmission> cameras, const RenderFramePacket& packet,
            const std::optional<DirectionalLightData>& directionalLight, float totalTime);
        void RecordFrameInternal();
        bool EndFrameInternal(std::size_t slotIndex);
        void ResolveMaterials(const DXMesh& mesh, std::span<const Material* const> slots,
            std::vector<const DXMaterial*>& materials) const;
        void ResolveSubmissions(const RenderFramePacket& packet);
        void RecordView(const FrameView& view);
#if HESTIA_PROFILE_COUNTERS
        std::string m_lightName;
#endif
    };
}

#endif // _DX12_BACKEND_H_
