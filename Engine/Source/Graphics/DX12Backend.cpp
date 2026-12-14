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
#include "Editor/Profiler.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
#include "Scene/SceneSystem.h"
#include <algorithm>
#include <optional>

#if HESTIA_EDITOR
#include "Editor/Editor.h"
#endif

using namespace Hestia;

bool DX12Backend::Initialize(HWND hWnd, int width, int height, [[maybe_unused]] Editor* editor)
{
    if (m_device.GetDevice() || !hWnd || width <= 0 || height <= 0)
        return false;

    // Editor は GameWindow、それ以外はクライアント寸法で描画先を作る
    SIZE screenSize{ width, height };
#if HESTIA_EDITOR
    if (editor)
    {
        const auto size = editor->GetGameScreenSize();
        screenSize = { static_cast<LONG>(size.x), static_cast<LONG>(size.y) };
    }
#endif

    // Device と Queue を先に作り、描画先と Descriptor が同じ Device を使う
    ComPtr<IDXGIFactory7> factory;
    DXRenderTarget* gameTarget = nullptr;
    if (!m_device.CreateDevice(factory) || !m_device.CreateQueue() ||
        !m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height) ||
        !m_descriptors.Initialize(m_device.GetDevice()) ||
        !m_frames.CreateVisibleHeaps(m_device.GetDevice(), m_descriptors))
        return false;
    gameTarget = m_presentation.EnsureColorTarget(m_device.GetDevice(), m_descriptors, m_gameTarget,
        screenSize.cx, screenSize.cy);
    if (!gameTarget)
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

    // 記録順に Pass を登録し、同じ添字で Command 列を割り当てる
    m_passes.resize(PassIndex::Count);
    m_passCommands.resize(m_passes.size());
    m_passes[PassIndex::ShadowCaster] = std::make_unique<ShadowPass>();
    m_passes[PassIndex::Forward] = std::make_unique<ForwardRenderPass>();
    m_passes[PassIndex::UI] = std::make_unique<UIRenderPass>();

#if HESTIA_EDITOR
    // UI 用の BackBuffer RTV と SceneColor SRV を用意する
    if (editor)
    {
        if (!m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors) ||
            !editor->Initialize(hWnd, m_device.GetDevice(), m_device.GetQueue(),
                DXGI_FORMAT_R8G8B8A8_UNORM, DX12_FRAME_COUNT))
            return false;
        m_editor = editor;
        gameTarget->m_editorSrv = m_editor->SetViewTexture(m_device.GetDevice(), 0, gameTarget->m_color.Get());
    }
#endif

    m_views.reserve(DX12_MAX_VIEW_SHADOW_SRV_COUNT);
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

#if HESTIA_EDITOR
    if (m_editor)
    {
        m_editor->Finalize();
        m_editor = nullptr;
    }
#endif

    m_passes.clear();
    m_passCommands.clear();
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

bool DX12Backend::ResizeScreen(int width, int height)
{
    // メインと切り離し先の両方が、既存の描画先と Descriptor を使い終わるまで待つ
    auto* device = m_device.GetDevice();
    if (!m_IsInitialized || !m_device.WaitForGPU())
        return false;
    auto* target = m_presentation.EnsureColorTarget(device, m_descriptors, m_gameTarget, width, height);
    if (!target)
        return false;

#if HESTIA_EDITOR
    if (m_editor)
    {
        target->m_editorSrv = m_editor->SetViewTexture(device, 0, target->m_color.Get());
        return true;
    }
#endif

    // SceneColor を直接コピーする構成では、BackBuffer も同じ寸法に揃える
    if (!m_presentation.ResizeBackBuffers(device, m_descriptors, width, height))
    {
        m_IsInitialized = false;
        return false;
    }
    m_clientSize = { width, height };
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

bool DX12Backend::BeginDraw(std::vector<RenderData>& renderData,
    const CameraConstants& gameCamera, CameraClearMode clearMode,
    const std::optional<DirectionalLightData>& directionalLight)
{
    if (!m_IsInitialized || renderData.size() > MAX_DRAW_COUNT)
        return false;

    // メインの Present を先に判定し、このフレームの描画ビューを集める
    m_views.clear();
    RECT client{};
    m_presentMain = !IsIconic(m_window) && GetClientRect(m_window, &client) &&
        client.right > 0 && client.bottom > 0;
#if HESTIA_EDITOR
    if (m_editor)
    {
        if (m_editor->IsGameDisplayed(m_presentMain))
        {
            if (auto* gameTarget = m_presentation.FindTarget(m_gameTarget))
                m_views.push_back({ m_gameTarget, gameTarget, nullptr, gameCamera, clearMode, true, m_views.size() });
        }
        const auto* scene = m_editor->GetSceneView(m_presentMain);
        if (!m_presentMain && m_views.empty() && !scene && !m_editor->HasVisiblePlatformWindow())
            return false;

        // Editor のメインの BackBuffer は GameWindow の寸法から独立している
        if (m_presentMain && (m_clientSize.cx != client.right || m_clientSize.cy != client.bottom))
        {
            if (!m_device.WaitForGPU() || !m_presentation.ResizeBackBuffers(
                m_device.GetDevice(), m_descriptors, client.right, client.bottom))
            {
                m_IsInitialized = false;
                return false;
            }
            m_clientSize = { client.right, client.bottom };
        }

        if (scene)
        {
            // Scene の投影と描画先は同じ要求寸法を使う
            const auto* sceneKey = m_editor->GetSceneRenderTarget();
            const int sceneWidth = static_cast<int>(scene->m_size.x);
            const int sceneHeight = static_cast<int>(scene->m_size.y);
            DXRenderTarget* target = m_presentation.FindTarget(sceneKey);
            if (!m_presentation.HasTargetWithSize(sceneKey, sceneWidth, sceneHeight))
            {
                auto* device = m_device.GetDevice();
                if ((!target || m_device.WaitForGPU()))
                {
                    target = m_presentation.EnsureColorTarget(device, m_descriptors, sceneKey, sceneWidth, sceneHeight);
                    if (target)
                        target->m_editorSrv = m_editor->SetViewTexture(device, 1, target->m_color.Get());
                }
            }

            // リサイズに失敗した場合は、ほかの描画を続けて次のフレームで再試行する
            if (m_presentation.HasTargetWithSize(sceneKey, sceneWidth, sceneHeight) && target)
            {
                // Scene の視点と投影に、Game Camera の影設定と背景モードを適用する
                auto sceneCamera = scene->m_camera;
                sceneCamera.m_shadowDistance = gameCamera.m_shadowDistance;
                sceneCamera.m_cascadeCount = gameCamera.m_cascadeCount;
                sceneCamera.m_cascadeEndFractions = gameCamera.m_cascadeEndFractions;
                m_views.push_back({ sceneKey, target, nullptr, sceneCamera, clearMode, false, m_views.size() });
            }
        }
    }
    else
#endif
    {
        if (!m_presentMain)
            return false;
        if (auto* gameTarget = m_presentation.FindTarget(m_gameTarget))
            m_views.push_back({ m_gameTarget, gameTarget, nullptr, gameCamera, clearMode, true, m_views.size() });
    }

    // Fence 完了済みのフレーム資源に切り替えてからビューごとの定数を配置する
    if (!m_frames.BeginDraw(m_device, m_pipelines, !m_views.empty()))
        return false;
    auto* device = m_device.GetDevice();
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
        // 共通の分割比を、このビュー自身の視錐台と影距離から深度へ変換する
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
        if (validCascades)
        {
            if (auto* map = m_presentation.EnsureShadowMap(device, m_descriptors, view.m_target))
                view.m_shadowMap = map;
            else
                constants.m_cascadeCount = 0;
        }
        else
            constants.m_cascadeCount = 0;

        // ビュー用のLight定数と、ShadowCasterの各区間用定数を配置する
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

    if (!m_views.empty())
    {
        // Scene の Texture を全ビュー共通のテーブルに設定し、未解決なら既定の黒を使う
        const auto* skyTexture = AssetSystem::GetLoaded<Texture>(SceneSystem::GetSettings().m_skyTexture);
        const auto textureHandle = skyTexture ? skyTexture->m_handle : AssetHandle<Texture>{};
        if (!m_frames.BindSystemTexture(device, m_resources, m_descriptors, textureHandle))
        {
            m_frames.GetCommandList()->Close();
            return false;
        }

        // 提出の解決結果を全ビューで共有する
        ResolveSubmissions(renderData);
    }
    renderData.clear();
    return true;
}

void DX12Backend::ResolveSubmissions(std::span<const RenderData> submissions)
{
    HESTIA_PROFILE_SCOPE(Profiler::Section::DrawCPU);
    std::optional<const Material*> fallback;
    for (const auto& data : submissions)
    {
        // GPU Mesh を一度だけ解決し、この Renderer の添字を各 SubMesh で共有する
        if (!data.mesh)
            continue;

        const auto* mesh = m_resources.GetMesh(data.mesh->m_handle);
        if (!mesh)
            continue;

        const auto objectIndex = m_renderObjects.size();
        const auto firstItem = m_renderItems.size();

        for (std::size_t subMeshIndex = 0; subMeshIndex < mesh->m_subMeshes.size(); ++subMeshIndex)
        {
            // 提出時の Slot 配列を使い、空の Slot にはフレーム共通の代替 Material を使う
            const auto slot = mesh->m_subMeshes[subMeshIndex].m_materialSlot;
            const auto* material = slot < data.materials.size() ? data.materials[slot] : nullptr;
            if (!material)
            {
                if (!fallback)
                    fallback = AssetSystem::Get(AssetSystem::Load<Material>("Materials/MissingMaterial.material"));
                material = *fallback;
            }
            const auto* shader = material ? material->GetShader() : nullptr;
            if (!shader)
                continue;

            // 最初に対象となる Pass が見つかった時点で SubMesh を一度だけ登録する
            std::optional<std::size_t> itemIndex;
            for (const auto& pass : shader->GetPasses())
            {
                // UI 提出は Renderer の種類を使い、それ以外は Shader の RenderType を使う
                std::optional<PassIndex> destination;
                if (data.rendererKind == RendererKind::UI)
                    destination = PassIndex::UI;
                else
                {
                    switch (pass.m_info.m_renderType)
                    {
                    case RenderType::ShadowCaster: destination = PassIndex::ShadowCaster; break;
                    case RenderType::Forward: destination = PassIndex::Forward; break;
                    case RenderType::GBuffer: break;
                    }
                }
                if (!destination)
                    continue;

                if (!itemIndex)
                {
                    itemIndex = m_renderItems.size();
                    m_renderItems.push_back({ mesh, material, shader, subMeshIndex, objectIndex });
                }
                m_passCommands[*destination].push_back({ *itemIndex, &pass });
            }
        }

        // 描画する SubMesh がある Renderer の定数だけをフレームに残す
        if (m_renderItems.size() != firstItem)
            m_renderObjects.push_back({ data.worldMatrix, data.instanceColor, data.rendererKind, data.context });
    }
}

void DX12Backend::Draw()
{
    if (m_views.empty())
        return;

    HESTIA_PROFILE_SCOPE(Profiler::Section::DrawCPU);
    // ビュー共通の記録順とバッチを確定する
    for (std::size_t index = 0; index < m_passes.size(); ++index)
    {
        const auto& pass = m_passes[index];
        if (!pass)
            continue;
        auto& commands = m_passCommands[index];
        pass->Build(commands, m_renderItems, m_renderObjects);
        pass->Sort(commands, m_renderItems);
    }

    // 確定したビューごとに描画先とカメラを切り替える
    for (const auto& view : m_views)
        RecordView(view);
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
        { view.m_colorTarget, view.m_shadowMap }, view.m_camera, view.m_clearMode, view.m_renderUI,
        m_renderObjects, m_renderItems, view.m_shadowLightAddresses };
    m_passes[PassIndex::ShadowCaster]->Record(m_passCommands[PassIndex::ShadowCaster], context);

    // Color と Depth の描画先を設定してから Forward と UI を記録する
    m_presentation.BeginDraw(m_frames.GetCommandList(), m_descriptors, *view.m_colorTarget);
    m_frames.BindLight(view.m_lightAddress);
    m_frames.BindShadowMap(context.m_device, m_descriptors, view.m_viewIndex,
        view.m_shadowMap ? view.m_shadowMap->m_depthSrvIndex : UINT32_MAX);
    for (std::size_t index = PassIndex::Forward; index < m_passes.size(); ++index)
        if (const auto& pass = m_passes[index])
            pass->Record(m_passCommands[index], context);
}

void DX12Backend::EndDraw()
{
    for (auto& commands : m_passCommands)
        commands.clear();
    m_renderItems.clear();
    m_renderObjects.clear();

    auto* presentTarget = m_presentation.FindTarget(m_gameTarget);
#if HESTIA_EDITOR
    // このフレームに描画したビューの Color だけを Editor に渡す
    std::vector<DXRenderTarget*> drawnTargets;
    drawnTargets.reserve(m_views.size());
    D3D12_GPU_DESCRIPTOR_HANDLE gameSrv{};
    D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv{};
    if (m_editor)
    {
        for (const auto& view : m_views)
        {
            drawnTargets.push_back(view.m_colorTarget);
            if (view.m_target == m_gameTarget && view.m_colorTarget)
                gameSrv = view.m_colorTarget->m_editorSrv;
            else if (view.m_target == m_editor->GetSceneRenderTarget() && view.m_colorTarget)
                sceneSrv = view.m_colorTarget->m_editorSrv;
        }
    }
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, presentTarget, m_editor, drawnTargets, gameSrv, sceneSrv);
#else
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, presentTarget);
#endif
    m_views.clear();
    if (!submitted)
        m_IsInitialized = false;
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

