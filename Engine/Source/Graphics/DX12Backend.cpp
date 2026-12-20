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
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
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

    bool DX12Backend::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize)
    {
        if (m_device.GetDevice() || !hWnd || width <= 0 || height <= 0)
            return false;

        // ゲーム描画先の初期寸法。未指定ならクライアント寸法を使う
        const SIZE screenSize = initialGameSize.x >= 1.0f && initialGameSize.y >= 1.0f
            ? SIZE{ static_cast<LONG>(initialGameSize.x), static_cast<LONG>(initialGameSize.y) }
            : SIZE{ width, height };

        // Device と Queue を先に作り、描画先と Descriptor が同じ Device を使う
        ComPtr<IDXGIFactory7> factory;
        bool forceWarp = false;
#if HESTIA_TEST
        forceWarp = m_forceWarp;
#endif
        if (!m_device.CreateDevice(factory, forceWarp) || !m_device.CreateQueue() ||
            !m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height) ||
            !m_descriptors.Initialize(m_device.GetDevice()) ||
            !m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors))
            return false;

        if (!m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, m_gameTarget,
            screenSize.cx, screenSize.cy))
            return false;

        // 転送と描画でフェンスを共用し、Material と System の既定 Texture を先に用意する
        UINT64 timestampFrequency = 0;
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
        timestampFrequency = m_device.GetTimestampFrequency();
#elif HESTIA_TEST
        if (m_testTimestamps)
            timestampFrequency = m_device.GetTimestampFrequency();
#endif
        if (!m_frames.CreateCommandLists(m_device.GetDevice(), timestampFrequency) ||
            !m_resources.Initialize(m_device.GetDevice()) || !m_device.CreateFence() ||
            !m_resources.CreateDefaultTextures(m_device, m_descriptors))
            return false;

        // フレームを受け付ける前に、固定の描画設定を確保する
        if (!m_pipelines.Initialize(m_device.GetDevice()))
            return false;

        // 全資源がそろってからフレームの受け付けを開始する
        m_clientSize = { width, height };
        m_isInitialized = true;
        return true;
    }

    void DX12Backend::Finalize()
    {
        // 新規要求を止め、アップロードや描画が参照している資源の使用が終わってから解放する。
        m_isInitialized = false;
        // 待機に失敗した場合は GPU が使用中の可能性があるため、何も解放しない
        if (!m_device.WaitForGPU())
            return;

        // 資源を借用する作業列とフックを先に捨て、所有資源は依存される側を後に解放する
        ClearOverlayHooks();
        m_skyMaterial = nullptr;
        m_uiPass = {};
        m_world.Clear();
        m_resolvedMaterials.clear();
        m_commands.clear();
        m_views.clear();
        m_renderItems.clear();
        m_worldMatrices.clear();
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

        // GPU が旧 BackBuffer を使い終えてから作り直す。失敗時は以降の描画を止める
        if (!m_device.WaitForGPU() ||
            !m_presentation.ResizeBackBuffers(m_device.GetDevice(), m_descriptors, width, height))
        {
            m_isInitialized = false;
            return false;
        }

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
        if (m_presentation.FindTarget(target) && !m_device.WaitForGPU())
            return false;
        return m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, target, width, height) != nullptr;
    }

    void DX12Backend::RenderFrame(RenderFramePacket& packet, std::size_t slotIndex)
    {
        // Sky も同期済みの参照を全ビューで共有する
        m_skyMaterial = m_resources.GetMaterial(packet.skyMaterial);
        if (!BeginFrameInternal(packet))
            return;

        // 確定したビューごとに描画先とカメラを切り替える
        for (const auto& view : m_views)
            RecordView(view);

        EndFrameInternal(slotIndex);
    }

    bool DX12Backend::BeginFrameInternal(const RenderFramePacket& packet)
    {
        if (!m_isInitialized || packet.dynamicSubmissions.size() + packet.uiItems.size() > MAX_DRAW_COUNT)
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
                submission.target, colorTarget, nullptr,
                submission.camera, submission.clearMode, submission.renderUI
            });
#if HESTIA_PROFILE_COUNTERS
            m_views.back().name = submission.name.empty() ? "Camera" : submission.name;
#endif
        }

        // 全ビューで参照する Sky Texture を解決し、未設定なら黒を渡す
        const PerFrameConstants frameConstants{
            packet.totalTime, m_resources.ResolveTextureIndex(m_skyTexture, m_resources.BlackTexture()) };
        // GPU 計測を行う構成だけフレーム番号を渡し、0 は計測なしを表す
        std::uint64_t gpuFrameId = 0;
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
        gpuFrameId = packet.frameNumber;
#elif HESTIA_TEST
        if (m_testTimestamps)
            gpuFrameId = packet.frameNumber;
#endif
        if (!m_frames.BeginDraw(m_device, m_pipelines, m_descriptors, !m_views.empty(), frameConstants,
            gpuFrameId, packet.profileMode))
            return false;

        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::SyncCommands);

        // 未提出時はモデル確認用のライトを影なしで使う
        const DirectionalLightData fallback{ Vector3{ 0.4f, -0.7f, 0.6f }.Normalized(),
            { 1.0f, 1.0f, 1.0f }, 2.5f };
        const auto& light = packet.light ? *packet.light : fallback;
#if HESTIA_PROFILE_COUNTERS
        m_lightName = light.name.empty() ? "DirectionalLight" : light.name;
#endif
        for (auto& view : m_views)
        {
            // ビュー単位で投影と描画先を揃え、投影や確保に失敗したビューは影を無効にする
            LightConstants constants{
                .direction = light.direction,
                .intensity = light.intensity,
                .color = light.color,
                .cascadeCount = view.camera.cascadeCount
            };
            const auto& frustum = view.camera.frustum;
            const float shadowNear = frustum.nearZ;
            const float shadowFar = std::min(frustum.farZ, view.camera.shadowDistance);
            float cascadeNear = shadowNear;
            bool validCascades = light.intensity > 0.0f && view.camera.shadowDistance > 0.0f;
            for (std::size_t cascade = 0; validCascades && cascade < constants.cascadeCount; ++cascade)
            {
                const float cascadeFar = cascade + 1 == constants.cascadeCount ? shadowFar
                    : shadowNear + (shadowFar - shadowNear) * view.camera.cascadeEndFractions[cascade];
                validCascades = ShadowPass::FitViewProjection(view.camera, light,
                    cascadeNear, cascadeFar, constants.shadowViewProjections[cascade],
                    constants.cascadeWorldTexelSizes[cascade]);
                constants.cascadeFarDistances[cascade] = cascadeFar;
                // 各区間の末尾 10% で次のカスケードと混ぜる
                constants.cascadeBlendStarts[cascade] = cascadeFar - (cascadeFar - cascadeNear) * 0.1f;
                cascadeNear = cascadeFar;
            }
            if (validCascades && constants.cascadeCount != 0)
            {
                if (auto* map = m_presentation.EnsureShadowMap(device, m_descriptors, view.target))
                    view.shadowMap = map;
                else
                    constants.cascadeCount = 0;
            }
            else
                constants.cascadeCount = 0;

            // 影を描かないビューには共用 null SRV を渡す
            constants.shadowMapIndex = view.shadowMap
                ? view.shadowMap->depthSrvIndex : m_descriptors.GetNullShadowMapIndex();
            // カメラ定数、Forward 用ライト定数、カスケードごとのライト定数を今フレームの Upload 領域へ書く
            const CameraShaderConstants camera{ view.camera.view, view.camera.projection, view.camera.position };
            view.cameraAddress = m_frames.UploadDrawData(device, std::as_bytes(std::span(&camera, 1)));
            view.lightAddress = m_frames.UploadDrawData(device, std::as_bytes(std::span(&constants, 1)));
            for (std::size_t cascade = 0; cascade < constants.cascadeCount; ++cascade)
            {
                // カリングにも Shader に渡すものと同じ光源側余白込みの行列を使う
                view.shadowViewProjections[cascade] = constants.shadowViewProjections[cascade];
                constants.cascadeIndex = static_cast<std::uint32_t>(cascade);
                view.shadowLightAddresses[cascade] = m_frames.UploadDrawData(device,
                    std::as_bytes(std::span(&constants, 1)));
            }
            if (view.cameraAddress == 0 || view.lightAddress == 0 ||
                std::ranges::any_of(std::span(view.shadowLightAddresses).first(constants.cascadeCount),
                    [](D3D12_GPU_VIRTUAL_ADDRESS address) { return address == 0; }))
            {
                // BeginDraw で開いた CommandList を閉じ、送信せずにこのフレームを破棄する
                m_frames.GetCommandList()->Close();
                return false;
            }
        }

        // 提出の解決結果を全ビューで共有する
        if (!m_views.empty())
        {
            ResolveSubmissions(packet);
            m_uiPass.Prepare(packet.uiItems, m_resources, m_missingMaterial);
        }

        return true;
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
        m_world.UpsertStatic(data.entity, mesh, std::move(materials), data.worldMatrix, data.overrides);
    }

    void DX12Backend::ResolveSubmissions(const RenderFramePacket& packet)
    {
        // Dynamic は毎フレーム更新し、解決した参照を全ビューで共有する
        m_world.BeginDynamicFrame(packet.dynamicSubmissions.size(), packet.dynamicMaterials.size());
        const DXMesh* previousMesh = nullptr;
        std::span<const Material* const> previousSlots;
        for (const auto& data : packet.dynamicSubmissions)
        {
            const auto* mesh = m_resources.GetMesh(data.mesh);
            if (!mesh)
            {
                previousMesh = nullptr;
                continue;
            }

            // 同じ Mesh と Slot 列が続く間は、直前の解決結果を再利用する
            const auto slots = std::span(packet.dynamicMaterials).subspan(data.materialOffset, data.materialCount);
            if (mesh != previousMesh || !std::ranges::equal(slots, previousSlots))
            {
                ResolveMaterials(*mesh, slots, m_resolvedMaterials);
                previousMesh = mesh;
                previousSlots = slots;
            }

            const auto overrides = std::span(packet.dynamicOverrides).subspan(data.overrideOffset, data.overrideCount);
            m_world.PushDynamic(mesh, m_resolvedMaterials, data.worldMatrix, overrides);
        }
    }

    void DX12Backend::RecordView(const FrameView& view)
    {
        HE_PROFILE_RENDER_STATS_TARGET(view.name, RenderStatsKind::Camera,
            reinterpret_cast<std::uintptr_t>(view.target));

        // CollectVisible ごとに配列のアドレスと件数が変わるので、収集後に span を張り直す
        m_frames.BindCamera(view.cameraAddress);
        RenderPassRecordContext context{
            m_device.GetDevice(), m_frames, m_resources, m_descriptors, m_pipelines,
            { view.colorTarget, view.shadowMap }, view.camera, view.clearMode,
            m_skyMaterial, {}, {}, view.shadowLightAddresses };
        const auto collect = [&](const Matrix4x4_SIMD& viewProjection, RenderType type)
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::Culling);
            m_world.CollectVisible(FrustumPlanes::FromViewProjection(viewProjection), type,
                m_worldMatrices, m_renderItems, m_commands);
            context.worldMatrices = m_worldMatrices;
            context.renderItems = m_renderItems;
        };

        // カメラの外から落ちる影も拾えるよう、光源の視錐台で独立に収集する
        {
            HE_PROFILE_GPU_SCOPE(m_frames, "Shadow", GpuBreakdownCategory::Shadow);
            bool hasShadow = false;
            {
                HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::RecordSubmit);
                hasShadow = m_shadowPass.BeginView(context);
            }
            if (hasShadow)
            {
                HE_PROFILE_RENDER_STATS(m_lightName, RenderStatsKind::LightShadow);
#if HESTIA_PROFILE_COUNTERS || HESTIA_PROFILE_GPU
                static constexpr const char* CASCADE_NAMES[] = { "Cascade 0", "Cascade 1", "Cascade 2", "Cascade 3" };
#endif
                for (std::size_t cascade = 0; cascade < view.camera.cascadeCount; ++cascade)
                {
                    HE_PROFILE_RENDER_STATS(CASCADE_NAMES[cascade], RenderStatsKind::Pass);
                    collect(view.shadowViewProjections[cascade], RenderType::ShadowCaster);
                    {
                        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::BuildSort);
                        m_shadowPass.Sort(m_commands, m_renderItems);
                    }
                    {
                        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::RecordSubmit);
                        HE_PROFILE_SCOPE("Shadow Cascade");
                        HE_PROFILE_GPU_SCOPE(m_frames, CASCADE_NAMES[cascade], GpuBreakdownCategory::Shadow);
                        m_shadowPass.RecordCascade(cascade, m_commands, context);
                    }
                }
                HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::RecordSubmit);
                m_shadowPass.EndView(context);
            }
        }

        // ビュー固有の可視列を作り直してから Forward と UI を記録する
        Matrix4x4_SIMD viewProjection;
        Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
        {
            // 収集は不透明・透明共通なので、どちらの描画件数にも重ねて提出しない
            HE_PROFILE_RENDER_STATS("Forward Visibility", RenderStatsKind::Pass);
            collect(viewProjection, RenderType::Forward);
        }
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::BuildSort);
            m_forwardPass.Build(m_commands, m_renderItems);
            m_forwardPass.Sort(m_commands, m_renderItems);
        }

        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::RecordSubmit);
        m_presentation.BeginDraw(m_frames.GetCommandList(), m_descriptors, *view.colorTarget);
        m_frames.BindLight(view.lightAddress);
        {
            HE_PROFILE_SCOPE("Forward");
            m_forwardPass.Record(m_commands, context);
        }
        if (view.renderUI)
        {
            HE_PROFILE_SCOPE("UI");
            HE_PROFILE_GPU_SCOPE(m_frames, "UI", GpuBreakdownCategory::UI);
            m_uiPass.Record(context);
        }
    }

    bool DX12Backend::EndFrameInternal(std::size_t slotIndex)
    {
        // 全ビューの記録が済んだので、フレーム内だけで使う作業列を空にする
        m_commands.clear();
        m_renderItems.clear();
        m_worldMatrices.clear();

        // 描画したビューの描画先を、オーバーレイ用の状態遷移と BackBuffer コピーへ渡す
        std::vector<DXRenderTarget*> drawnTargets;
        drawnTargets.reserve(m_views.size());
        for (const auto& view : m_views)
            drawnTargets.push_back(view.colorTarget);

        auto* presentTarget = m_presentTarget ? m_presentation.FindTarget(m_presentTarget) : nullptr;
        const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
            m_presentMain, presentTarget, drawnTargets, m_overlayHooks, slotIndex);
        // 送信や Present に失敗したら m_isInitialized を落とし、以降のフレームを描画しない
        m_views.clear();
        if (!submitted)
            m_isInitialized = false;
#if HESTIA_PROFILER_ENABLED
        if (submitted && Profiler::IsRecordingRenderFrame())
            CollectMemoryStats();
#endif
        return submitted;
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
