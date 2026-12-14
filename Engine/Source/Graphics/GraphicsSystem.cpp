/*=============================================================================

 File   : GraphicsSystem.cpp
 Desc   : GraphicsSystem の初期化、Asset Upload、描画受付を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/GraphicsSystem.h"

#include "Graphics/DX12Backend.h"
#include <utility>

#if HESTIA_EDITOR
#include "Editor/Editor.h"
#endif

namespace Hestia
{
    GraphicsSystem::GraphicsSystem() = default;

    GraphicsSystem::~GraphicsSystem()
    {
        Finalize();
    }

    bool GraphicsSystem::Initialize(HWND hWnd, int width, int height, Editor* editor)
    {
        if (s_instance)
            return false;

        auto backend = std::make_unique<DX12Backend>();
        // Backend が作成した描画先の寸法を初期値にする
        m_screenSize = { static_cast<float>(width), static_cast<float>(height) };
        m_cameraClearMode = CameraClearMode::ClearColor;
#if HESTIA_EDITOR
        if (editor)
            m_screenSize = editor->GetGameScreenSize();
#endif
        m_gameTarget.SetInitialSize(static_cast<int>(m_screenSize.x), static_cast<int>(m_screenSize.y));
        backend->SetGameTarget(&m_gameTarget);
        if (!backend->Initialize(hWnd, width, height, editor))
            return false;

        // ゲームカメラが提出される前の正射影を用意する
        const CameraProjection projection{ .m_type = CameraProjection::Type::Orthographic,
            .m_aspect = m_screenSize.x / m_screenSize.y, .m_nearZ = 0.1f, .m_farZ = 100.0f,
            .m_orthographicHeight = m_screenSize.y };
        m_gameCamera = CameraConstants::FromPose({}, Quaternion::Identity(), projection);

        m_renderQueue.reserve(DX12Backend::MAX_DRAW_COUNT);
        m_DX12Backend = std::move(backend);
        s_instance = this;
        return true;
    }

    void GraphicsSystem::Finalize()
    {
        if (m_DX12Backend)
        {
            m_DX12Backend->Finalize();
            m_DX12Backend.reset();
        }

        m_renderQueue.clear();
        m_rendererContexts.clear();
        m_directionalLight.reset();
        if (s_instance == this)
            s_instance = nullptr;
    }

    bool GraphicsSystem::Submit(RenderData renderData)
    {
        if (!s_instance || !s_instance->m_DX12Backend ||
            s_instance->m_renderQueue.size() >= DX12Backend::MAX_DRAW_COUNT ||
            renderData.mesh == nullptr)
            return false;

        // 型消去された Renderer Context は、提出が消費されるまでコピーして保持する
        if (renderData.rendererKind == RendererKind::UI)
        {
            auto& context = s_instance->m_rendererContexts.emplace_back(
                *static_cast<UIRenderContext*>(renderData.context));
            renderData.context = &context;
        }

        s_instance->m_renderQueue.push_back(std::move(renderData));
        return true;
    }

    void GraphicsSystem::SetGameCamera(const CameraConstants& camera, CameraClearMode clearMode)
    {
        if (s_instance)
        {
            s_instance->m_gameCamera = camera;
            s_instance->m_cameraClearMode = clearMode == CameraClearMode::Sky
                ? CameraClearMode::Sky : CameraClearMode::ClearColor;
        }
    }

    void GraphicsSystem::SubmitDirectionalLight(const DirectionalLightData& light)
    {
        if (s_instance && !s_instance->m_directionalLight)
            s_instance->m_directionalLight = light;
    }

    Vector2 GraphicsSystem::GetScreenSize()
    {
        return s_instance ? s_instance->m_screenSize : Vector2{};
    }

    bool GraphicsSystem::ResizeScreen(Vector2 size)
    {
        constexpr float maxDimension = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        if (!s_instance || !(size.x >= 1.0f && size.x <= maxDimension &&
            size.y >= 1.0f && size.y <= maxDimension) ||
            size.x != std::trunc(size.x) || size.y != std::trunc(size.y))
            return false;

        auto& screenSize = s_instance->m_screenSize;
        if (size.x == screenSize.x && size.y == screenSize.y)
            return true;

        // 再作成が成功してから投影と呼び出し側に新しい寸法を公開する
        if (!s_instance->m_gameTarget.Resize(static_cast<int>(size.x), static_cast<int>(size.y)))
            return false;
        screenSize = size;
        return true;
    }

    bool GraphicsSystem::NotifyRenderTargetResized(const RenderTarget* target, int width, int height)
    {
        if (!s_instance || !s_instance->m_DX12Backend || !target)
            return false;

        if (target == &s_instance->m_gameTarget)
            return s_instance->m_DX12Backend->ResizeScreen(width, height);
        return s_instance->m_DX12Backend->ResizeRenderTarget(target, width, height);
    }

    bool GraphicsSystem::UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        return m_DX12Backend && m_DX12Backend->UploadMesh(handle, mesh);
    }

    bool GraphicsSystem::UploadTexture(
        AssetHandle<Texture> handle,
        const TextureDesc& desc,
        const void* pixels,
        size_t rowPitch,
        size_t slicePitch)
    {
        return m_DX12Backend && m_DX12Backend->UploadTexture(
            handle, desc, pixels, rowPitch, slicePitch);
    }

    void GraphicsSystem::Render()
    {
        if (!m_DX12Backend)
            return;

        // 現在の描画サイズから、影に使う Aspect と描画用 Projection を揃える
        auto camera = m_gameCamera;
        camera.m_frustum.m_aspect = m_screenSize.x / m_screenSize.y;
        camera.m_projection = camera.m_frustum.ToMatrix();

        // 視点は保持し、背景モードと平行光は今回の Render で消費する
        const auto clearMode = std::exchange(m_cameraClearMode, CameraClearMode::ClearColor);
        const auto light = std::exchange(m_directionalLight, std::nullopt);
        m_DX12Backend->Update();
        if (!m_DX12Backend->BeginDraw(m_renderQueue, camera, clearMode, light))
        {
            // 最小化などで描画を見送ったフレームの提出を持ち越さない
            m_renderQueue.clear();
            m_rendererContexts.clear();
            return;
        }

        // 確定した描画を記録して送信する
        m_DX12Backend->Draw();
        m_DX12Backend->EndDraw();
        m_rendererContexts.clear();
    }
}
