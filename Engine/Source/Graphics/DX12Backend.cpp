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

#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
#include "Scene/SceneSystem.h"
#include "Time/TimeSystem.h"
#include <algorithm>
#include <optional>

using namespace Hestia;

void DX12Backend::AddOverlayHook(std::unique_ptr<IOverlayHook> hook)
{
    if (!hook)
        return;

    m_rawOverlayHooks.push_back(hook.get());
    m_overlayHooks.push_back(std::move(hook));
}

void DX12Backend::ClearOverlayHooks()
{
    m_rawOverlayHooks.clear();
    m_overlayHooks.clear();
}

bool DX12Backend::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize)
{
    if (m_device.GetDevice() || !hWnd || width <= 0 || height <= 0)
        return false;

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
        !m_resources.CreateWhiteTexture(m_device, m_descriptors) ||
        !m_resources.CreateBlackTexture(m_device, m_descriptors))
        return false;

    // フレームを受け付ける前に、固定の描画設定と定数の書き込み先を確保する。
    if (!m_pipelines.Initialize(m_device.GetDevice()) ||
        !m_frames.CreateConstants(m_device.GetDevice()))
        return false;

    m_window = hWnd;
    m_clientSize = { width, height };
    m_IsInitialized = true;
    return true;
}

void DX12Backend::Finalize()
{
    // 新規要求を止め、アップロードや描画が参照している資源の使用が終わってから解放する。
    m_IsInitialized = false;
    if (!m_device.WaitForGPU())
        return;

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
    m_window = nullptr;
    m_clientSize = {};
#if HESTIA_PROFILER_ENABLED
    m_nextMemorySample = {};
#endif
}

void DX12Backend::Update()
{
    if (m_IsInitialized)
        m_resources.Update(m_device);
}

bool DX12Backend::ResizeBackBuffer(int width, int height)
{
    if (!m_IsInitialized)
        return false;

    if (width <= 0 || height <= 0)
    {
        m_clientSize = { 0, 0 };
        return true;
    }

    if (m_clientSize.cx == width && m_clientSize.cy == height)
        return true;

    if (!m_device.WaitForGPU() ||
        !m_presentation.ResizeBackBuffers(m_device.GetDevice(), m_descriptors, width, height))
    {
        m_IsInitialized = false;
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
    if (!m_IsInitialized || !target)
        return false;
    if (m_presentation.HasTargetWithSize(target, width, height))
        return true;
    if (m_presentation.FindTarget(target) && !m_device.WaitForGPU())
        return false;
    return m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, target, width, height) != nullptr;
}

void DX12Backend::RenderFrame(RenderFramePacket& packet, std::size_t slotIndex)
{
    // Sky も同期済みの参照を全ビューで共有する
    m_skyMaterial = m_resources.GetMaterial(packet.m_skyMaterial);
    if (!BeginFrameInternal(packet.m_cameras, packet, packet.m_light, packet.m_totalTime))
        return;

    RecordFrameInternal();
    EndFrameInternal(slotIndex);
}

bool DX12Backend::BeginDraw(const RenderFramePacket& packet,
    const CameraConstants& gameCamera, CameraClearMode clearMode,
    const std::optional<DirectionalLightData>& directionalLight)
{
    // 単体テスト互換: Initialize 時の寸法を保ちつつ最小化時のみスキップする
    RECT client{};
    if (m_window && (IsIconic(m_window) || !GetClientRect(m_window, &client) ||
        client.right <= 0 || client.bottom <= 0))
        m_clientSize = { 0, 0 };

    // 互換ルートから直接呼ばれた場合も、変更済み Material・代替 Material・Sky 設定を同期する
    for (Material* dirty : Material::ConsumeDirtyMaterials())
    {
        if (dirty)
            SyncMaterial(DX12Resources::BuildMaterialSyncData(*dirty));
    }
    if (!m_missingMaterial)
    {
        if (const auto* missing = AssetSystem::Get(AssetSystem::Load<Material>("Materials/MissingMaterial.material")))
        {
            m_missingMaterial = missing;
            SyncMaterial(DX12Resources::BuildMaterialSyncData(*missing));
        }
    }
    const auto& sceneSettings = SceneSystem::GetSettings();
    const auto* skyTexture = AssetSystem::GetLoaded<Texture>(sceneSettings.m_skyTexture);
    m_skyTexture = skyTexture ? skyTexture->m_handle : AssetHandle<Texture>{};
    m_skyMaterial = m_resources.GetMaterial(AssetSystem::GetLoaded<Material>(sceneSettings.m_skyMaterial));

    const CameraSubmission submission{ m_gameTarget, gameCamera, clearMode, true };
    return BeginFrameInternal(std::span(&submission, 1), packet, directionalLight,
        TimeSystem::TotalTime());
}

void DX12Backend::Draw()
{
    RecordFrameInternal();
}

void DX12Backend::EndDraw()
{
    EndFrameInternal(0);
}

bool DX12Backend::BeginFrameInternal(std::span<const CameraSubmission> cameras, const RenderFramePacket& packet,
    const std::optional<DirectionalLightData>& directionalLight, float totalTime)
{
    if (!m_IsInitialized || packet.m_dynamicSubmissions.size() + packet.m_uiItems.size() > MAX_DRAW_COUNT)
        return false;

    m_views.clear();
    m_presentMain = m_clientSize.cx > 0 && m_clientSize.cy > 0;

    // 最小化中かつオーバーレイ・描画先ともになければこのフレームは描画しない
    if (!m_presentMain && cameras.empty() && m_overlayHooks.empty())
        return false;

    auto* device = m_device.GetDevice();
    for (const auto& submission : cameras)
    {
        if (!submission.m_target)
            continue;

        const int width = submission.m_target->GetWidth();
        const int height = submission.m_target->GetHeight();
        DXRenderTarget* colorTarget = m_presentation.FindTarget(submission.m_target);
        if (!colorTarget && width > 0 && height > 0)
            colorTarget = m_presentation.EnsureColorTarget(device, m_descriptors, submission.m_target, width, height);
        if (!colorTarget)
            continue;

        m_views.push_back({
            submission.m_target, colorTarget, nullptr,
            submission.m_camera, submission.m_clearMode, submission.m_renderUI
        });
#if HESTIA_PROFILE_COUNTERS
        m_views.back().m_name = submission.m_name.empty() ? "Camera" : submission.m_name;
#endif
    }

    // 全ビューで参照する Sky Texture を解決し、未設定なら黒を渡す
    const PerFrameConstants frameConstants{
        totalTime, m_resources.ResolveTextureIndex(m_skyTexture, m_resources.BlackTexture()) };
    std::uint64_t gpuFrameId = 0;
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
    gpuFrameId = packet.m_frameNumber;
#elif HESTIA_TEST
    if (m_testTimestamps)
        gpuFrameId = packet.m_frameNumber;
#endif
    if (!m_frames.BeginDraw(m_device, m_pipelines, m_descriptors, !m_views.empty(), frameConstants,
        gpuFrameId, packet.m_profileMode))
        return false;


    HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::SyncCommands);

    // 未提出時はモデル確認用のライトを影なしで使う
    const DirectionalLightData fallback{ Vector3{ 0.4f, -0.7f, 0.6f }.Normalized(),
        { 1.0f, 1.0f, 1.0f }, 2.5f };
    const auto& light = directionalLight ? *directionalLight : fallback;
#if HESTIA_PROFILE_COUNTERS
    m_lightName = light.m_name.empty() ? "DirectionalLight" : light.m_name;
#endif
    for (auto& view : m_views)
    {
        // ビュー単位で投影と描画先を揃え、投影や確保に失敗したビューは影を無効にする
        LightConstants constants{
            .m_direction = light.m_direction,
            .m_intensity = light.m_intensity,
            .m_color = light.m_color,
            .m_cascadeCount = view.m_camera.m_cascadeCount
        };
        const auto& frustum = view.m_camera.m_frustum;
        const float shadowNear = frustum.m_nearZ;
        const float shadowFar = std::min(frustum.m_farZ, view.m_camera.m_shadowDistance);
        float cascadeNear = shadowNear;
        bool validCascades = light.m_intensity > 0.0f && view.m_camera.m_shadowDistance > 0.0f;
        for (std::size_t cascade = 0; validCascades && cascade < constants.m_cascadeCount; ++cascade)
        {
            const float cascadeFar = cascade + 1 == constants.m_cascadeCount ? shadowFar
                : shadowNear + (shadowFar - shadowNear) * view.m_camera.m_cascadeEndFractions[cascade];
            validCascades = ShadowPass::FitViewProjection(view.m_camera, light,
                cascadeNear, cascadeFar, constants.m_shadowViewProjections[cascade],
                constants.m_cascadeWorldTexelSizes[cascade]);
            constants.m_cascadeFarDistances[cascade] = cascadeFar;
            constants.m_cascadeBlendStarts[cascade] = cascadeFar - (cascadeFar - cascadeNear) * 0.1f;
            cascadeNear = cascadeFar;
        }
        if (validCascades && constants.m_cascadeCount != 0)
        {
            if (auto* map = m_presentation.EnsureShadowMap(device, m_descriptors, view.m_target))
                view.m_shadowMap = map;
            else
                constants.m_cascadeCount = 0;
        }
        else
            constants.m_cascadeCount = 0;

        // 影を描かないビューには共用 null SRV を渡す
        constants.m_shadowMapIndex = view.m_shadowMap
            ? view.m_shadowMap->m_depthSrvIndex : m_descriptors.GetNullShadowMapIndex();
        const CameraShaderConstants camera{ view.m_camera.m_view, view.m_camera.m_projection, view.m_camera.m_position };
        view.m_cameraAddress = m_frames.UploadDrawData(device, std::as_bytes(std::span(&camera, 1)));
        view.m_lightAddress = m_frames.UploadDrawData(device, std::as_bytes(std::span(&constants, 1)));
        for (std::size_t cascade = 0; cascade < constants.m_cascadeCount; ++cascade)
        {
            // カリングにも Shader に渡すものと同じ光源側余白込みの行列を使う
            view.m_shadowViewProjections[cascade] = constants.m_shadowViewProjections[cascade];
            constants.m_cascadeIndex = static_cast<std::uint32_t>(cascade);
            view.m_shadowLightAddresses[cascade] = m_frames.UploadDrawData(device,
                std::as_bytes(std::span(&constants, 1)));
        }
        if (view.m_cameraAddress == 0 || view.m_lightAddress == 0 ||
            std::ranges::any_of(std::span(view.m_shadowLightAddresses).first(constants.m_cascadeCount),
                [](D3D12_GPU_VIRTUAL_ADDRESS address) { return address == 0; }))
        {
            m_frames.GetCommandList()->Close();
            return false;
        }
    }

    // 提出の解決結果を全ビューで共有する
    if (!m_views.empty())
    {
        ResolveSubmissions(packet);
        m_uiPass.Prepare(packet.m_uiItems, m_resources, m_missingMaterial);
    }

    return true;
}

void DX12Backend::ResolveMaterials(const DXMesh& mesh, std::span<const Material* const> slots,
    std::vector<const DXMaterial*>& materials) const
{
    // SubMesh 順に揃え、未指定の Slot には代替 Material を割り当てる
    materials.clear();
    materials.reserve(mesh.m_subMeshes.size());
    for (const auto& subMesh : mesh.m_subMeshes)
    {
        const auto slot = subMesh.m_materialSlot;
        const auto* material = slot < slots.size() ? slots[slot] : nullptr;
        materials.push_back(m_resources.GetMaterial(material ? material : m_missingMaterial));
    }
}

void DX12Backend::UpsertStatic(const StaticRenderableData& data)
{
    // Mesh 解決に失敗した場合も差し替え前の描画を残さない
    const auto* mesh = m_resources.GetMesh(data.m_mesh);
    if (!mesh)
    {
        m_world.RemoveStatic(data.m_entity);
        return;
    }

    std::vector<const DXMaterial*> materials;
    ResolveMaterials(*mesh, data.m_materials, materials);
    m_world.UpsertStatic(data.m_entity, mesh, std::move(materials), data.m_worldMatrix, data.m_overrides);
}

void DX12Backend::ResolveSubmissions(const RenderFramePacket& packet)
{
    // Dynamic は毎フレーム更新し、解決した参照を全ビューで共有する
    m_world.BeginDynamicFrame(packet.m_dynamicSubmissions.size(), packet.m_dynamicMaterials.size());
    const DXMesh* previousMesh = nullptr;
    std::span<const Material* const> previousSlots;
    for (const auto& data : packet.m_dynamicSubmissions)
    {
        const auto* mesh = m_resources.GetMesh(data.m_mesh);
        if (!mesh)
        {
            previousMesh = nullptr;
            continue;
        }

        // 同じ Mesh と Slot 列が続く間は、直前の解決結果を再利用する
        const auto slots = std::span(packet.m_dynamicMaterials).subspan(data.m_materialOffset, data.m_materialCount);
        if (mesh != previousMesh || !std::ranges::equal(slots, previousSlots))
        {
            ResolveMaterials(*mesh, slots, m_resolvedMaterials);
            previousMesh = mesh;
            previousSlots = slots;
        }

        const auto overrides = std::span(packet.m_dynamicOverrides).subspan(data.m_overrideOffset, data.m_overrideCount);
        m_world.PushDynamic(mesh, m_resolvedMaterials, data.m_worldMatrix, overrides);
    }
}

void DX12Backend::RecordFrameInternal()
{
    if (m_views.empty())
        return;


    // 確定したビューごとに描画先とカメラを切り替える
    for (const auto& view : m_views)
        RecordView(view);

}

void DX12Backend::RecordView(const FrameView& view)
{
    if (!view.m_colorTarget)
        return;

    HE_PROFILE_RENDER_STATS_TARGET(view.m_name, RenderStatsKind::Camera,
        reinterpret_cast<std::uintptr_t>(view.m_target));

    // CollectVisible ごとに配列のアドレスと件数が変わるので、収集後に span を張り直す
    m_frames.BindCamera(view.m_cameraAddress);
    RenderPassRecordContext context{
        m_device.GetDevice(), m_frames, m_resources, m_descriptors, m_pipelines,
        { view.m_colorTarget, view.m_shadowMap }, view.m_camera, view.m_clearMode,
        m_skyMaterial, {}, {}, view.m_shadowLightAddresses };
    const auto collect = [&](const Matrix4x4_SIMD& viewProjection, RenderType type)
    {
        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::Culling);
        m_world.CollectVisible(FrustumPlanes::FromViewProjection(viewProjection), type,
            m_worldMatrices, m_renderItems, m_commands);
        context.m_worldMatrices = m_worldMatrices;
        context.m_renderItems = m_renderItems;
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
            for (std::size_t cascade = 0; cascade < view.m_camera.m_cascadeCount; ++cascade)
            {
                HE_PROFILE_RENDER_STATS(CASCADE_NAMES[cascade], RenderStatsKind::Pass);
                collect(view.m_shadowViewProjections[cascade], RenderType::ShadowCaster);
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
    Matrix4x4_SIMD::Multiply(view.m_camera.m_view, view.m_camera.m_projection, viewProjection);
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
    m_presentation.BeginDraw(m_frames.GetCommandList(), m_descriptors, *view.m_colorTarget);
    m_frames.BindLight(view.m_lightAddress);
    {
        HE_PROFILE_SCOPE("Forward");
        m_forwardPass.Record(m_commands, context);
    }
    if (view.m_renderUI)
    {
        HE_PROFILE_SCOPE("UI");
        HE_PROFILE_GPU_SCOPE(m_frames, "UI", GpuBreakdownCategory::UI);
        m_uiPass.Record(context);
    }
}

bool DX12Backend::EndFrameInternal(std::size_t slotIndex)
{
    m_commands.clear();
    m_renderItems.clear();
    m_worldMatrices.clear();

    std::vector<DXRenderTarget*> drawnTargets;
    drawnTargets.reserve(m_views.size());
    for (const auto& view : m_views)
    {
        if (view.m_colorTarget)
            drawnTargets.push_back(view.m_colorTarget);
    }

    auto* presentTarget = m_presentTarget ? m_presentation.FindTarget(m_presentTarget) : nullptr;
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, presentTarget, drawnTargets, m_rawOverlayHooks, slotIndex);
    m_views.clear();
    if (!submitted)
        m_IsInitialized = false;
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
        m_device.QueryLocalVideoMemory(m_memorySample.m_vramUsageBytes, m_memorySample.m_vramBudgetBytes);
    }

    auto stats = m_memorySample;
    m_resources.GatherMemoryStats(stats);
    m_presentation.GatherMemoryStats(stats);
    stats.m_psoCount = m_pipelines.GetPipelineCount();
    stats.m_uploadBufferBytes += m_frames.GetDrawDataUploadBytes();
    Profiler::SubmitMemoryStats(stats);
}
#endif

bool DX12Backend::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
{
    return m_IsInitialized && m_resources.UploadMesh(m_device, handle, mesh);
}

bool DX12Backend::UploadTexture(AssetHandle<Texture> handle, const TextureDesc& desc,
    const void* pixels, size_t rowPitch, size_t slicePitch)
{
    return m_IsInitialized && m_resources.UploadTexture(m_device, m_descriptors, handle, desc, pixels, rowPitch, slicePitch);
}
