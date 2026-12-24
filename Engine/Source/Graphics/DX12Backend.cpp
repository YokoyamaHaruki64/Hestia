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

#include "Asset/LightingShader.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Asset/ScreenEffect.h"
#include "Graphics/RenderPassUtility.h"
#include "Graphics/ShadowPass.h"
#include "Job/JobSystem.h"
#include <algorithm>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace Hestia
{
    namespace
    {
        // 何も描かれていない画素の色。Camera の背景に Material を使わないときに見える
        const Color BACKGROUND_COLOR = Color::FromSRGB(0.1f, 0.4f, 0.5f);
    }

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
        m_presentation.EnsureTarget(m_gameTarget, screenSize.cx, screenSize.cy);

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
        m_pipeline.Initialize();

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
        m_passOutputs.clear();
        m_passJobs.clear();
        m_graphs.clear();
        m_pipeline.Finalize();
        m_shadingModels.clear();
        m_submitLists.clear();
        m_world.Clear();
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
        return m_presentation.EnsureTarget(target, width, height) != nullptr;
    }

    void DX12Backend::RenderFrame(RenderFramePacket& packet, std::size_t slotIndex)
    {
        // フレーム先頭のコマンドで記録した転送を、描画より先に 1 回で送信する
        m_resources.SubmitUploads(m_device);

        if (!BeginFrameInternal(packet))
            return;

        // Frame Setup で確定した資源と計画を、パスのジョブは読むだけにする
        PassExecuteContext context{ m_frames, m_resources, m_descriptors, m_pipelines, m_world, m_views,
            m_shadingModels, packet.uiItems, m_missingMaterial };
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
        context.lightName = m_lightName;
        context.countStats = Profiler::IsRecordingRenderFrame();
#endif

        // パスを並列に記録してから、提出順に並べる
        if (!m_views.empty())
        {
            PreparePasses(context);
            ExecutePasses(context);
            SubmitPasses();
            m_world.StorePreviousMatrices();
        }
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
        for (const auto& submission : packet.cameras)
        {
            if (!submission.target)
                continue;

            // メインスレッド所有の target は読まず、提出時に写した寸法を使う
            const int width = submission.targetWidth;
            const int height = submission.targetHeight;
            auto* textures = m_presentation.FindTarget(submission.target);
            if (!textures)
                textures = m_presentation.EnsureTarget(submission.target, width, height);
            if (!textures)
                continue;

            m_views.push_back({
                submission.target, textures,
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
        const auto& settings = packet.settings;
        if (!m_views.empty())
            ++m_viewFrame;
        m_graphs.resize(m_views.size());
        for (std::size_t viewIndex = 0; viewIndex < m_views.size(); ++viewIndex)
        {
            // 影を描くかどうかで Pass の並びが変わるため、光源定数を先に作る
            auto& view = m_views[viewIndex];
            auto constants = ShadowPass::BuildLightConstants(view.camera, light);
            view.drawsShadow = constants.cascadeCount != 0;

            // テクスチャを Pass に合わせてから、このビューの値を決める
            Matrix4x4_SIMD viewProjection;
            Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
            BuildGraph(view, m_graphs[viewIndex], settings, viewProjection);
            const auto& textures = *view.textures;
            const auto& viewport = textures.GetViewport();
            const auto* shadowMap = textures.FindImage(ViewTextureId::ShadowMap);
            constants.shadowMapIndex = shadowMap ? shadowMap->srv : m_descriptors.GetNullShadowMapIndex();

            // カメラ定数、Forward 用ライト定数、カスケードごとのライト定数を今フレームの Upload 領域へ書く
            const CameraShaderConstants camera{
                .view = view.camera.view,
                .projection = view.camera.projection,
                .position = view.camera.position,
                .frameIndex = static_cast<std::uint32_t>(m_viewFrame & 0xffff),
                .viewProjection = viewProjection,
                .inverseViewProjection = Matrix4x4_SIMD::Inverse(viewProjection),
                .previousViewProjection = textures.GetPreviousViewProjection(),
                .ambientColor = { settings.ambientColor.r, settings.ambientColor.g, settings.ambientColor.b },
                .hasPreviousFrame = textures.FindImage(ViewTextureId::PreviousSceneColor) != nullptr,
                .backgroundColor = BACKGROUND_COLOR,
                .screenSize = { viewport.Width, viewport.Height }
            };
            view.cameraAddress = m_frames.UploadDrawData(std::as_bytes(std::span(&camera, 1)));
            view.lightAddress = m_frames.UploadDrawData(std::as_bytes(std::span(&constants, 1)));
            for (std::size_t cascade = 0; cascade < constants.cascadeCount; ++cascade)
            {
                // カリングにも Shader に渡すものと同じ光源側余白込みの行列を使う
                view.shadowViewProjections[cascade] = constants.shadowViewProjections[cascade];
                constants.cascadeIndex = static_cast<std::uint32_t>(cascade);
                view.shadowLightAddresses[cascade] = m_frames.UploadDrawData(std::as_bytes(std::span(&constants, 1)));
            }
        }

        // Dynamic の配列は写さず、全ビューの記録が終わるまで枠のものを読む
        if (!m_views.empty())
        {
            m_world.BeginDynamicFrame(packet.objects, m_resources, m_resources.GetMaterial(m_missingMaterial));
            PrepareResources();
        }

        return true;
    }

    void DX12Backend::BuildGraph(const RenderView& view, RenderGraph& graph, const RenderSettings& settings,
        const Matrix4x4_SIMD& viewProjection)
    {
        graph.Clear();
        m_pipeline.AddPasses(graph, view, settings);

        // 並んだ Pass の使い方が前と違うときだけ、GPU を待って実体を作り直す
        auto& textures = *view.textures;
        const auto usages = graph.CollectUsages();
        if (textures.NeedsRecreate(usages))
        {
            m_device.WaitForGPU();
            textures.Recreate(m_device.GetDevice(), m_descriptors, usages);
        }

        // 名前が指す画像を決め、シェーダーが引く番号の表を転送する
        textures.BeginFrame(m_viewFrame, viewProjection);
        graph.Build(textures, m_resources.BlackTexture().srvIndex);
        for (auto& pass : graph.GetPasses())
            pass.textureTable = m_frames.UploadDrawData(std::as_bytes(std::span(pass.textureIndices)));
    }

    void DX12Backend::PrepareResources()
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
                m_pipelines.PrepareMaterialPipeline(device, *material.shader, pass);
            m_frames.PrepareMaterial(material);
        });

        // .litsh の値は全ビューで共通なので 1 回だけ転送する
        for (auto& model : m_shadingModels)
            model.address = model.properties.constants.empty() ? 0
                : m_frames.UploadDrawData(m_resources.ResolveConstants(model.properties));
    }

    void DX12Backend::SyncMaterial(const MaterialSyncData& data)
    {
        // 既存の Material の Shader が変わると、上書き値を持つ Static のパック済みデータのレイアウトが古くなる
        const auto* existing = m_resources.GetMaterial(data.handle);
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

    void DX12Backend::RegisterScreenEffect(const ScreenEffect& effect)
    {
        // 演出の途中で ON にしたときに引っかからないよう、PSO をここで作る
        const std::string name(effect.name);
        for (const auto& pass : effect.passes)
            m_pipelines.PrepareComputePipeline(m_device.GetDevice(), pass.computeShader, name + "." + pass.name);
        m_pipeline.RegisterScreenEffect(effect);
    }

    void DX12Backend::SyncShadingModel(const LightingShader& shader, PackedProperties properties)
    {
        if (m_shadingModels.size() <= shader.id)
            m_shadingModels.resize(shader.id + 1);
        m_shadingModels[shader.id] = { &shader, std::move(properties) };
        m_pipelines.PrepareComputePipeline(m_device.GetDevice(), shader.computeShader, shader.name);
    }

    void DX12Backend::PreparePasses(const PassExecuteContext& context)
    {
        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::FrameSetup);
        m_pipeline.Prepare(context);

        m_passJobs.clear();
        for (std::uint32_t viewIndex = 0; viewIndex < m_views.size(); ++viewIndex)
        {
            // CS の Pass は書き込み先が宣言の最後にある。続いている間は同じジョブにまとめる
            const auto isCompute = [](const GraphPass& pass) { return pass.textures.back().access == TextureAccess::Write; };
            const auto passes = m_graphs[viewIndex].GetPasses();
            for (std::size_t first = 0, count = 0; first < passes.size(); first += count)
            {
                count = 1;
                while (isCompute(passes[first]) && first + count < passes.size() && isCompute(passes[first + count]))
                    ++count;
                m_passJobs.push_back({ viewIndex, passes.subspan(first, count) });
            }

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
            // 中で分けた区間がジョブの中で親を指せるよう、発行前に予約する
            for (auto& pass : passes)
            {
                const auto& desc = pass.pass->GetDesc();
                if (desc.category != GpuBreakdownCategory::Count)
                    pass.gpuScope = m_frames.AllocateGpuScope(desc.name.data(), desc.category, NO_PARENT_SCOPE);
            }
#endif
        }

        // 出力は容量を残して使い回す
        if (m_passOutputs.size() < m_passJobs.size())
            m_passOutputs.resize(m_passJobs.size());
        for (auto& output : m_passOutputs)
            output.Clear();
    }

    void DX12Backend::RunPassJob(const PassExecuteContext& context, std::size_t jobIndex)
    {
        const auto& [viewIndex, passes] = m_passJobs[jobIndex];
        auto& output = m_passOutputs[jobIndex];
        for (const auto& pass : passes)
        {
            auto* commandList = output.GetRecorder(m_frames).GetCommandList();
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
            m_frames.WriteGpuTimestamp(commandList, pass.gpuScope, false);
#endif
            RenderGraph::RecordBegin(commandList, m_descriptors, pass);
            pass.pass->Execute(context, viewIndex, pass, output);

            // Pass が自分のリストへ分けて記録していれば、区間の終わりはその後ろのリストに置く
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
            if (pass.gpuScope != NO_PARENT_SCOPE)
                m_frames.WriteGpuTimestamp(output.GetRecorder(m_frames).GetCommandList(), pass.gpuScope, true);
#endif
        }
        output.CloseRecorder();
    }

    void DX12Backend::ExecutePasses(const PassExecuteContext& context)
    {
        // 先頭の 1 件を除いてワーカーへ出す。出力の位置はジョブの番号で決まるため、終わる順は結果に影響しない
        const auto restCount = static_cast<std::uint32_t>(m_passJobs.size() - 1);
        JobHandle rest;
        if (restCount > 0)
        {
            rest = JobSystem::AddBatch(JobName("Render Pass"), restCount, [this, &context](std::uint32_t index)
            {
                RunPassJob(context, index + 1);
            });
        }
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::OwnPass);
            RunPassJob(context, 0);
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
        for (std::size_t jobIndex = 0; jobIndex < m_passJobs.size(); ++jobIndex)
        {
            const auto& lists = m_passOutputs[jobIndex].commandLists;
            m_submitLists.insert(m_submitLists.end(), lists.begin(), lists.end());
            HE_PROFILE_SUBMIT_PASS_TIMES(m_passOutputs[jobIndex].times);
        }

        // パスが出力に溜めた件数を、ビューの項目の下へ Pass の順に提出し直す
#if HESTIA_PROFILE_COUNTERS
        for (std::uint32_t viewIndex = 0; viewIndex < m_views.size(); ++viewIndex)
        {
            const auto& view = m_views[viewIndex];
            HE_PROFILE_RENDER_STATS_TARGET(view.name, RenderStatsKind::Camera,
                reinterpret_cast<std::uintptr_t>(view.target));
            for (std::size_t jobIndex = 0; jobIndex < m_passJobs.size(); ++jobIndex)
            {
                if (m_passJobs[jobIndex].viewIndex == viewIndex)
                    SubmitPassStats(m_passOutputs[jobIndex].stats);
            }
        }
#endif
    }

    void DX12Backend::EndFrameInternal(std::size_t slotIndex)
    {
        // 描画したビューの描画先を、オーバーレイ用の状態遷移と BackBuffer コピーへ渡す
        std::vector<ViewTextures*> drawnTargets;
        drawnTargets.reserve(m_views.size());
        for (const auto& view : m_views)
            drawnTargets.push_back(view.textures);

        // まだ描いていない描画先は、コピー元にならない
        auto* presentTarget = m_presentTarget ? m_presentation.FindTarget(m_presentTarget) : nullptr;
        if (presentTarget && !presentTarget->FindImage(ViewTextureId::FinalColor))
            presentTarget = nullptr;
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
