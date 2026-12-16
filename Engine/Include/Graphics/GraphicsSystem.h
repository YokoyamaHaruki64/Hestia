/*=============================================================================

 File   : GraphicsSystem.h
 Desc   : GraphicsSystem クラスの宣言。Engineのグラフィックス関連の処理を管理する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GRAPHICS_SYSTEM_H_
#define _GRAPHICS_SYSTEM_H_

#include "Graphics/DX12Object.h"
#include "Graphics/DX12Support.h"
#include "Graphics/Camera.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include <array>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>
#include "Utility/Include/WindowsHeaders.h"
#include "Utility/Include/Math/Vector2.h"


namespace Hestia
{
    class DX12Backend;
    class IRenderCommand;

    class GraphicsSystem
    {
    public:

        /// @brief Dynamic の行列と Material Slot 列をフレームへコピーする
        /// @return 未初期化・無効な Mesh・提出上限超過の場合は false
        static bool SubmitDynamic(const Matrix4x4_SIMD& worldMatrix, AssetHandle<Mesh> mesh,
            std::span<const Material* const> materials, std::span<const InstancePropertyOverride> overrides = {});

        /// @brief UI を 3D と独立した提出列にコピーする
        /// @return 未初期化・無効な Mesh・提出上限超過の場合は false
        static bool SubmitUI(const UIDrawItem& item);

        /// @brief 次のフレーム先頭で Static を登録・更新する
        static void EnqueueUpsertStatic(StaticRenderableData data);
        /// @brief 対象世代の Static を削除する
        static void EnqueueRemoveStatic(EntityHandle entity);
        /// @brief この呼び出しより前の Static 登録をすべて解除する
        static void EnqueueClearStatic();

        /// @brief カメラの描画先と設定を今フレームの描画キューへ提出する
        static void SubmitCamera(const CameraSubmission& submission);

        /// @brief ゲーム描画のカメラ定数と次の Render の背景モードをまとめて設定する
        /// @note カメラ定数は次の設定まで保持し、背景モードは Render ごとに ClearColor へ戻す
        static void SetGameCamera(const CameraConstants& camera, CameraClearMode clearMode = CameraClearMode::ClearColor);

        /// @brief 次の Render で使う平行光を提出する。最初の提出を採用する
        static void SubmitDirectionalLight(const DirectionalLightData& light);

        /// @brief 現在適用されているゲームの描画サイズをピクセルで返す
        /// @return 未初期化時は {0, 0}
        static Vector2 GetScreenSize();

        /// @brief 描画記録の開始前に、正の整数ピクセルでゲーム描画先をリサイズする
        /// @return 成功または変更なし: true / 未初期化・無効な寸法・再作成失敗: false
        static bool ResizeScreen(Vector2 size);

        /// @brief RenderTarget::Resize から描画先のリサイズを通知する
        static bool NotifyRenderTargetResized(const RenderTarget* target, int width, int height);

        const RenderTarget* GetGameRenderTarget() const { return &m_gameTarget; }
        const CameraConstants& GetGameCamera() const { return m_gameCamera; }
        CameraClearMode GetGameClearMode() const { return m_cameraClearMode; }

        /// @brief Mesh の頂点 Stream と Index を GPU へ登録
        bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief Texture 画素を GPU へ登録
        bool UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch,
            std::shared_ptr<const void> pixelOwner = {});

        GraphicsSystem();
        ~GraphicsSystem();
        GraphicsSystem(const GraphicsSystem&) = delete;
        GraphicsSystem& operator=(const GraphicsSystem&) = delete;

        /// @brief Window を使って初期化する
        /// @param hWnd ウィンドウのハンドル
        /// @param width ウィンドウのクライアント幅
        /// @param height ウィンドウのクライアント高さ
        /// @param initialGameSize ゲーム描画先の初期寸法（未指定時はクライアント寸法）
        bool Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {});
        void StartRenderThread();
        void StopRenderThread();
        void Finalize();
        void Render();

        void SetPresentTarget(const RenderTarget* target);
        void SetMissingMaterial(const Material* material);
        void AddOverlayHook(std::unique_ptr<IOverlayHook> hook);
        void ClearOverlayHooks();
        void SetAutoSubmitGameCamera(bool enabled) { m_autoSubmitGameCamera = enabled; }
        void OnWindowResized(int width, int height);
        void Flush(bool waitForGpu = false);

        ID3D12Device* GetInitDevice() const;
        ID3D12CommandQueue* GetInitCommandQueue() const;

        void SetCollectTimings(bool enabled) { m_collectTimings = enabled; }
        void SetCurrentFrameNumber(std::uint64_t frameNumber) { m_currentFrameNumber = frameNumber; }
        std::size_t GetWriteSlotIndex() const { return m_writeIndex; }
        float TakeLastRenderWaitMs() { return std::exchange(m_lastRenderWaitMs, 0.0f); }
        bool PopRenderTimings(RenderTimings& out);

    private:
        struct FrameSlot
        {
            std::vector<std::unique_ptr<IRenderCommand>> m_commands;
            RenderFramePacket m_packet;
            RenderTimings m_timings;
        };

        void EnqueueCommand(std::unique_ptr<IRenderCommand> command);
        void RenderThreadMain();

        inline static GraphicsSystem* s_instance = nullptr;

        std::array<FrameSlot, DX12_FRAME_COUNT> m_slots;
        std::mutex m_mutex;
        std::condition_variable m_cv;
        std::size_t m_writeIndex = 0;
        std::size_t m_readIndex = DX12_FRAME_COUNT;
        bool m_stopRequested = false;
        std::thread m_renderThread;

        CameraConstants m_gameCamera;
        std::optional<DirectionalLightData> m_directionalLight;
        CameraClearMode m_cameraClearMode = CameraClearMode::ClearColor;
        bool m_autoSubmitGameCamera = true;
        bool m_collectTimings = false;
        std::uint64_t m_currentFrameNumber = 0;
        float m_lastRenderWaitMs = 0.0f;
        AssetHandle<Texture> m_lastSkyTexture;
        std::deque<RenderTimings> m_completedTimings;
        RenderTarget m_gameTarget;
        Vector2 m_screenSize;

        std::unique_ptr<DX12Backend> m_DX12Backend;
    };
}

#endif // _GRAPHICS_SYSTEM_H_
