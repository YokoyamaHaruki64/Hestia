/*=============================================================================

 File   : GraphicsSystem.cpp
 Desc   : GraphicsSystem の初期化、Asset Upload、描画受付を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/GraphicsSystem.h"

#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/RenderCommand.h"
#include "Scene/SceneSystem.h"
#include "Time/TimeSystem.h"
#include <algorithm>
#include <utility>

namespace Hestia
{
    GraphicsSystem::GraphicsSystem() = default;

    GraphicsSystem::~GraphicsSystem()
    {
        Finalize();
    }

    void GraphicsSystem::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize)
    {
        assert(s_instance == nullptr);

        // ゲーム描画先の初期寸法を確定してから Backend を初期化する。D3D12／DXGI の失敗は Backend の中で Fatal になる
        auto backend = std::make_unique<DX12Backend>();
        const Vector2 screenSize = initialGameSize.x >= 1.0f && initialGameSize.y >= 1.0f
            ? initialGameSize
            : Vector2{ static_cast<float>(width), static_cast<float>(height) };
        m_cameraClearMode = CameraClearMode::ClearColor;
        m_gameTarget.SetInitialSize(static_cast<int>(screenSize.x), static_cast<int>(screenSize.y));
        backend->SetGameTarget(&m_gameTarget);
        backend->Initialize(hWnd, width, height, initialGameSize);

        // ゲームカメラが提出される前の正射影を用意する
        const CameraProjection projection{ .type = CameraProjection::Type::Orthographic,
            .aspect = screenSize.x / screenSize.y, .nearZ = 0.1f, .farZ = 100.0f,
            .orthographicHeight = screenSize.y };
        m_gameCamera = CameraConstants::FromPose({}, Quaternion::Identity(), projection);

        // 受け渡し枠の提出列を予約し、序盤のフレームでの再確保を減らす
        for (auto& slot : m_slots)
        {
            slot.packet.dynamicSubmissions.reserve(1024);
            slot.packet.dynamicMaterials.reserve(1024);
            slot.packet.uiItems.reserve(128);
        }

        // 初期化がすべて済んでから static 提出 API の接続先にする
        m_writeIndex = 0;
        m_readIndex = DX12_FRAME_COUNT;
        m_stopRequested = false;
        m_dx12Backend = std::move(backend);
        s_instance = this;
    }

    void GraphicsSystem::StartRenderThread()
    {
        assert(m_dx12Backend);
        if (m_renderThread.joinable())
            return;

        m_stopRequested = false;
        m_readIndex = DX12_FRAME_COUNT;
        m_renderThread = std::thread(&GraphicsSystem::RenderThreadMain, this);
    }

    void GraphicsSystem::StopRenderThread()
    {
        if (!m_renderThread.joinable())
            return;

        // 引き渡し済みの枠と GPU の完了を待ってから停止を要求する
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
        // Backend をレンダースレッドから切り離してから解放する
        StopRenderThread();

        if (m_dx12Backend)
        {
            m_dx12Backend->Finalize();
            m_dx12Backend.reset();
        }

        for (auto& slot : m_slots)
        {
            slot.commands.clear();
            slot.packet.Clear();
        }
        m_writeIndex = 0;
        m_readIndex = DX12_FRAME_COUNT;
        m_stopRequested = false;
        m_directionalLight.reset();
        if (s_instance == this)
            s_instance = nullptr;
    }

    void GraphicsSystem::EnqueueCommand(std::unique_ptr<IRenderCommand> command)
    {
        assert(m_dx12Backend);
        if (!command)
            return;

        // 初回 Render 前の Static も、そのフレームの Material 同期を待つ
        if (m_renderThread.joinable() || command->GetOrder() == RenderCommandOrder::WorldMutation)
            m_slots[m_writeIndex].commands.push_back(std::move(command));
        else
            command->Execute(*m_dx12Backend);
    }

    void GraphicsSystem::SetPresentTarget(const RenderTarget* target)
    {
        EnqueueCommand(std::make_unique<SetPresentTargetCommand>(target));
    }

    void GraphicsSystem::SetMissingMaterial(const Material* material)
    {
        assert(m_dx12Backend);
        if (!material)
            return;

        // 初期化中にメインスレッドで直接設定する
        m_dx12Backend->SetMissingMaterial(material);
        m_dx12Backend->SyncMaterial(DX12Resources::BuildMaterialSyncData(*material));
    }

    void GraphicsSystem::AddOverlayHook(std::unique_ptr<IOverlayHook> hook)
    {
        // レンダースレッドの起動前か Flush 後に呼ばれる前提で、Backend を直接操作する
        if (m_dx12Backend)
            m_dx12Backend->AddOverlayHook(std::move(hook));
    }

    void GraphicsSystem::ClearOverlayHooks()
    {
        // AddOverlayHook と同じく、レンダースレッドが Backend を使っていない間だけ呼ぶ
        if (m_dx12Backend)
            m_dx12Backend->ClearOverlayHooks();
    }

    void GraphicsSystem::OnWindowResized(int width, int height)
    {
        EnqueueCommand(std::make_unique<ResizeBackBufferCommand>(width, height));
    }

    void GraphicsSystem::Flush(bool waitForGpu)
    {
        assert(m_dx12Backend);

        // レンダースレッドが引き渡し済みの枠をすべて処理し終えるまで待つ
        if (m_renderThread.joinable())
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [&] { return m_readIndex == DX12_FRAME_COUNT; });
        }

        if (waitForGpu)
            m_dx12Backend->WaitForGPU();
    }

    ID3D12Device* GraphicsSystem::GetInitDevice() const
    {
        // 起動後の Backend はレンダースレッド専有のため、初期化中だけ渡す
        if (m_renderThread.joinable())
            return nullptr;
        return m_dx12Backend ? m_dx12Backend->GetDevice() : nullptr;
    }

    ID3D12CommandQueue* GraphicsSystem::GetInitCommandQueue() const
    {
        if (m_renderThread.joinable())
            return nullptr;
        return m_dx12Backend ? m_dx12Backend->GetCommandQueue() : nullptr;
    }

    bool GraphicsSystem::SubmitDynamic(const Matrix4x4_SIMD& worldMatrix, AssetHandle<Mesh> mesh,
        std::span<const Material* const> materials, std::span<const InstancePropertyOverride> overrides)
    {
        assert(s_instance);
        if (!mesh.IsValid())
            return false;

        // 共有列が再確保されても参照できるよう、先頭位置と個数を記録する
        auto& packet = s_instance->m_slots[s_instance->m_writeIndex].packet;
        if (packet.dynamicSubmissions.size() + packet.uiItems.size() >= DX12Backend::MAX_DRAW_COUNT ||
            materials.size() > UINT32_MAX - packet.dynamicMaterials.size() ||
            overrides.size() > UINT32_MAX - packet.dynamicOverrides.size())
            return false;

        packet.dynamicSubmissions.push_back({ worldMatrix, mesh,
            static_cast<uint32_t>(packet.dynamicMaterials.size()), static_cast<uint32_t>(materials.size()),
            static_cast<uint32_t>(packet.dynamicOverrides.size()), static_cast<uint32_t>(overrides.size()) });
        packet.dynamicMaterials.insert(packet.dynamicMaterials.end(), materials.begin(), materials.end());
        if (!overrides.empty())
            packet.dynamicOverrides.insert(packet.dynamicOverrides.end(), overrides.begin(), overrides.end());
        return true;
    }

    bool GraphicsSystem::SubmitUI(const UIDrawItem& item)
    {
        assert(s_instance);
        if (!item.mesh.IsValid())
            return false;

        auto& packet = s_instance->m_slots[s_instance->m_writeIndex].packet;
        if (packet.dynamicSubmissions.size() + packet.uiItems.size() >= DX12Backend::MAX_DRAW_COUNT)
            return false;

        packet.uiItems.push_back(item);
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
        assert(s_instance);

        // 描画先の寸法はメインスレッドで書き換わるため、提出時点の値を Packet へ写す
        auto& stored = s_instance->m_slots[s_instance->m_writeIndex].packet.cameras.emplace_back(submission);
        if (stored.target)
        {
            stored.targetWidth = stored.target->GetWidth();
            stored.targetHeight = stored.target->GetHeight();
        }
    }

    void GraphicsSystem::SetGameCamera(const CameraConstants& camera, CameraClearMode clearMode,
        [[maybe_unused]] std::string_view name)
    {
        if (s_instance)
        {
            s_instance->m_gameCamera = camera;
#if HESTIA_PROFILE_COUNTERS
            s_instance->m_gameCameraName = name.empty() ? "DefaultCamera" : name;
#endif
            // 未知の値は ClearColor として扱う
            s_instance->m_cameraClearMode = clearMode == CameraClearMode::Sky
                ? CameraClearMode::Sky : CameraClearMode::ClearColor;
        }
    }

    void GraphicsSystem::SubmitDirectionalLight(const DirectionalLightData& light)
    {
        assert(s_instance);
        if (!s_instance->m_directionalLight)
            s_instance->m_directionalLight = light;
    }

    Vector2 GraphicsSystem::GetScreenSize()
    {
        assert(s_instance);
        return s_instance->m_gameTarget.GetSize();
    }

    bool GraphicsSystem::ResizeScreen(Vector2 size)
    {
        constexpr float maxDimension = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        assert(s_instance);
        if (!(size.x >= 1.0f && size.x <= maxDimension &&
            size.y >= 1.0f && size.y <= maxDimension) ||
            size.x != std::trunc(size.x) || size.y != std::trunc(size.y))
            return false;

        // RenderTarget は反映を受け付けた寸法だけを確定し、投影と呼び出し側はその寸法を使う
        // レンダースレッド起動後は再作成をコマンドで遅延させるため、成否を待たずに確定する
        return s_instance->m_gameTarget.Resize(static_cast<int>(size.x), static_cast<int>(size.y));
    }

    bool GraphicsSystem::NotifyRenderTargetResized(const RenderTarget* target, int width, int height)
    {
        assert(s_instance);
        if (!target)
            return false;

        // 起動前は即時に反映し、起動後は次のフレーム先頭で反映するため結果を待たずに true を返す
        if (!s_instance->m_renderThread.joinable())
        {
            if (target == &s_instance->m_gameTarget)
                return s_instance->m_dx12Backend->ResizeScreen(width, height);
            return s_instance->m_dx12Backend->ResizeRenderTarget(target, width, height);
        }

        s_instance->EnqueueCommand(std::make_unique<ResizeRenderTargetCommand>(target, width, height));
        return true;
    }

    bool GraphicsSystem::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        assert(s_instance && s_instance->m_dx12Backend);
        auto& self = *s_instance;
        if (!handle.IsValid() || !mesh.IsValid() ||
            mesh.handle.index != handle.index || mesh.handle.generation != handle.generation)
            return false;

        if (!self.m_renderThread.joinable())
            return self.m_dx12Backend->UploadMesh(handle, mesh);

        // 起動後は CPU Mesh を借用したままコマンドで渡し、レンダースレッドで転送する
        self.EnqueueCommand(std::make_unique<UploadMeshCommand>(handle, &mesh));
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
        assert(s_instance && s_instance->m_dx12Backend);
        auto& self = *s_instance;
        if (!handle.IsValid() || !desc.IsValid() || !pixels ||
            rowPitch == 0 || slicePitch == 0)
            return false;

        if (!self.m_renderThread.joinable())
            return self.m_dx12Backend->UploadTexture(handle, desc, pixels, rowPitch, slicePitch);

        // 所有者がない画素はコマンドの消化まで有効とは限らないため、コピーして所有させる
        if (!pixelOwner)
        {
            auto copy = std::make_shared<std::vector<std::byte>>(
                static_cast<const std::byte*>(pixels),
                static_cast<const std::byte*>(pixels) + slicePitch);
            pixels = copy->data();
            pixelOwner = std::move(copy);
        }

        self.EnqueueCommand(std::make_unique<UploadTextureCommand>(
            handle, desc, pixels, rowPitch, slicePitch, std::move(pixelOwner)));
        return true;
    }

    void GraphicsSystem::Render()
    {
        assert(m_dx12Backend);

        if (!m_renderThread.joinable())
            StartRenderThread();

        // dirty な Material を同期し、Scene の Sky 設定を解決して現在枠のコマンドへ積む
        for (Material* dirty : Material::ConsumeDirtyMaterials())
        {
            if (dirty)
                EnqueueCommand(std::make_unique<SyncMaterialCommand>(DX12Resources::BuildMaterialSyncData(*dirty)));
        }

        const auto& settings = SceneSystem::GetSettings();
        const auto* skyTexture = AssetSystem::GetLoaded<Texture>(settings.skyTexture);
        const auto skyHandle = skyTexture ? skyTexture->handle : AssetHandle<Texture>{};
        if (skyHandle.index != m_lastSkyTexture.index ||
            skyHandle.generation != m_lastSkyTexture.generation)
        {
            m_lastSkyTexture = skyHandle;
            EnqueueCommand(std::make_unique<SetSkyTextureCommand>(skyHandle));
        }

        // フレーム全体の値と、今フレーム最初に提出された平行光を Packet へ移す
        auto& writeSlot = m_slots[m_writeIndex];
        writeSlot.packet.frameNumber = m_currentFrameNumber;
        writeSlot.packet.profileMode = m_currentProfileMode;
        writeSlot.packet.totalTime = TimeSystem::TotalTime();
        writeSlot.packet.light = std::exchange(m_directionalLight, std::nullopt);
        writeSlot.packet.skyMaterial = AssetSystem::GetLoaded<Material>(settings.skyMaterial);

        // 背景モードは今回の Render だけに使い、ClearColor へ戻す
        const auto clearMode = std::exchange(m_cameraClearMode, CameraClearMode::ClearColor);
        if (m_autoSubmitGameCamera)
        {
            // ゲーム描画先の現在の寸法でアスペクト比と投影を作り直して提出する
            auto camera = m_gameCamera;
            camera.frustum.aspect = static_cast<float>(m_gameTarget.GetWidth()) / static_cast<float>(m_gameTarget.GetHeight());
            camera.projection = camera.frustum.ToMatrix();
            auto& submission = writeSlot.packet.cameras.emplace_back(&m_gameTarget, camera, clearMode, true,
                m_gameTarget.GetWidth(), m_gameTarget.GetHeight());
#if HESTIA_PROFILE_COUNTERS
            submission.name = m_gameCameraName;
#else
            (void)submission;
#endif
        }

        // 現在枠を引き渡し、2枠とも満杯のときだけ空き枠ができるまで待機する
        std::unique_lock lock(m_mutex);
        const std::size_t submitted = m_writeIndex;
        m_writeIndex = (m_writeIndex + 1) % DX12_FRAME_COUNT;
        // レンダースレッドが待機中なら、今引き渡した枠から処理させる
        if (m_readIndex == DX12_FRAME_COUNT)
            m_readIndex = submitted;
        m_cv.notify_one();

        if (m_writeIndex == m_readIndex)
        {
            HE_PROFILE_BREAKDOWN(MainBreakdownCategory::RenderWait);
            m_cv.wait(lock, [&] { return m_writeIndex != m_readIndex; });
        }
    }

    void GraphicsSystem::RenderThreadMain()
    {
        // 描画処理のスレッドを識別できるようにする
        SetThreadDescription(GetCurrentThread(), L"Render");

        for (;;)
        {
            // 枠の引き渡しを待つ。停止要求があっても引き渡し済みの枠は処理してから抜ける
            std::size_t readIndex = DX12_FRAME_COUNT;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [&] { return m_readIndex != DX12_FRAME_COUNT || m_stopRequested; });
                if (m_readIndex == DX12_FRAME_COUNT && m_stopRequested)
                    break;
                readIndex = m_readIndex;
            }

            // 処理中の枠はメインが書き込まないため、ロックを外して消化する
            auto& slot = m_slots[readIndex];
            Profiler::BeginRenderFrame(slot.packet.frameNumber, slot.packet.profileMode);
            {
                HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::SyncCommands);
                m_dx12Backend->Update();

                // 資源と Material を先に確定し、同種の更新は発行順に適用する
                std::ranges::stable_sort(slot.commands, {}, &IRenderCommand::GetOrder);
                for (auto& command : slot.commands)
                    command->Execute(*m_dx12Backend);
                slot.commands.clear();
            }

            m_dx12Backend->RenderFrame(slot.packet, readIndex);
            Profiler::EndRenderFrame();
            slot.packet.Clear();

            // 次の枠が引き渡し済みなら続けて処理し、なければ未処理なしに戻してメインへ通知する
            {
                std::lock_guard lock(m_mutex);
                const std::size_t nextRead = (readIndex + 1) % DX12_FRAME_COUNT;
                m_readIndex = (nextRead == m_writeIndex) ? DX12_FRAME_COUNT : nextRead;
            }
            m_cv.notify_one();
        }
    }
}
