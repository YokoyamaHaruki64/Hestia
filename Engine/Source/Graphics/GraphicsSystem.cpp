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
#include "Utility/Include/Math/H_SIMDMath.h"

#include <cmath>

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
        if (!backend->Initialize(hWnd, width, height, editor))
            return false;

        // Backend が作成した描画先の寸法を初期値にする
        m_screenSize = { static_cast<float>(width), static_cast<float>(height) };
        m_cameraClearMode = CameraClearMode::ClearColor;
        m_skyTexture = {};
        m_skyMaterial = {};
#if HESTIA_EDITOR
        if (editor)
            m_screenSize = editor->GetGameScreenSize();
#endif

        // 既存の正射影生成を使い、初期値を作るときだけSIMD版へ変換する
        m_gameCamera = {};
        m_gameCamera.m_projection = Matrix4x4_SIMD::Load(Matrix4x4::OrthographicLH(
            m_screenSize.x, m_screenSize.y, 0.1f, 100.0f));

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
        m_uiRenderQueue.clear();
        if (s_instance == this)
            s_instance = nullptr;
    }

    bool GraphicsSystem::Submit(RenderData renderData)
    {
        if (!s_instance || !s_instance->m_DX12Backend ||
            s_instance->m_renderQueue.size() >= DX12Backend::MAX_DRAW_COUNT ||
            renderData.mesh == nullptr)
            return false;

        s_instance->m_renderQueue.push_back(std::move(renderData));
        return true;
    }

    bool GraphicsSystem::SubmitUI(UIRenderItem item)
    {
        if (!s_instance || !s_instance->m_DX12Backend ||
            s_instance->m_uiRenderQueue.size() >= DX12Backend::MAX_DRAW_COUNT)
            return false;

        s_instance->m_uiRenderQueue.push_back(std::move(item));
        return true;
    }

    void GraphicsSystem::SetView(const Matrix4x4_SIMD& view, const Vector3& position)
    {
        if (s_instance)
        {
            s_instance->m_gameCamera.m_view = view;
            s_instance->m_gameCamera.m_position = position;
        }
    }

    void GraphicsSystem::SetProj(const Matrix4x4_SIMD& projection)
    {
        if (s_instance)
            s_instance->m_gameCamera.m_projection = projection;
    }

    void GraphicsSystem::SetCameraClearMode(CameraClearMode mode)
    {
        if (s_instance)
            s_instance->m_cameraClearMode = mode == CameraClearMode::Sky
                ? CameraClearMode::Sky : CameraClearMode::ClearColor;
    }

    void GraphicsSystem::SetSkyTexture(AssetHandle<Texture> texture)
    {
        if (s_instance)
            s_instance->m_skyTexture = texture;
    }

    void GraphicsSystem::SetSkyMaterial(AssetHandle<Material> material)
    {
        if (s_instance)
            s_instance->m_skyMaterial = material;
    }

    Matrix4x4_SIMD GraphicsSystem::GetView()
    {
        return s_instance ? s_instance->m_gameCamera.m_view : Matrix4x4_SIMD::Identity();
    }

    Matrix4x4_SIMD GraphicsSystem::GetProjection()
    {
        if (!s_instance)
            return Matrix4x4_SIMD::Identity();

        // カメラの縦の倍率と奥行きを保ち、クリップ空間の X だけ描画サイズに合わせる
        auto projection = s_instance->m_gameCamera.m_projection;
        const float xScale = projection.At(0);
        const float yScale = projection.At(5);
        if (xScale != 0.0f && yScale != 0.0f)
        {
            const auto size = s_instance->m_screenSize;
            const float scale = std::abs(yScale / xScale) / (size.x / size.y);
            for (std::size_t row = 0; row < 4; ++row)
                projection.At(row * 4) *= scale;
        }
        return projection;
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
        if (!s_instance->m_DX12Backend->ResizeScreen(static_cast<int>(size.x), static_cast<int>(size.y)))
            return false;
        screenSize = size;
        return true;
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

        m_DX12Backend->Update();

        if (!m_DX12Backend->BeginDraw(m_renderQueue, m_uiRenderQueue, m_gameCamera.m_view,
            GetProjection(), m_gameCamera.m_position, m_skyTexture, m_cameraClearMode, m_skyMaterial))
        {
            // 最小化などで描画を見送ったフレームの提出を持ち越さない
            m_renderQueue.clear();
            m_uiRenderQueue.clear();
            return;
        }

        m_DX12Backend->Draw();
        m_DX12Backend->EndDraw();
    }
}
