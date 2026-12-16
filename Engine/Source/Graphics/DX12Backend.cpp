/*=============================================================================

 File   : DX12Backend.cpp
 Desc   : DX12 の機能クラスを初期化し、描画要求を委譲する。

------------------------------------------------------------------------------

 Date   : 2026/09/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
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
#include <chrono>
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
    if (!m_device.CreateDevice(factory) || !m_device.CreateQueue() ||
        !m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height) ||
        !m_descriptors.Initialize(m_device.GetDevice()) ||
        !m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors))
        return false;

    if (!m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, m_gameTarget,
        screenSize.cx, screenSize.cy))
        return false;

    // 転送と描画でフェンスを共用し、Material と System の既定 Texture を先に用意する
    if (!m_frames.CreateCommandLists(m_device.GetDevice()) ||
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
    m_uiPass = {};
    m_shadowCommands.clear();
    m_forwardCommands.clear();
    m_views.clear();
    m_renderItems.clear();
    m_renderObjects.clear();
    m_resources.Finalize();
    m_frames.Finalize();
    m_presentation.Finalize();
    m_pipelines.Finalize();
    m_descriptors.Finalize();
    m_device.Finalize();
    m_window = nullptr;
    m_clientSize = {};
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

void DX12Backend::RenderFrame(RenderFramePacket& packet, std::size_t slotIndex, RenderTimings* timings)
{
    m_skyMaterial = packet.m_skyMaterial;
    if (!BeginFrameInternal(packet.m_cameras, packet, packet.m_light, packet.m_totalTime, timings))
        return;

    RecordFrameInternal(timings);
    EndFrameInternal(slotIndex, timings);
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
    m_skyMaterial = AssetSystem::GetLoaded<Material>(sceneSettings.m_skyMaterial);

    const CameraSubmission submission{ m_gameTarget, gameCamera, clearMode, true };
    return BeginFrameInternal(std::span(&submission, 1), packet, directionalLight,
        TimeSystem::TotalTime(), nullptr);
}

void DX12Backend::Draw()
{
    RecordFrameInternal(nullptr);
}

void DX12Backend::EndDraw()
{
    EndFrameInternal(0, nullptr);
}

bool DX12Backend::BeginFrameInternal(std::span<const CameraSubmission> cameras, const RenderFramePacket& packet,
    const std::optional<DirectionalLightData>& directionalLight, float totalTime, RenderTimings* timings)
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
    }

    // 全ビューで参照する Sky Texture を解決し、未設定なら黒を渡す
    const PerFrameConstants frameConstants{
        totalTime, m_resources.ResolveTextureIndex(m_skyTexture, m_resources.BlackTexture()) };
    if (!m_frames.BeginDraw(m_device, m_pipelines, m_descriptors, !m_views.empty(), frameConstants, timings))
        return false;

    const auto cpuStart = std::chrono::steady_clock::now();

    // 未提出時はモデル確認用のライトを影なしで使う
    const DirectionalLightData fallback{ Vector3{ 0.4f, -0.7f, 0.6f }.Normalized(),
        { 1.0f, 1.0f, 1.0f }, 2.5f };
    const auto& light = directionalLight ? *directionalLight : fallback;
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

    if (timings)
        timings->m_drawCpuMs += std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - cpuStart).count();

    return true;
}

void DX12Backend::ResolveSubmissions(const RenderFramePacket& packet)
{
    for (const auto& data : packet.m_dynamicSubmissions)
    {
        // GPU Mesh を一度だけ解決し、この Renderer の添字を各 SubMesh で共有する
        const auto* mesh = m_resources.GetMesh(data.m_mesh);
        if (!mesh)
            continue;

        const auto materials = std::span(packet.m_dynamicMaterials).subspan(data.m_materialOffset, data.m_materialCount);
        const auto objectIndex = m_renderObjects.size();
        const auto firstItem = m_renderItems.size();

        for (std::size_t subMeshIndex = 0; subMeshIndex < mesh->m_subMeshes.size(); ++subMeshIndex)
        {
            // 提出時の Slot 配列を使い、空の Slot にはフレーム共通の代替 Material を使う
            const auto slot = mesh->m_subMeshes[subMeshIndex].m_materialSlot;
            const auto* cpuMaterial = slot < materials.size() ? materials[slot] : nullptr;
            const auto* material = m_resources.GetMaterial(cpuMaterial ? cpuMaterial : m_missingMaterial);
            const auto* shader = material ? material->m_shader : nullptr;
            if (!shader)
                continue;

            // 最初に対象となる Pass が見つかった時点で SubMesh を一度だけ登録する
            std::optional<std::size_t> itemIndex;
            for (const auto& pass : shader->GetPasses())
            {
                const auto type = pass.m_info.m_renderType;
                if (type != RenderType::Forward && type != RenderType::ShadowCaster)
                    continue;

                if (!itemIndex)
                {
                    itemIndex = m_renderItems.size();
                    m_renderItems.push_back({ mesh, material, shader, subMeshIndex, objectIndex });
                }
                auto& commands = type == RenderType::Forward ? m_forwardCommands : m_shadowCommands;
                commands.push_back({ *itemIndex, &pass });
            }
        }

        // 描画する SubMesh がある Renderer の定数だけをフレームに残す
        if (m_renderItems.size() != firstItem)
            m_renderObjects.push_back({ data.m_worldMatrix, data.m_instanceColor });
    }
}

void DX12Backend::RecordFrameInternal(RenderTimings* timings)
{
    if (m_views.empty())
        return;

    const auto cpuStart = std::chrono::steady_clock::now();

    // ビュー共通の記録順とバッチを確定する
    m_shadowPass.Sort(m_shadowCommands, m_renderItems);
    m_forwardPass.Build(m_forwardCommands, m_renderItems, m_renderObjects);
    m_forwardPass.Sort(m_forwardCommands, m_renderItems);

    // 確定したビューごとに描画先とカメラを切り替える
    for (const auto& view : m_views)
        RecordView(view);

    if (timings)
        timings->m_drawCpuMs += std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - cpuStart).count();
}

void DX12Backend::RecordView(const FrameView& view)
{
    if (!view.m_colorTarget)
        return;

    // 同じ Camera と Light を使い、メインの描画先より先に Shadow Map を記録する
    m_frames.BindCamera(view.m_cameraAddress);
    m_frames.BindLight(view.m_lightAddress);
    const RenderPassRecordContext context{
        m_device.GetDevice(), m_frames, m_resources, m_descriptors, m_pipelines,
        { view.m_colorTarget, view.m_shadowMap }, view.m_camera, view.m_clearMode,
        m_resources.GetMaterial(m_skyMaterial), m_renderObjects, m_renderItems, view.m_shadowLightAddresses };
    m_shadowPass.Record(m_shadowCommands, context);

    // Color と Depth の描画先を設定してから Forward と UI を記録する
    m_presentation.BeginDraw(m_frames.GetCommandList(), m_descriptors, *view.m_colorTarget);
    m_frames.BindLight(view.m_lightAddress);
    m_forwardPass.Record(m_forwardCommands, context);
    if (view.m_renderUI)
        m_uiPass.Record(context);
}

bool DX12Backend::EndFrameInternal(std::size_t slotIndex, RenderTimings* timings)
{
    m_shadowCommands.clear();
    m_forwardCommands.clear();
    m_renderItems.clear();
    m_renderObjects.clear();

    std::vector<DXRenderTarget*> drawnTargets;
    drawnTargets.reserve(m_views.size());
    for (const auto& view : m_views)
    {
        if (view.m_colorTarget)
            drawnTargets.push_back(view.m_colorTarget);
    }

    auto* presentTarget = m_presentTarget ? m_presentation.FindTarget(m_presentTarget) : nullptr;
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, presentTarget, drawnTargets, m_rawOverlayHooks, slotIndex, timings);
    m_views.clear();
    if (!submitted)
        m_IsInitialized = false;
    return submitted;
}

bool DX12Backend::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
{
    return m_IsInitialized && m_resources.UploadMesh(m_device, handle, mesh);
}

bool DX12Backend::UploadTexture(AssetHandle<Texture> handle, const TextureDesc& desc,
    const void* pixels, size_t rowPitch, size_t slicePitch)
{
    return m_IsInitialized && m_resources.UploadTexture(m_device, m_descriptors, handle, desc, pixels, rowPitch, slicePitch);
}
