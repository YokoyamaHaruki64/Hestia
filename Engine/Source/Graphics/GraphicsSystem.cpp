/*=============================================================================

 File   : GraphicsSystem.cpp
 Desc   : GraphicsSystem の初期化、Asset Upload、描画受付を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/GraphicsSystem.h"

#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/RenderCommand.h"
#include "Scene/SceneSystem.h"
#include "Time/TimeSystem.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace Hestia
{
    GraphicsSystem::GraphicsSystem() = default;

    GraphicsSystem::~GraphicsSystem()
    {
        Finalize();
    }

    bool GraphicsSystem::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize)
    {
        if (s_instance)
            return false;

        auto backend = std::make_unique<DX12Backend>();
        m_screenSize = initialGameSize.x >= 1.0f && initialGameSize.y >= 1.0f
            ? initialGameSize
            : Vector2{ static_cast<float>(width), static_cast<float>(height) };
        m_cameraClearMode = CameraClearMode::ClearColor;
        m_gameTarget.SetInitialSize(static_cast<int>(m_screenSize.x), static_cast<int>(m_screenSize.y));
        backend->SetGameTarget(&m_gameTarget);
        if (!backend->Initialize(hWnd, width, height, initialGameSize))
            return false;

        // ゲームカメラが提出される前の正射影を用意する
        const CameraProjection projection{ .m_type = CameraProjection::Type::Orthographic,
            .m_aspect = m_screenSize.x / m_screenSize.y, .m_nearZ = 0.1f, .m_farZ = 100.0f,
            .m_orthographicHeight = m_screenSize.y };
        m_gameCamera = CameraConstants::FromPose({}, Quaternion::Identity(), projection);

        for (auto& slot : m_slots)
        {
            slot.m_packet.m_dynamicSubmissions.reserve(1024);
            slot.m_packet.m_dynamicMaterials.reserve(1024);
            slot.m_packet.m_uiItems.reserve(128);
        }

        m_writeIndex = 0;
        m_readIndex = DX12_FRAME_COUNT;
        m_stopRequested = false;
        m_DX12Backend = std::move(backend);
        s_instance = this;
        return true;
    }

    void GraphicsSystem::StartRenderThread()
    {
        if (!m_DX12Backend || m_renderThread.joinable())
            return;

        m_stopRequested = false;
        m_readIndex = DX12_FRAME_COUNT;
        m_renderThread = std::thread(&GraphicsSystem::RenderThreadMain, this);
    }

    void GraphicsSystem::StopRenderThread()
    {
        if (!m_renderThread.joinable())
            return;

        Flush(true);
        {
            std::lock_guard lock(m_mutex);
            m_stopRequested = true;
        }
        m_cv.notify_one();
        m_renderThread.join();
    }

    void GraphicsSystem::Finalize()
    {
        StopRenderThread();

        if (m_DX12Backend)
        {
            m_DX12Backend->Finalize();
            m_DX12Backend.reset();
        }

        for (auto& slot : m_slots)
        {
            slot.m_commands.clear();
            slot.m_packet.Clear();
            slot.m_timings = {};
        }
        m_writeIndex = 0;
        m_readIndex = DX12_FRAME_COUNT;
        m_stopRequested = false;
        m_completedTimings.clear();
        m_directionalLight.reset();
        if (s_instance == this)
            s_instance = nullptr;
    }

    void GraphicsSystem::EnqueueCommand(std::unique_ptr<IRenderCommand> command)
    {
        if (!m_DX12Backend || !command)
            return;

        // 初回 Render 前の Static も、そのフレームの Material 同期を待つ
        if (m_renderThread.joinable() || command->GetOrder() == RenderCommandOrder::WorldMutation)
            m_slots[m_writeIndex].m_commands.push_back(std::move(command));
        else
            command->Execute(*m_DX12Backend);
    }

    void GraphicsSystem::SetPresentTarget(const RenderTarget* target)
    {
        EnqueueCommand(std::make_unique<SetPresentTargetCommand>(target));
    }

    void GraphicsSystem::SetMissingMaterial(const Material* material)
    {
        if (!m_DX12Backend || !material)
            return;

        // 初期化中にメインスレッドで直接設定する
        m_DX12Backend->SetMissingMaterial(material);
        m_DX12Backend->SyncMaterial(DX12Resources::BuildMaterialSyncData(*material));
    }

    void GraphicsSystem::AddOverlayHook(std::unique_ptr<IOverlayHook> hook)
    {
        if (m_DX12Backend)
            m_DX12Backend->AddOverlayHook(std::move(hook));
    }

    void GraphicsSystem::ClearOverlayHooks()
    {
        if (m_DX12Backend)
            m_DX12Backend->ClearOverlayHooks();
    }

    void GraphicsSystem::OnWindowResized(int width, int height)
    {
        EnqueueCommand(std::make_unique<ResizeBackBufferCommand>(width, height));
    }

    void GraphicsSystem::Flush(bool waitForGpu)
    {
        if (!m_DX12Backend)
            return;

        if (m_renderThread.joinable())
        {
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [&] { return m_readIndex == DX12_FRAME_COUNT; });
            }

            // 提出済み枠がすべて消化されて静止した状態で計測結果を回収する
            if (m_collectTimings)
            {
                for (auto& slot : m_slots)
                {
                    if (slot.m_timings.m_frameNumber != 0)
                    {
                        m_completedTimings.push_back(slot.m_timings);
                        slot.m_timings = {};
                    }
                }
            }
        }

        if (waitForGpu)
            m_DX12Backend->WaitForGPU();
    }

    ID3D12Device* GraphicsSystem::GetInitDevice() const
    {
        if (m_renderThread.joinable())
            return nullptr;
        return m_DX12Backend ? m_DX12Backend->GetDevice() : nullptr;
    }

    ID3D12CommandQueue* GraphicsSystem::GetInitCommandQueue() const
    {
        if (m_renderThread.joinable())
            return nullptr;
        return m_DX12Backend ? m_DX12Backend->GetCommandQueue() : nullptr;
    }

    bool GraphicsSystem::PopRenderTimings(RenderTimings& out)
    {
        if (m_completedTimings.empty())
            return false;

        out = m_completedTimings.front();
        m_completedTimings.pop_front();
        return true;
    }

    bool GraphicsSystem::SubmitDynamic(const Matrix4x4_SIMD& worldMatrix, AssetHandle<Mesh> mesh,
        std::span<const Material* const> materials, std::span<const InstancePropertyOverride> overrides)
    {
        if (!s_instance || !s_instance->m_DX12Backend || !mesh.IsValid())
            return false;

        // 共有列が再確保されても参照できるよう、先頭位置と個数を記録する
        auto& packet = s_instance->m_slots[s_instance->m_writeIndex].m_packet;
        if (packet.m_dynamicSubmissions.size() + packet.m_uiItems.size() >= DX12Backend::MAX_DRAW_COUNT ||
            materials.size() > UINT32_MAX - packet.m_dynamicMaterials.size() ||
            overrides.size() > UINT32_MAX - packet.m_dynamicOverrides.size())
            return false;

        packet.m_dynamicSubmissions.push_back({ worldMatrix, mesh,
            static_cast<uint32_t>(packet.m_dynamicMaterials.size()), static_cast<uint32_t>(materials.size()),
            static_cast<uint32_t>(packet.m_dynamicOverrides.size()), static_cast<uint32_t>(overrides.size()) });
        packet.m_dynamicMaterials.insert(packet.m_dynamicMaterials.end(), materials.begin(), materials.end());
        if (!overrides.empty())
            packet.m_dynamicOverrides.insert(packet.m_dynamicOverrides.end(), overrides.begin(), overrides.end());
        return true;
    }

    bool GraphicsSystem::SubmitUI(const UIDrawItem& item)
    {
        if (!s_instance || !s_instance->m_DX12Backend || !item.m_mesh.IsValid())
            return false;

        auto& packet = s_instance->m_slots[s_instance->m_writeIndex].m_packet;
        if (packet.m_dynamicSubmissions.size() + packet.m_uiItems.size() >= DX12Backend::MAX_DRAW_COUNT)
            return false;

        packet.m_uiItems.push_back(item);
        return true;
    }

    void GraphicsSystem::EnqueueUpsertStatic(StaticRenderableData data)
    {
        if (s_instance)
            s_instance->EnqueueCommand(std::make_unique<UpsertStaticRenderableCommand>(std::move(data)));
    }

    void GraphicsSystem::EnqueueRemoveStatic(EntityHandle entity)
    {
        if (s_instance)
            s_instance->EnqueueCommand(std::make_unique<RemoveStaticRenderableCommand>(entity));
    }

    void GraphicsSystem::EnqueueClearStatic()
    {
        if (s_instance)
            s_instance->EnqueueCommand(std::make_unique<ClearStaticRenderablesCommand>());
    }

    void GraphicsSystem::SubmitCamera(const CameraSubmission& submission)
    {
        if (s_instance && s_instance->m_DX12Backend)
            s_instance->m_slots[s_instance->m_writeIndex].m_packet.m_cameras.push_back(submission);
    }

    void GraphicsSystem::SetGameCamera(const CameraConstants& camera, CameraClearMode clearMode)
    {
        if (s_instance)
        {
            s_instance->m_gameCamera = camera;
            s_instance->m_cameraClearMode = clearMode == CameraClearMode::Sky
                ? CameraClearMode::Sky : CameraClearMode::ClearColor;
        }
    }

    void GraphicsSystem::SubmitDirectionalLight(const DirectionalLightData& light)
    {
        if (s_instance && !s_instance->m_directionalLight)
            s_instance->m_directionalLight = light;
    }

    Vector2 GraphicsSystem::GetScreenSize()
    {
        return s_instance ? s_instance->m_screenSize : Vector2{};
    }

    bool GraphicsSystem::ResizeScreen(Vector2 size)
    {
        constexpr float maxDimension = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        if (!s_instance || !(size.x >= 1.0f && size.x <= maxDimension &&
            size.y >= 1.0f && size.y <= maxDimension) ||
            size.x != std::trunc(size.x) || size.y != std::trunc(size.y))
            return false;

        auto& screenSize = s_instance->m_screenSize;
        if (size.x == screenSize.x && size.y == screenSize.y)
            return true;

        // 再作成が成功してから投影と呼び出し側に新しい寸法を公開する
        if (!s_instance->m_gameTarget.Resize(static_cast<int>(size.x), static_cast<int>(size.y)))
            return false;
        screenSize = size;
        return true;
    }

    bool GraphicsSystem::NotifyRenderTargetResized(const RenderTarget* target, int width, int height)
    {
        if (!s_instance || !s_instance->m_DX12Backend || !target)
            return false;

        if (!s_instance->m_renderThread.joinable())
        {
            if (target == &s_instance->m_gameTarget)
                return s_instance->m_DX12Backend->ResizeScreen(width, height);
            return s_instance->m_DX12Backend->ResizeRenderTarget(target, width, height);
        }

        s_instance->EnqueueCommand(std::make_unique<ResizeRenderTargetCommand>(target, width, height));
        return true;
    }

    bool GraphicsSystem::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        if (!m_DX12Backend || !handle.IsValid() || !mesh.IsValid() ||
            mesh.m_handle.m_index != handle.m_index || mesh.m_handle.m_generation != handle.m_generation)
            return false;

        if (!m_renderThread.joinable())
            return m_DX12Backend->UploadMesh(handle, mesh);

        EnqueueCommand(std::make_unique<UploadMeshCommand>(handle, &mesh));
        return true;
    }

    bool GraphicsSystem::UploadTexture(
        AssetHandle<Texture> handle,
        const TextureDesc& desc,
        const void* pixels,
        size_t rowPitch,
        size_t slicePitch,
        std::shared_ptr<const void> pixelOwner)
    {
        if (!m_DX12Backend || !handle.IsValid() || !desc.IsValid() || !pixels ||
            rowPitch == 0 || slicePitch == 0)
            return false;

        if (!m_renderThread.joinable())
            return m_DX12Backend->UploadTexture(handle, desc, pixels, rowPitch, slicePitch);

        if (!pixelOwner)
        {
            auto copy = std::make_shared<std::vector<std::byte>>(
                static_cast<const std::byte*>(pixels),
                static_cast<const std::byte*>(pixels) + slicePitch);
            pixels = copy->data();
            pixelOwner = std::move(copy);
        }

        EnqueueCommand(std::make_unique<UploadTextureCommand>(
            handle, desc, pixels, rowPitch, slicePitch, std::move(pixelOwner)));
        return true;
    }

    void GraphicsSystem::Render()
    {
        if (!m_DX12Backend)
            return;

        if (!m_renderThread.joinable())
            StartRenderThread();

        // dirty な Material を同期し、Scene の Sky 設定を解決して現在枠のコマンドへ積む
        for (Material* dirty : Material::ConsumeDirtyMaterials())
        {
            if (dirty)
                EnqueueCommand(std::make_unique<SyncMaterialCommand>(DX12Resources::BuildMaterialSyncData(*dirty)));
        }

        const auto& settings = SceneSystem::GetSettings();
        const auto* skyTexture = AssetSystem::GetLoaded<Texture>(settings.m_skyTexture);
        const auto skyHandle = skyTexture ? skyTexture->m_handle : AssetHandle<Texture>{};
        if (skyHandle.m_index != m_lastSkyTexture.m_index ||
            skyHandle.m_generation != m_lastSkyTexture.m_generation)
        {
            m_lastSkyTexture = skyHandle;
            EnqueueCommand(std::make_unique<SetSkyTextureCommand>(skyHandle));
        }

        auto& writeSlot = m_slots[m_writeIndex];
        writeSlot.m_timings = {};
        writeSlot.m_packet.m_frameNumber = m_currentFrameNumber;
        writeSlot.m_packet.m_totalTime = TimeSystem::TotalTime();
        writeSlot.m_packet.m_light = std::exchange(m_directionalLight, std::nullopt);
        writeSlot.m_packet.m_skyMaterial = AssetSystem::GetLoaded<Material>(settings.m_skyMaterial);

        const auto clearMode = std::exchange(m_cameraClearMode, CameraClearMode::ClearColor);
        if (m_autoSubmitGameCamera)
        {
            auto camera = m_gameCamera;
            camera.m_frustum.m_aspect = m_screenSize.x / m_screenSize.y;
            camera.m_projection = camera.m_frustum.ToMatrix();
            writeSlot.m_packet.m_cameras.push_back({ &m_gameTarget, camera, clearMode, true });
        }

        // 現在枠を引き渡し、2枠とも満杯のときだけ空き枠ができるまで待機する
        const auto waitStart = std::chrono::steady_clock::now();
        bool waited = false;
        {
            std::unique_lock lock(m_mutex);
            const std::size_t submitted = m_writeIndex;
            m_writeIndex = (m_writeIndex + 1) % DX12_FRAME_COUNT;
            if (m_readIndex == DX12_FRAME_COUNT)
                m_readIndex = submitted;
            m_cv.notify_one();

            if (m_writeIndex == m_readIndex)
            {
                waited = true;
                m_cv.wait(lock, [&] { return m_writeIndex != m_readIndex; });
            }
        }
        m_lastRenderWaitMs = waited
            ? std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - waitStart).count()
            : 0.0f;

        // 空き枠になった過去フレームの計測結果を回収する
        if (m_collectTimings && m_slots[m_writeIndex].m_timings.m_frameNumber != 0)
        {
            m_completedTimings.push_back(m_slots[m_writeIndex].m_timings);
            m_slots[m_writeIndex].m_timings = {};
        }
    }

    void GraphicsSystem::RenderThreadMain()
    {
        for (;;)
        {
            std::size_t readIndex = DX12_FRAME_COUNT;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [&] { return m_readIndex != DX12_FRAME_COUNT || m_stopRequested; });
                if (m_readIndex == DX12_FRAME_COUNT && m_stopRequested)
                    break;
                readIndex = m_readIndex;
            }

            auto& slot = m_slots[readIndex];
            m_DX12Backend->Update();

            // 資源と Material を先に確定し、同種の更新は発行順に適用する
            std::ranges::stable_sort(slot.m_commands, {}, &IRenderCommand::GetOrder);
            for (auto& command : slot.m_commands)
            {
                if (command)
                {
                    command->Execute(*m_DX12Backend);
                    command.reset();
                }
            }
            slot.m_commands.clear();

            RenderTimings* timings = m_collectTimings ? &slot.m_timings : nullptr;
            if (timings)
                *timings = { .m_frameNumber = slot.m_packet.m_frameNumber };
            m_DX12Backend->RenderFrame(slot.m_packet, readIndex, timings);
            slot.m_packet.Clear();

            {
                std::lock_guard lock(m_mutex);
                const std::size_t nextRead = (readIndex + 1) % DX12_FRAME_COUNT;
                m_readIndex = (nextRead == m_writeIndex) ? DX12_FRAME_COUNT : nextRead;
            }
            m_cv.notify_one();
        }
    }
}
