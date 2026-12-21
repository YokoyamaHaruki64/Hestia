/*=============================================================================

 File   : DX12Backend.cpp
 Desc   : DX12 の機能クラスを初期化し、描画要求を委譲する。

------------------------------------------------------------------------------

 Date   : 2026/09/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/DX12Backend.h"

#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/RenderPassUtility.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
#include "Job/JobSystem.h"
#include <algorithm>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace Hestia
{
    void DX12Backend::AddOverlayHook(std::unique_ptr<IOverlayHook> hook)
    {
        if (!hook)
            return;

        m_overlayHooks.push_back(std::move(hook));
    }

    void DX12Backend::ClearOverlayHooks()
    {
        m_overlayHooks.clear();
    }

    void DX12Backend::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize, bool debugLayer)
    {
        assert(!m_device.GetDevice() && hWnd);
        if (width <= 0 || height <= 0)
            Logger::Fatal("The window client area is empty (" + std::to_string(width) + "x" + std::to_string(height) + ")");

        // ゲーム描画先の初期寸法。未指定ならクライアント寸法を使う
        const SIZE screenSize = initialGameSize.x >= 1.0f && initialGameSize.y >= 1.0f
            ? SIZE{ static_cast<LONG>(initialGameSize.x), static_cast<LONG>(initialGameSize.y) }
            : SIZE{ width, height };

        // Device と Queue を先に作り、描画先と Descriptor が同じ Device を使う
        // D3D12／DXGI の失敗は各呼び出しの中で Fatal になり、戻らない
        ComPtr<IDXGIFactory7> factory;
        bool forceWarp = false;
#if HESTIA_TEST
        forceWarp = m_forceWarp;
#endif
        m_device.CreateDevice(factory, forceWarp, debugLayer);
        m_device.CreateQueue();
        m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height);
        m_descriptors.Initialize(m_device.GetDevice());
        m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors);
        m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, m_gameTarget, screenSize.cx, screenSize.cy);

        // 転送と描画でフェンスを共用し、Material と System の既定 Texture を先に用意する
        UINT64 timestampFrequency = 0;
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
        timestampFrequency = m_device.GetTimestampFrequency();
#endif
        m_frames.CreateCommandLists(m_device.GetDevice(), timestampFrequency);
        m_resources.Initialize(m_device.GetDevice());
        m_device.CreateFence();
        m_resources.CreateDefaultTextures(m_device, m_descriptors);
        m_resources.SubmitUploads(m_device);

        // フレームを受け付ける前に、固定の描画設定を確保する
        m_pipelines.Initialize(m_device.GetDevice());

        // 全資源がそろってからフレームの受け付けを開始する
        m_clientSize = { width, height };
        m_isInitialized = true;
    }

    void DX12Backend::Finalize()
    {
        // 新規要求を止め、アップロードや描画が参照している資源の使用が終わってから解放する。
        m_isInitialized = false;
        m_device.WaitForGPU();

        // 資源を借用する作業列とフックを先に捨て、所有資源は依存される側を後に解放する
        ClearOverlayHooks();
        m_shadowPass = {};
        m_forwardPass = {};
        m_uiPass = {};
        m_passOutputs.clear();
        m_passJobs.clear();
        m_submitLists.clear();
        m_world.Clear();
        m_resolvedMaterials.clear();
        m_views.clear();
        m_staticInstancesStale = false;
        m_resources.Finalize();
        m_frames.Finalize();
        m_presentation.Finalize();
        m_pipelines.Finalize();
        m_descriptors.Finalize();
        m_device.Finalize();
        m_clientSize = {};
#if HESTIA_PROFILER_ENABLED
        m_nextMemorySample = {};
#endif
    }

    void DX12Backend::Update()
    {
        if (m_isInitialized)
            m_resources.Update(m_device);
    }

    bool DX12Backend::ResizeBackBuffer(int width, int height)
    {
        if (!m_isInitialized)
            return false;

        // 最小化中は BackBuffer を作り直さず、{0, 0} にして Present だけを止める
        if (width <= 0 || height <= 0)
        {
            m_clientSize = { 0, 0 };
            return true;
        }

        if (m_clientSize.cx == width && m_clientSize.cy == height)
            return true;

        // GPU が旧 BackBuffer を使い終えてから作り直す
        m_device.WaitForGPU();
        m_presentation.ResizeBackBuffers(m_device.GetDevice(), m_descriptors, width, height);
        m_clientSize = { width, height };
        return true;
    }

    bool DX12Backend::ResizeScreen(int width, int height)
    {
        if (!ResizeRenderTarget(m_gameTarget, width, height))
            return false;

        // オーバーレイなしの Game 構成では BackBuffer も同じ寸法に揃える
        if (m_overlayHooks.empty() && m_presentTarget == m_gameTarget)
            return ResizeBackBuffer(width, height);
        return true;
    }

    bool DX12Backend::ResizeRenderTarget(const RenderTarget* target, int width, int height)
    {
        if (!m_isInitialized || !target)
            return false;
        if (m_presentation.HasTargetWithSize(target, width, height))
            return true;
        // 既存資源を置き換える場合だけ、GPU の使用完了を待つ
        if (m_presentation.FindTarget(target))
            m_device.WaitForGPU();
        return m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, target, width, height) != nullptr;
    }

    void DX12Backend::RenderFrame(RenderFramePacket& packet, std::size_t slotIndex)
    {
        // フレーム先頭のコマンドで記録した転送を、描画より先に 1 回で送信する
        m_resources.SubmitUploads(m_device);

        if (!BeginFrameInternal(packet))
            return;

        // Frame Setup で確定した資源と計画を、パスのジョブは読むだけにする
        PassExecuteContext context{ m_frames, m_resources, m_descriptors, m_pipelines, m_world, m_views };
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
        context.lightName = m_lightName;
        context.countStats = Profiler::IsRecordingRenderFrame();
#endif

        // パスを並列に記録してから、パス間のリストを挟んで提出順に並べる
        ExecutePasses(context);
        SubmitPasses();
        EndFrameInternal(slotIndex);
    }

    bool DX12Backend::BeginFrameInternal(const RenderFramePacket& packet)
    {
        if (!m_isInitialized)
            return false;

        // BackBuffer が 0 寸法の最小化中はメイン SwapChain へ出力しない
        m_views.clear();
        m_presentMain = m_clientSize.cx > 0 && m_clientSize.cy > 0;

        // 最小化中かつオーバーレイ・描画先ともになければこのフレームは描画しない
        if (!m_presentMain && packet.cameras.empty() && m_overlayHooks.empty())
            return false;

        // 描画先を確保できたカメラだけをビューとして積む
        auto* device = m_device.GetDevice();
        for (const auto& submission : packet.cameras)
        {
            if (!submission.target)
                continue;

            // メインスレッド所有の target は読まず、提出時に写した寸法を使う
            const int width = submission.targetWidth;
            const int height = submission.targetHeight;
            DXRenderTarget* colorTarget = m_presentation.FindTarget(submission.target);
            if (!colorTarget && width > 0 && height > 0)
                colorTarget = m_presentation.EnsureColorTarget(device, m_descriptors, submission.target, width, height);
            if (!colorTarget)
                continue;

            m_views.push_back({
                submission.target, { colorTarget, nullptr },
                submission.camera, submission.clearMode, m_resources.GetMaterial(submission.backgroundMaterial),
                submission.renderUI
            });
#if HESTIA_PROFILE_COUNTERS
            m_views.back().name = submission.name.empty() ? "Camera" : submission.name;
#endif
        }

        const PerFrameConstants frameConstants{ packet.totalTime };
        // GPU 計測を行う構成だけフレーム番号を渡し、0 は計測なしを表す
        std::uint64_t gpuFrameId = 0;
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
        gpuFrameId = packet.frameNumber;
#endif
        m_frames.BeginDraw(m_device, m_pipelines, m_descriptors, !m_views.empty(), frameConstants,
            gpuFrameId, packet.profileMode);

        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::FrameSetup);

        // 未提出時はモデル確認用のライトを影なしで使う
        const DirectionalLightData fallback{ Vector3{ 0.4f, -0.7f, 0.6f }.Normalized(),
            { 1.0f, 1.0f, 1.0f }, 2.5f };
        const auto& light = packet.light ? *packet.light : fallback;
#if HESTIA_PROFILE_COUNTERS
        m_lightName = light.name.empty() ? "DirectionalLight" : light.name;
#endif
        for (auto& view : m_views)
        {
            // ビュー単位で光源定数を作り、影を描くビューだけ描画先の ShadowMap を確保する
            auto constants = ShadowPass::BuildLightConstants(view.camera, light);
            auto& shadowMap = view.targets.shadowMap;
            if (constants.cascadeCount != 0)
                shadowMap = m_presentation.EnsureShadowMap(device, m_descriptors, view.target);

            // 影を描かないビューには共用 null SRV を渡す
            constants.shadowMapIndex = shadowMap ? shadowMap->depthSrvIndex : m_descriptors.GetNullShadowMapIndex();
            // 深度配列のないビューと、カスケード数に DSV が足りないビューは影を描かない
            view.drawsShadow = shadowMap && shadowMap->dsvs.size() >= view.camera.cascadeCount;

            // カメラ定数、Forward 用ライト定数、カスケードごとのライト定数を今フレームの Upload 領域へ書く
            const CameraShaderConstants camera{ view.camera.view, view.camera.projection, view.camera.position };
            view.cameraAddress = m_frames.UploadDrawData(std::as_bytes(std::span(&camera, 1)));
            view.lightAddress = m_frames.UploadDrawData(std::as_bytes(std::span(&constants, 1)));
            for (std::size_t cascade = 0; cascade < constants.cascadeCount; ++cascade)
            {
                // カリングにも Shader に渡すものと同じ光源側余白込みの行列を使う
                view.shadowViewProjections[cascade] = constants.shadowViewProjections[cascade];
                constants.cascadeIndex = static_cast<std::uint32_t>(cascade);
                view.shadowLightAddresses[cascade] = m_frames.UploadDrawData(std::as_bytes(std::span(&constants, 1)));
            }

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
            // カスケードの区間がジョブの中で親を指せるよう、Shadow の区間を発行前に予約する
            if (view.drawsShadow)
                view.gpuShadowScope = m_frames.AllocateGpuScope("Shadow", GpuBreakdownCategory::Shadow, NO_PARENT_SCOPE);
#endif
        }

        // 提出の解決結果を全ビューで共有する
        if (!m_views.empty())
        {
            ResolveSubmissions(packet);
            m_uiPass.Prepare(packet.uiItems, m_resources, m_missingMaterial);
            PrepareFrame();
        }

        return true;
    }

    void DX12Backend::PrepareFrame()
    {
        // Shader の差し替えがあったフレームだけ、上書き値を持つ Static を詰め直す
        if (m_staticInstancesStale)
        {
            m_world.RefreshStaticInstances();
            m_staticInstancesStale = false;
        }

        // 記録中に PSO の作成と定数の転送が起きないよう、同期済みの全 Material を先に解決する
        auto* device = m_device.GetDevice();
        m_resources.ForEachMaterial([&](const DXMaterial& material)
        {
            if (!material.shader)
                return;

            for (const auto& pass : material.shader->GetPasses())
                m_pipelines.PrepareMaterialPipeline(device, pass);
            m_frames.PrepareMaterial(material);
        });

        // パスのビューごとの作業データと出力をビュー数に合わせる
        m_shadowPass.PrepareViews(m_views.size());
        m_forwardPass.PrepareViews(m_views.size());
        m_passOutputs.resize(m_views.size() * static_cast<std::size_t>(PassSlot::Count));
        for (auto& output : m_passOutputs)
            output.Clear();
    }

    void DX12Backend::SyncMaterial(const MaterialSyncData& data)
    {
        // 既存の Material の Shader が変わると、上書き値を持つ Static のパック済みデータのレイアウトが古くなる
        const auto* existing = m_resources.GetMaterial(data.key);
        if (existing && existing->shader != data.shader)
            m_staticInstancesStale = true;
        m_resources.SyncMaterial(data);
    }

    void DX12Backend::ResolveMaterials(const DXMesh& mesh, std::span<const Material* const> slots,
        std::vector<const DXMaterial*>& materials) const
    {
        // SubMesh 順に揃え、未指定の Slot には代替 Material を割り当てる
        materials.clear();
        materials.reserve(mesh.subMeshes.size());
        for (const auto& subMesh : mesh.subMeshes)
        {
            const auto slot = subMesh.materialSlot;
            const auto* material = slot < slots.size() ? slots[slot] : nullptr;
            materials.push_back(m_resources.GetMaterial(material ? material : m_missingMaterial));
        }
    }

    void DX12Backend::SyncStatic(const StaticRenderableChanges& changes)
    {
        // 旧 Scene の解除を先に行い、同じフレームで登録する新 Scene の Static を残す
        if (changes.clear)
            m_world.ClearStatic();
        for (const auto entity : changes.removed)
            m_world.RemoveStatic(entity);
        for (const auto& data : changes.upserted)
            UpsertStatic(data);
    }

    void DX12Backend::UpsertStatic(const StaticRenderableData& data)
    {
        // Mesh 解決に失敗した場合も差し替え前の描画を残さない
        const auto* mesh = m_resources.GetMesh(data.mesh);
        if (!mesh)
        {
            m_world.RemoveStatic(data.entity);
            return;
        }

        std::vector<const DXMaterial*> materials;
        ResolveMaterials(*mesh, data.materials, materials);
        m_world.UpsertStatic(data.entity, mesh, std::move(materials), data.worldMatrix,
            data.boundsCenter, data.boundsExtents, data.overrides);
    }

    void DX12Backend::ResolveSubmissions(const RenderFramePacket& packet)
    {
        // Dynamic は毎フレーム更新し、解決した参照を全ビューで共有する。領域は全区画の合計で見積もる
        std::size_t submissionCount = 0;
        std::size_t materialCount = 0;
        for (const auto& segment : packet.dynamic)
        {
            submissionCount += segment.submissions.size();
            materialCount += segment.materials.size();
        }
        m_world.BeginDynamicFrame(submissionCount, materialCount);

        // 区画の順、区画内は追加の順に積む。範囲は各区画の中を指す
        const DXMesh* previousMesh = nullptr;
        std::span<const Material* const> previousSlots;
        for (const auto& segment : packet.dynamic)
        {
            for (const auto& data : segment.submissions)
            {
                const auto* mesh = m_resources.GetMesh(data.mesh);
                if (!mesh)
                {
                    previousMesh = nullptr;
                    continue;
                }

                // 同じ Mesh と Slot 列が続く間は、区画をまたいでも直前の解決結果を再利用する
                const auto slots = std::span(segment.materials).subspan(data.materialOffset, data.materialCount);
                if (mesh != previousMesh || !std::ranges::equal(slots, previousSlots))
                {
                    ResolveMaterials(*mesh, slots, m_resolvedMaterials);
                    previousMesh = mesh;
                    previousSlots = slots;
                }

                const auto overrides = std::span(segment.overrides).subspan(data.overrideOffset, data.overrideCount);
                m_world.PushDynamic(mesh, m_resolvedMaterials, data.worldMatrix, data.boundsCenter, data.boundsExtents,
                    overrides);
            }
        }
    }

    void DX12Backend::ExecutePasses(const PassExecuteContext& context)
    {
        // 重い Forward を先頭に置き、レンダースレッドが自分で処理する。描くものがないパスはジョブにしない
        m_passJobs.clear();
        for (std::uint32_t viewIndex = 0; viewIndex < m_views.size(); ++viewIndex)
        {
            const auto& view = m_views[viewIndex];
            m_passJobs.push_back({ &m_forwardPass, viewIndex, &GetPassOutput(viewIndex, PassSlot::Forward) });
            if (view.drawsShadow)
                m_passJobs.push_back({ &m_shadowPass, viewIndex, &GetPassOutput(viewIndex, PassSlot::Shadow) });
            if (view.renderUI)
                m_passJobs.push_back({ &m_uiPass, viewIndex, &GetPassOutput(viewIndex, PassSlot::UI) });
        }
        if (m_passJobs.empty())
            return;

        // 残りをワーカーへ出す。出力の位置はパスとビューで決まるため、終わる順は結果に影響しない
        const auto restCount = static_cast<std::uint32_t>(m_passJobs.size() - 1);
        JobHandle rest;
        if (restCount > 0)
        {
            rest = JobSystem::AddBatch(JobName("Render Pass"), restCount, [this, &context](std::uint32_t index)
            {
                const auto& job = m_passJobs[index + 1];
                job.pass->Execute(context, job.viewIndex, *job.output);
            });
        }
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::OwnPass);
            const auto& job = m_passJobs.front();
            job.pass->Execute(context, job.viewIndex, *job.output);
        }

        // Main のジョブを拾って提出が遅れないよう、レンダースレッドは HelpWait ではなく Wait で待つ
        if (restCount > 0)
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::PassWait);
            rest.Wait();
        }
    }

    void DX12Backend::SubmitPasses()
    {
        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::Submit);
        m_submitLists.clear();
        for (std::uint32_t viewIndex = 0; viewIndex < m_views.size(); ++viewIndex)
        {
            const auto& view = m_views[viewIndex];
            auto& shadow = GetPassOutput(viewIndex, PassSlot::Shadow);
            auto& forward = GetPassOutput(viewIndex, PassSlot::Forward);
            auto& ui = GetPassOutput(viewIndex, PassSlot::UI);
            auto* shadowMap = view.targets.shadowMap;

            // 影の前：ShadowMap を書き込み用へ遷移し、可視物のないカスケードも含めて全スライスをクリアする
            if (view.drawsShadow)
            {
                auto recorder = m_frames.BeginRecord();
                auto* commandList = recorder.GetCommandList();
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
                m_frames.WriteGpuTimestamp(commandList, view.gpuShadowScope, false);
#endif
                shadowMap->TransitionDepth(commandList, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                for (std::size_t cascade = 0; cascade < view.camera.cascadeCount; ++cascade)
                {
                    const auto dsv = m_descriptors.GetDSVHandle(shadowMap->dsvs[cascade]);
                    commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
                }
                m_submitLists.push_back(recorder.Close());
                m_submitLists.insert(m_submitLists.end(), shadow.commandLists.begin(), shadow.commandLists.end());
            }

            // Forward の前：ShadowMap を読み取り用へ、描画先を書き込み用へ遷移してクリアする。
            // 状態の追跡はここでレンダースレッドだけが行い、次フレームの ShadowMap もこの状態から始まる
            {
                auto recorder = m_frames.BeginRecord();
                auto* commandList = recorder.GetCommandList();
                if (view.drawsShadow)
                {
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
                    m_frames.WriteGpuTimestamp(commandList, view.gpuShadowScope, true);
#endif
                    shadowMap->TransitionDepth(commandList, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                }
                m_presentation.PrepareTarget(commandList, m_descriptors, *view.targets.color);
                m_submitLists.push_back(recorder.Close());
            }
            m_submitLists.insert(m_submitLists.end(), forward.commandLists.begin(), forward.commandLists.end());
            m_submitLists.insert(m_submitLists.end(), ui.commandLists.begin(), ui.commandLists.end());

            // パスが出力に溜めた件数を、ビューの項目の下へ影・Forward・UI の順に提出し直す
            {
                HE_PROFILE_RENDER_STATS_TARGET(view.name, RenderStatsKind::Camera,
                    reinterpret_cast<std::uintptr_t>(view.target));
                SubmitPassStats(shadow.stats);
                SubmitPassStats(forward.stats);
                SubmitPassStats(ui.stats);
            }
            HE_PROFILE_SUBMIT_PASS_TIMES(shadow.times);
            HE_PROFILE_SUBMIT_PASS_TIMES(forward.times);
            HE_PROFILE_SUBMIT_PASS_TIMES(ui.times);
        }
    }

    void DX12Backend::EndFrameInternal(std::size_t slotIndex)
    {
        // 描画したビューの描画先を、オーバーレイ用の状態遷移と BackBuffer コピーへ渡す
        std::vector<DXRenderTarget*> drawnTargets;
        drawnTargets.reserve(m_views.size());
        for (const auto& view : m_views)
            drawnTargets.push_back(view.targets.color);

        auto* presentTarget = m_presentTarget ? m_presentation.FindTarget(m_presentTarget) : nullptr;
        m_frames.EndDraw(m_device, m_presentation, m_descriptors,
            m_presentMain, presentTarget, drawnTargets, m_overlayHooks, slotIndex, m_submitLists);
        m_views.clear();
        m_submitLists.clear();
#if HESTIA_PROFILER_ENABLED
        if (Profiler::IsRecordingRenderFrame())
            CollectMemoryStats();
#endif
    }

#if HESTIA_PROFILER_ENABLED
    void DX12Backend::CollectMemoryStats()
    {
        // OSの問い合わせだけを225 ms間隔に制限し、所有資源数は今フレームの状態を使う
        const auto now = ProfileClock::now();
        if (now >= m_nextMemorySample)
        {
            m_nextMemorySample = now + std::chrono::milliseconds(225);
            Profiler::SampleProcessMemory(m_memorySample);
            m_device.QueryLocalVideoMemory(m_memorySample.vramUsageBytes, m_memorySample.vramBudgetBytes);
        }

        auto stats = m_memorySample;
        m_resources.GatherMemoryStats(stats);
        m_presentation.GatherMemoryStats(stats);
        stats.psoCount = m_pipelines.GetPipelineCount();
        stats.uploadBufferBytes += m_frames.GetDrawDataUploadBytes();
        Profiler::SubmitMemoryStats(stats);
    }
#endif

    bool DX12Backend::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        return m_isInitialized && m_resources.UploadMesh(m_device, handle, mesh);
    }

    bool DX12Backend::UploadTexture(AssetHandle<Texture> handle, const TextureDesc& desc,
        const void* pixels, size_t rowPitch, size_t slicePitch)
    {
        return m_isInitialized && m_resources.UploadTexture(m_device, m_descriptors, handle, desc, pixels, rowPitch, slicePitch);
    }
}
