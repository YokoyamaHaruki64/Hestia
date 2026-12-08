/*=============================================================================

 File   : DX12Backend.cpp
 Desc   : DX12 の機能クラスを初期化し、描画要求を委譲する。

------------------------------------------------------------------------------

 Date   : 2026/09/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Backend.h"

#include "Editor/Profiler.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/UIRenderPass.h"

#if HESTIA_EDITOR
#include "Editor/Editor.h"
#endif

using namespace Hestia;

namespace
{
    class ForwardTransparentRenderPass final : public IRenderPass
    {
    public:
        explicit ForwardTransparentRenderPass(ForwardRenderPass& forward) : m_forward(forward) {}

        void Build(std::span<const RenderData>, std::span<const UIRenderItem>,
            const DX12Resources&) override {}
        void Sort() override {}
        void Record(std::span<const RenderData> submissions, std::span<const UIRenderItem>,
            const RenderPassRecordContext& context) override
        {
            m_forward.RecordTransparent(submissions, context);
        }
        void ClearFrame() override {}

    private:
        ForwardRenderPass& m_forward;
    };
}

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
    auto& gameTarget = m_presentation.GetTarget(DX12View::Game);
    if (!m_device.CreateDevice(factory) || !m_device.CreateQueue() ||
        !m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height) ||
        !m_descriptors.Initialize(m_device.GetDevice()) ||
        !m_frames.CreateVisibleHeaps(m_device.GetDevice(), m_descriptors) ||
        !m_presentation.CreateTargets(m_device.GetDevice(), m_descriptors, gameTarget, screenSize.cx, screenSize.cy))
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

    // 記録順にPassを登録し、UIが参照する共用矩形を用意する
    auto uiPass = std::make_unique<UIRenderPass>();
    if (!uiPass->Initialize(m_device.GetDevice()))
        return false;
    auto forwardPass = std::make_unique<ForwardRenderPass>();
    auto* forward = forwardPass.get();
    m_passes.push_back(std::move(forwardPass));
    m_passes.push_back(std::make_unique<SkyRenderPass>());
    m_passes.push_back(std::make_unique<ForwardTransparentRenderPass>(*forward));
    m_passes.push_back(std::move(uiPass));

#if HESTIA_EDITOR
    // UI 用の BackBuffer RTV と SceneColor SRV を用意する
    if (editor)
    {
        if (!m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors) ||
            !editor->Initialize(hWnd, m_device.GetDevice(), m_device.GetQueue(),
                DXGI_FORMAT_R8G8B8A8_UNORM, DX12_FRAME_COUNT))
            return false;
        m_editor = editor;
        m_gameSrv = m_editor->SetViewTexture(m_device.GetDevice(), DX12View::Game, gameTarget.m_color.Get());
    }
#endif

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
        m_gameSrv = {};
        m_sceneSrv = {};
    }
#endif

    m_passes.clear();
    m_submissions.clear();
    m_uiSubmissions.clear();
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
    auto& target = m_presentation.GetTarget(DX12View::Game);
    if (!m_IsInitialized || !m_device.WaitForGPU() ||
        !m_presentation.CreateTargets(device, m_descriptors, target, width, height))
        return false;

#if HESTIA_EDITOR
    if (m_editor)
    {
        m_gameSrv = m_editor->SetViewTexture(device, DX12View::Game, target.m_color.Get());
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

bool DX12Backend::BeginDraw(std::vector<RenderData>& renderData, const Matrix4x4_SIMD& view,
    const Matrix4x4_SIMD& projection, const Vector3& position)
{
    std::vector<UIRenderItem> uiRenderData;
    return BeginDraw(renderData, uiRenderData, view, projection, position, {}, CameraClearMode::ClearColor);
}

bool DX12Backend::BeginDraw(std::vector<RenderData>& renderData, const Matrix4x4_SIMD& view,
    const Matrix4x4_SIMD& projection, const Vector3& position, AssetHandle<Texture> skyTexture,
    CameraClearMode clearMode, AssetHandle<Material> skyMaterial)
{
    std::vector<UIRenderItem> uiRenderData;
    return BeginDraw(renderData, uiRenderData, view, projection, position, skyTexture, clearMode, skyMaterial);
}

bool DX12Backend::BeginDraw(std::vector<RenderData>& renderData, std::vector<UIRenderItem>& uiRenderData,
    const Matrix4x4_SIMD& view, const Matrix4x4_SIMD& projection, const Vector3& position)
{
    return BeginDraw(renderData, uiRenderData, view, projection, position, {}, CameraClearMode::ClearColor);
}

bool DX12Backend::BeginDraw(std::vector<RenderData>& renderData, std::vector<UIRenderItem>& uiRenderData,
    const Matrix4x4_SIMD& view, const Matrix4x4_SIMD& projection, const Vector3& position,
    AssetHandle<Texture> skyTexture, CameraClearMode clearMode, AssetHandle<Material> skyMaterial)
{
    if (!m_IsInitialized || renderData.size() > MAX_DRAW_COUNT || uiRenderData.size() > MAX_DRAW_COUNT)
        return false;

    // 不正な enum 値は背景をクリア色へ戻す
    m_cameraClearMode = clearMode == CameraClearMode::Sky
        ? CameraClearMode::Sky : CameraClearMode::ClearColor;
    m_skyMaterial = skyMaterial;

    // メインの Present と各ビューの描画は、それぞれの表示先の状態で決める
    RECT client{};
    m_presentMain = !IsIconic(m_window) && GetClientRect(m_window, &client) &&
        client.right > 0 && client.bottom > 0;
    m_drawGame = m_presentMain;
    const CameraConstants* sceneCamera = nullptr;
#if HESTIA_EDITOR
    m_drawScene = false;
    if (m_editor)
    {
        m_drawGame = m_editor->IsGameDisplayed(m_presentMain);
        const auto* scene = m_editor->GetSceneView(m_presentMain);
        if (!m_presentMain && !m_drawGame && !scene && !m_editor->HasVisiblePlatformWindow())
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
            auto& target = m_presentation.GetTarget(DX12View::Scene);
            if (target.m_viewport.Width != scene->m_size.x || target.m_viewport.Height != scene->m_size.y)
            {
                auto* device = m_device.GetDevice();
                if ((!target.m_color || m_device.WaitForGPU()) &&
                    m_presentation.CreateTargets(device, m_descriptors, target,
                        static_cast<int>(scene->m_size.x), static_cast<int>(scene->m_size.y)))
                    m_sceneSrv = m_editor->SetViewTexture(device, DX12View::Scene, target.m_color.Get());
            }

            // リサイズに失敗した場合は、ほかの描画を続けて次のフレームで再試行する
            m_drawScene = target.m_viewport.Width == scene->m_size.x && target.m_viewport.Height == scene->m_size.y;
            if (m_drawScene)
                sceneCamera = &scene->m_camera;
        }
    }
    else
#endif
    if (!m_presentMain)
        return false;

    const CameraConstants gameCamera{ view, projection, position };
    if (!m_frames.BeginDraw(m_device, m_pipelines, m_drawGame ? &gameCamera : nullptr, sceneCamera))
        return false;

    // System Texture は Material の記録より前に一度だけ共有テーブルへ設定する
    if ((m_drawGame || sceneCamera) && !m_frames.BindSystemTexture(
        m_device.GetDevice(), m_resources, m_descriptors, skyTexture))
    {
        m_frames.GetCommandList()->Close();
        return false;
    }

    // 表示先があるビューで描画提出を共有する
    if (m_drawGame || sceneCamera)
        m_submissions.swap(renderData);
    else
        renderData.clear();
    if (m_drawGame)
        m_uiSubmissions.swap(uiRenderData);
    else
        uiRenderData.clear();
    return true;
}

void DX12Backend::Draw()
{
    if (!m_drawGame
#if HESTIA_EDITOR
        && !m_drawScene
#endif
        )
        return;

    HESTIA_PROFILE_SCOPE(Profiler::Section::DrawCPU);
    // ビュー共通の記録順とバッチを確定する
    for (const auto& pass : m_passes)
    {
        pass->Build(m_submissions, m_uiSubmissions, m_resources);
        pass->Sort();
    }
    if (m_drawGame)
        RecordView(DX12View::Game);
#if HESTIA_EDITOR
    if (m_drawScene)
        RecordView(DX12View::Scene);
#endif
}

void DX12Backend::RecordView(DX12View view)
{
    // ビューのカメラを設定し、登録された Pass 順に同じ描画先へ記録する
    m_presentation.BeginDraw(m_frames.GetCommandList(), m_descriptors, m_presentation.GetTarget(view));
    m_frames.BindCamera(view);
    const RenderPassRecordContext context{
        m_device.GetDevice(), m_frames, m_resources, m_descriptors, m_pipelines, view, m_cameraClearMode, m_skyMaterial };
    for (const auto& pass : m_passes)
        pass->Record(m_submissions, m_uiSubmissions, context);
}

void DX12Backend::EndDraw()
{
    // CPU側の記録が終わったので、フレームの送信結果にかかわらず借用参照を解除する
    for (const auto& pass : m_passes)
        pass->ClearFrame();
    m_submissions.clear();
    m_uiSubmissions.clear();
#if HESTIA_EDITOR
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, m_editor, m_drawGame ? m_gameSrv : D3D12_GPU_DESCRIPTOR_HANDLE{},
        m_drawScene ? m_sceneSrv : D3D12_GPU_DESCRIPTOR_HANDLE{});
#else
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors, m_presentMain);
#endif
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

