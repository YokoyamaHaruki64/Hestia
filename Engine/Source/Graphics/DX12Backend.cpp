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
    if (!m_device.CreateDevice(factory) || !m_device.CreateQueue() ||
        !m_presentation.CreateSwapChain(factory.Get(), m_device.GetQueue(), hWnd, width, height) ||
        !m_descriptors.Initialize(m_device.GetDevice()) ||
        !m_frames.CreateVisibleHeaps(m_device.GetDevice(), m_descriptors) ||
        !m_presentation.CreateTargets(m_device.GetDevice(), m_descriptors, screenSize.cx, screenSize.cy))
        return false;

    // 転送と描画でフェンスを共用する。白 Texture は公開 Upload API を有効化する前に用意する。
    if (!m_frames.CreateCommandLists(m_device.GetDevice()) ||
        !m_resources.Initialize(m_device.GetDevice()) || !m_device.CreateFence() ||
        !m_resources.CreateWhiteTexture(m_device, m_descriptors))
        return false;

    // フレームを受け付ける前に、固定の描画設定と定数の書き込み先を確保する。
    if (!m_pipelines.Initialize(m_device.GetDevice()) ||
        !m_frames.CreateConstants(m_device.GetDevice()))
        return false;

#if HESTIA_EDITOR
    // UI 用の BackBuffer RTV と SceneColor SRV を用意する
    if (editor)
    {
        if (!m_presentation.CreateBackBufferViews(m_device.GetDevice(), m_descriptors) ||
            !editor->Initialize(hWnd, m_device.GetDevice(), m_device.GetQueue(),
                DXGI_FORMAT_R8G8B8A8_UNORM, DX12_FRAME_COUNT))
            return false;
        m_editor = editor;
        m_gameSrv = m_editor->SetGameTexture(m_device.GetDevice(), m_presentation.GetSceneColor());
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
    }
#endif

    m_forwardPass.ClearFrame();
    m_submissions.clear();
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
    if (!m_IsInitialized || !m_device.WaitForGPU() ||
        !m_presentation.CreateTargets(device, m_descriptors, width, height))
        return false;

#if HESTIA_EDITOR
    if (m_editor)
    {
        m_gameSrv = m_editor->SetGameTexture(device, m_presentation.GetSceneColor());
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
    const Matrix4x4_SIMD& projection)
{
    if (!m_IsInitialized || renderData.size() > MAX_DRAW_COUNT)
        return false;

    // メインの Present と Scene 描画は、切り離した GameWindow の表示先に応じて決める
    RECT client{};
    m_presentMain = !IsIconic(m_window) && GetClientRect(m_window, &client) &&
        client.right > 0 && client.bottom > 0;
    m_drawScene = m_presentMain;
#if HESTIA_EDITOR
    if (m_editor)
    {
        m_drawScene = m_editor->IsGameDisplayed(m_presentMain);
        if (!m_presentMain && !m_drawScene && !m_editor->HasVisiblePlatformWindow())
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
    }
    else
#endif
    if (!m_presentMain)
        return false;

    if (!m_frames.BeginDraw(m_device, m_presentation, m_descriptors, m_pipelines, view, projection, m_drawScene))
        return false;

    // 表示先のないゲーム描画の提出はそのフレームで破棄する
    if (m_drawScene)
        m_submissions.swap(renderData);
    else
        renderData.clear();
    return true;
}

void DX12Backend::Draw()
{
    if (!m_drawScene)
        return;

    HESTIA_PROFILE_SCOPE(Profiler::Section::DrawCPU);
    // 同じ提出列をBuildとRecordで参照し、Sortで記録順とバッチを確定
    IRenderPass& pass = m_forwardPass;
    pass.Build(m_submissions, m_resources);
    pass.Sort();
    pass.Record(m_submissions, { m_device.GetDevice(), m_frames, m_resources, m_descriptors, m_pipelines });
}

void DX12Backend::EndDraw()
{
    // CPU側の記録が終わったので、フレームの送信結果にかかわらず借用参照を解除する
    m_forwardPass.ClearFrame();
    m_submissions.clear();
#if HESTIA_EDITOR
    const bool submitted = m_frames.EndDraw(m_device, m_presentation, m_descriptors,
        m_presentMain, m_editor, m_drawScene ? m_gameSrv : D3D12_GPU_DESCRIPTOR_HANDLE{});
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

