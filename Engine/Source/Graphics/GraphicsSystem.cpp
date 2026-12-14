/*=============================================================================

 File   : GraphicsSystem.cpp
 Desc   : GraphicsSystem の初期化、Asset Upload、描画受付を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/GraphicsSystem.h"

#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Graphics/DX12Backend.h"
#include "Scene/SceneSystem.h"
#include "Time/TimeSystem.h"
#include <utility>

namespace Hestia
{
    GraphicsSystem::GraphicsSystem() = default;

    GraphicsSystem::~GraphicsSystem()
    {
        Finalize();
    }

    bool GraphicsSystem::Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize)
    {
        if (s_instance)
            return false;

        auto backend = std::make_unique<DX12Backend>();
        m_screenSize = initialGameSize.x >= 1.0f && initialGameSize.y >= 1.0f
            ? initialGameSize
            : Vector2{ static_cast<float>(width), static_cast<float>(height) };
        m_cameraClearMode = CameraClearMode::ClearColor;
        m_gameTarget.SetInitialSize(static_cast<int>(m_screenSize.x), static_cast<int>(m_screenSize.y));
        backend->SetGameTarget(&m_gameTarget);
        if (!backend->Initialize(hWnd, width, height, initialGameSize))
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

        m_cameras.clear();
        m_renderQueue.clear();
        m_rendererContexts.clear();
        m_completedTimings.clear();
        m_directionalLight.reset();
        if (s_instance == this)
            s_instance = nullptr;
    }

    void GraphicsSystem::SetPresentTarget(const RenderTarget* target)
    {
        if (m_DX12Backend)
            m_DX12Backend->SetPresentTarget(target);
    }

    void GraphicsSystem::SetMissingMaterial(const Material* material)
    {
        if (!m_DX12Backend || !material)
            return;

        m_DX12Backend->SetMissingMaterial(material);
        m_DX12Backend->SyncMaterial(DX12Resources::BuildMaterialSyncData(*material));
    }

    void GraphicsSystem::AddOverlayHook(std::unique_ptr<IOverlayHook> hook)
    {
        if (m_DX12Backend)
            m_DX12Backend->AddOverlayHook(std::move(hook));
    }

    void GraphicsSystem::ClearOverlayHooks()
    {
        if (m_DX12Backend)
            m_DX12Backend->ClearOverlayHooks();
    }

    void GraphicsSystem::OnWindowResized(int width, int height)
    {
        if (m_DX12Backend)
            m_DX12Backend->ResizeBackBuffer(width, height);
    }

    void GraphicsSystem::Flush(bool waitForGpu)
    {
        if (waitForGpu && m_DX12Backend)
            m_DX12Backend->WaitForGPU();
    }

    ID3D12Device* GraphicsSystem::GetInitDevice() const
    {
        return m_DX12Backend ? m_DX12Backend->GetDevice() : nullptr;
    }

    ID3D12CommandQueue* GraphicsSystem::GetInitCommandQueue() const
    {
        return m_DX12Backend ? m_DX12Backend->GetCommandQueue() : nullptr;
    }

    bool GraphicsSystem::PopRenderTimings(RenderTimings& out)
    {
        if (m_completedTimings.empty())
            return false;

        out = m_completedTimings.front();
        m_completedTimings.pop_front();
        return true;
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

    void GraphicsSystem::SubmitCamera(const CameraSubmission& submission)
    {
        if (s_instance && s_instance->m_DX12Backend)
            s_instance->m_cameras.push_back(submission);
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

        // dirty な Material を同期し、Scene の Sky 設定を解決する
        for (Material* dirty : Material::ConsumeDirtyMaterials())
        {
            if (dirty)
                m_DX12Backend->SyncMaterial(DX12Resources::BuildMaterialSyncData(*dirty));
        }

        const auto& settings = SceneSystem::GetSettings();
        const auto* skyTexture = AssetSystem::GetLoaded<Texture>(settings.m_skyTexture);
        const auto skyHandle = skyTexture ? skyTexture->m_handle : AssetHandle<Texture>{};
        if (skyHandle.m_index != m_lastSkyTexture.m_index ||
            skyHandle.m_generation != m_lastSkyTexture.m_generation)
        {
            m_lastSkyTexture = skyHandle;
            m_DX12Backend->SetSkyTexture(skyHandle);
        }
        const auto* skyMaterial = AssetSystem::GetLoaded<Material>(settings.m_skyMaterial);

        // 視点は保持し、背景モードと平行光は今回の Render で消費する
        const auto clearMode = std::exchange(m_cameraClearMode, CameraClearMode::ClearColor);
        const auto light = std::exchange(m_directionalLight, std::nullopt);
        if (m_autoSubmitGameCamera)
        {
            auto camera = m_gameCamera;
            camera.m_frustum.m_aspect = m_screenSize.x / m_screenSize.y;
            camera.m_projection = camera.m_frustum.ToMatrix();
            m_cameras.push_back({ &m_gameTarget, camera, clearMode, true });
        }

        RenderTimings timings{ .m_frameNumber = m_currentFrameNumber };
        RenderTimings* timingsPtr = m_collectTimings ? &timings : nullptr;
        m_DX12Backend->Update();
        m_DX12Backend->RenderFrame(m_cameras, m_renderQueue, light, TimeSystem::TotalTime(), skyMaterial, 0, timingsPtr);
        if (m_collectTimings)
            m_completedTimings.push_back(timings);

        m_cameras.clear();
        m_rendererContexts.clear();
    }
}
