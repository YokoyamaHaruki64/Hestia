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
#include "Asset/PropertyValues.h"
#include "Asset/ScreenEffect.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/RenderCommand.h"
#include "Job/JobSystem.h"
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

    void GraphicsSystem::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize, bool debugLayer)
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
        backend->Initialize(hWnd, width, height, initialGameSize, debugLayer);

        // ゲームカメラが提出される前の正射影を用意する
        const CameraProjection projection{ .type = CameraProjection::Type::Orthographic,
            .aspect = screenSize.x / screenSize.y, .nearZ = 0.1f, .farZ = 100.0f,
            .orthographicHeight = screenSize.y };
        m_gameCamera = CameraConstants::FromPose({}, Quaternion::Identity(), projection);

        // 受け渡し枠の提出列を予約し、序盤のフレームでの再確保を減らす
        for (auto& slot : m_slots)
        {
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
        assert(m_dx12Backend && !m_renderThread.joinable());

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
        m_settings.reset();
        m_toneMap = nullptr;
        if (s_instance == this)
            s_instance = nullptr;
    }

    void GraphicsSystem::EnqueueCommand(std::unique_ptr<IRenderCommand> command)
    {
        assert(m_dx12Backend);
        if (!command)
            return;

        // 起動の前後を問わず書き込み枠へ積み、次に引き渡すフレームの先頭で Order 順に消化させる
        m_slots[m_writeIndex].commands.push_back(std::move(command));
    }

    void GraphicsSystem::SetPresentTarget(const RenderTarget* target)
    {
        EnqueueCommand(std::make_unique<SetPresentTargetCommand>(target));
    }

    void GraphicsSystem::SetMissingMaterial(const Material* material)
    {
        if (!material)
            return;

        // 代替 Material の設定と定数の同期を、他の Material の同期と同じ順で消化させる
        EnqueueCommand(std::make_unique<SetMissingMaterialCommand>(material, DX12Resources::BuildMaterialSyncData(*material)));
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

    RenderObjects* GraphicsSystem::BeginRenderObjects(std::size_t rendererCount)
    {
        // Graphicsなしで ECS を動かす場合は書き込み先がない
        if (!s_instance)
            return nullptr;

        // ジョブの中では伸ばせないので、番号を配る前に全員が入る行数にする
        auto& objects = s_instance->m_slots[s_instance->m_writeIndex].packet.objects;
        s_instance->m_renderIds.Prepare(JobSystem::GetWorkerCount() + 1);

        // 前の物の行列を次の物が前フレームの値として読まないよう、空の行を 1 回渡してから再利用する
        auto& retired = s_instance->m_retiredRenderIds;
        for (const auto id : retired)
            s_instance->m_renderIds.Release(id);
        retired.clear();
        retired.swap(s_instance->m_pendingRenderIds);
        objects.Grow(s_instance->m_renderIds.GetCapacityFor(rendererCount + retired.size()));

        // 番号を配り直す前に空にし、新しい持ち主が書いた値を消さないようにする
        auto& released = s_instance->m_releasedRows[s_instance->m_writeIndex];
        for (const auto row : released)
            objects.bounds.SetEmpty(row);
        released.clear();
        return &objects;
    }

    std::uint32_t GraphicsSystem::AcquireRenderId()
    {
        assert(s_instance);
        return s_instance->m_renderIds.Acquire(JobSystem::GetThreadIndex());
    }

    void GraphicsSystem::ReleaseRenderId(std::uint32_t id)
    {
        if (!s_instance)
            return;

        // 引き渡した枠は描画中のことがあるので触らず、どの枠も次に書く直前に空にする
        for (auto& rows : s_instance->m_releasedRows)
            rows.push_back(id);
        s_instance->m_pendingRenderIds.push_back(id);
    }

    bool GraphicsSystem::SubmitUI(const UIDrawItem& item)
    {
        assert(s_instance);
        if (!item.mesh.IsValid())
            return false;

        s_instance->m_slots[s_instance->m_writeIndex].packet.uiItems.push_back(item);
        return true;
    }


    void GraphicsSystem::SyncStaticRenderables(StaticRenderableChanges changes)
    {
        assert(s_instance);
        if (!changes.IsEmpty())
            s_instance->EnqueueCommand(std::make_unique<SyncStaticRenderablesCommand>(std::move(changes)));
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
        const Material* backgroundMaterial, [[maybe_unused]] std::string_view name)
    {
        if (s_instance)
        {
            s_instance->m_gameCamera = camera;
#if HESTIA_PROFILE_COUNTERS
            s_instance->m_gameCameraName = name.empty() ? "DefaultCamera" : name;
#endif
            // 未知の値は ClearColor として扱う
            s_instance->m_cameraClearMode = clearMode == CameraClearMode::Material
                ? CameraClearMode::Material : CameraClearMode::ClearColor;
            s_instance->m_gameBackgroundMaterial = backgroundMaterial;
        }
    }

    CameraSubmission GraphicsSystem::GetGameCameraSubmission() const
    {
        // ゲーム描画先の現在の寸法でアスペクト比と投影を作り直す
        auto camera = m_gameCamera;
        const int width = m_gameTarget.GetWidth();
        const int height = m_gameTarget.GetHeight();
        if (width > 0 && height > 0)
        {
            camera.frustum.aspect = static_cast<float>(width) / static_cast<float>(height);
            camera.projection = camera.frustum.ToMatrix();
        }

        CameraSubmission submission{ &m_gameTarget, camera, m_cameraClearMode, m_gameBackgroundMaterial, true, width, height };
#if HESTIA_PROFILE_COUNTERS
        submission.name = m_gameCameraName;
#endif
        return submission;
    }

    void GraphicsSystem::SubmitDirectionalLight(const DirectionalLightData& light)
    {
        assert(s_instance);
        if (!s_instance->m_directionalLight)
            s_instance->m_directionalLight = light;
    }

    bool GraphicsSystem::AcceptsRenderSettings(std::int32_t priority)
    {
        return s_instance && (!s_instance->m_settings || priority > s_instance->m_settingsPriority);
    }

    void GraphicsSystem::SubmitRenderSettings(RenderSettings settings, std::int32_t priority)
    {
        assert(s_instance);
        s_instance->m_settings = std::move(settings);
        s_instance->m_settingsPriority = priority;
    }

    void GraphicsSystem::RegisterScreenEffect(const ScreenEffect& effect)
    {
        if (s_instance)
            s_instance->EnqueueCommand(std::make_unique<RegisterScreenEffectCommand>(effect));
    }

    void GraphicsSystem::SyncShadingModel(const LightingShader& shader, PackedProperties properties)
    {
        if (s_instance)
            s_instance->EnqueueCommand(std::make_unique<SyncShadingModelCommand>(shader, std::move(properties)));
    }

    void GraphicsSystem::LoadToneMap()
    {
        // SDK の一部なので、読めなければ壊れた環境とみなして終了する
        m_toneMap = AssetSystem::Get(AssetSystem::Load<ScreenEffect>("Shaders/ScreenShaders/ToneMap.scrsh"));
        if (!m_toneMap)
            Logger::Fatal("Could not load the built-in ToneMap. See the log for details.");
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
        // 再作成はコマンドで次のフレーム先頭へ遅延させるため、成否を待たずに確定する
        return s_instance->m_gameTarget.Resize(static_cast<int>(size.x), static_cast<int>(size.y));
    }

    bool GraphicsSystem::NotifyRenderTargetResized(const RenderTarget* target, int width, int height)
    {
        assert(s_instance);
        if (!target)
            return false;

        // 次のフレーム先頭で反映するため、結果を待たずに true を返す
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

        // CPU Mesh を借用したままコマンドで渡し、レンダースレッドで転送する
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
        // レンダースレッドは Engine の初期化中に起動済み
        assert(m_dx12Backend && m_renderThread.joinable());

        // dirty な Material を同期して現在枠のコマンドへ積む
        for (Material* dirty : Material::ConsumeDirtyMaterials())
        {
            if (dirty)
                EnqueueCommand(std::make_unique<SyncMaterialCommand>(DX12Resources::BuildMaterialSyncData(*dirty)));
        }


        // フレーム全体の値と、今フレーム最初に提出された平行光を Packet へ移す
        auto& writeSlot = m_slots[m_writeIndex];
        writeSlot.packet.frameNumber = m_currentFrameNumber;
        writeSlot.packet.profileMode = m_currentProfileMode;
        writeSlot.packet.totalTime = TimeSystem::TotalTime();
        writeSlot.packet.light = std::exchange(m_directionalLight, std::nullopt);

        // Volume がなければ、既定の値の ToneMap だけを実行する
        if (!m_settings)
        {
            m_settings.emplace();
            if (m_toneMap)
                m_settings->effects.push_back({ m_toneMap, true, PropertyValues{}.Pack(m_toneMap->layout) });
        }
        writeSlot.packet.settings = std::move(*m_settings);
        m_settings.reset();

        // 番号を配り終えたので、カリングする行数を確定する
        writeSlot.packet.objects.count = m_renderIds.GetEnd();

        // 背景モードと背景 Material は今回の Render だけに使い、提出の後に ClearColor と null へ戻す
        if (m_autoSubmitGameCamera)
            writeSlot.packet.cameras.push_back(GetGameCameraSubmission());
        m_cameraClearMode = CameraClearMode::ClearColor;
        m_gameBackgroundMaterial = nullptr;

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
                HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::FrameSetup);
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
