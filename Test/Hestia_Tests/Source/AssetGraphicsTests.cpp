/*=============================================================================

 File   : AssetGraphicsTests.cpp
 Desc   : Asset と Graphics の DX12 統合経路を検証する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <d3d12sdklayers.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "API/AssetAPI.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "ECS/ECSSystem.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSProcess/Rendering/StaticRenderSync.h"
#include "ECSProcess/Rendering/WorldBoundsProcess.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/RenderCommand.h"
#include "Job/JobSystem.h"
#include "Profiler/Profiler.h"
#include "Time/TimeSystem.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    const std::filesystem::path SDK_ROOT = HESTIA_SDK_ROOT;
    const auto TEST_ASSETS_ROOT = SDK_ROOT / "Test" / "Hestia_Tests" / "Assets";
    const auto BUILTIN_ASSETS_ROOT = SDK_ROOT / "BuiltinAssets";

    LRESULT CALLBACK HiddenWindowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    /// @brief SwapChain を作るための非表示 Window。クラスの登録と Window の寿命をまとめる
    class HiddenWindow
    {
    public:
        HiddenWindow(const wchar_t* className, int width, int height)
            : m_instance(GetModuleHandleW(nullptr)), m_className(className)
        {
            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.lpfnWndProc = HiddenWindowProcedure;
            windowClass.hInstance = m_instance;
            windowClass.lpszClassName = className;
            if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return;

            m_window = CreateWindowExW(0, className, L"", WS_OVERLAPPEDWINDOW, 0, 0, width, height,
                nullptr, nullptr, m_instance, nullptr);
        }

        ~HiddenWindow()
        {
            if (m_window != nullptr)
                DestroyWindow(m_window);
            UnregisterClassW(m_className, m_instance);
        }

        HiddenWindow(const HiddenWindow&) = delete;
        HiddenWindow& operator=(const HiddenWindow&) = delete;

        HWND Get() const { return m_window; }

    private:
        HINSTANCE m_instance = nullptr;
        const wchar_t* m_className = nullptr;
        HWND m_window = nullptr;
    };

    /// @brief Engine::Initialize と同じ順で Graphics と Asset を用意する
    /// @note WIC を使う Texture の読み込みに要る COM は、EngineTests.cpp のテスト環境がプロセスで1回初期化する
    class AssetGraphicsFixture : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_NE(m_window.Get(), nullptr);
            // Engine::Initialize と同じく、描画のパスが使う JobSystem を Graphics より先に起動する
            m_jobs.Initialize(Hestia::JobSystemConfig{ .workerCount = 2 });
            m_time.Initialize();
            m_graphics.Initialize(m_window.Get(), 1600, 900);
            m_graphics.StartRenderThread();
            m_assets.Initialize(TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT);
            m_assetAPI = Hestia::CreateAssetAPI();
        }

        // Engine::Finalize と同じく、描画を静止させてから Graphics、Asset の順に終了し、最後に JobSystem を止める
        void TearDown() override
        {
            m_graphics.Flush(true);
            m_graphics.StopRenderThread();
            m_graphics.Finalize();
            m_assets.Finalize();
            m_time.Finalize();
            m_jobs.Finalize();
        }

        Hestia::JobSystem m_jobs;
        HiddenWindow m_window{ L"HestiaAssetGraphicsTestWindow", 1600, 900 };
        Hestia::TimeSystem m_time;
        Hestia::GraphicsSystem m_graphics;
        Hestia::AssetSystem m_assets;
        Hestia::AssetAPI m_assetAPI;
    };

    TEST_F(AssetGraphicsFixture, LoadsAndDrawsMeshWithTextureAndFallbackBindings)
    {
        RecordProperty("target", "AssetAPI texture/mesh load, GraphicsSystem submit and fallback draws");

        // Texture はファイル、Mesh は組み込みの仮想項目から読み込む
        const auto& textures = m_assetAPI.GetOperations<Hestia::Texture>();
        const auto textureHandle = textures.Load("Textures/texture_test_2048_rgba.png");
        ASSERT_TRUE(textureHandle.IsValid());
        ASSERT_NE(textures.Get(textureHandle), nullptr);

        const auto& meshes = m_assetAPI.GetOperations<Hestia::Mesh>();
        const auto meshHandle = meshes.Load("Quad");
        const auto* mesh = meshes.Get(meshHandle);
        ASSERT_NE(mesh, nullptr);
        EXPECT_EQ(mesh->boundsCenter, Vector3::Zero());
        EXPECT_EQ(mesh->boundsExtents, (Vector3{ 0.5f, 0.5f, 0.0f }));

        // Sprite の Material を読み込み、各フレームで Texture を切り替える
        auto* material = Hestia::AssetSystem::Get(
            Hestia::AssetSystem::Load<Hestia::Material>("Materials/GraphicsTestSprite.material"));
        ASSERT_NE(material, nullptr);
        const auto baseMap = Hestia::Material::MakePropertyID("_BaseMap");

        Matrix4x4_SIMD planeTransform = Matrix4x4_SIMD::Identity();
        planeTransform.Scale(64.0f, 64.0f, 1.0f);
        planeTransform.Translate(0.0f, 0.0f, 1.0f);

        Vector3 boundsCenter, boundsExtents;
        Hestia::WorldBoundsProcess::TransformBounds(mesh->boundsCenter, mesh->boundsExtents, planeTransform,
            boundsCenter, boundsExtents);
        // MeshRendererProcess と同じく、番号を持ち続けて今フレームの配列の同じ行へ書く
        Hestia::RenderId renderId;
        const auto submit = [&](Hestia::AssetHandle<Hestia::Mesh> handle)
        {
            auto* objects = Hestia::GraphicsSystem::BeginRenderObjects(1);
            ASSERT_NE(objects, nullptr);
            if (!renderId.IsValid())
                renderId.Acquire();
            const auto row = renderId.Get();
            objects->bounds.Set(row, boundsCenter, boundsExtents);
            objects->matrices[row] = planeTransform;
            objects->meshes[row] = handle;
            objects->materials[row].Resize(1)[0] = material->GetHandle();
        };

        // UI は独立した投影で、同じフレームに 3D と混在できる
        ASSERT_TRUE(Hestia::GraphicsSystem::SubmitUI({ .mesh = meshHandle, .material = material, .priority = -1 }));
        submit(meshHandle);
        m_graphics.Render();

        ASSERT_TRUE(material->SetProperty(baseMap, textureHandle));
        submit(meshHandle);
        m_graphics.Render();

        // 解決できない Texture は代替の画像で描く
        Hestia::AssetHandle<Hestia::Texture> missingTexture;
        missingTexture.index = 0xfffffffeu;
        missingTexture.generation = 1;
        ASSERT_TRUE(material->SetProperty(baseMap, missingTexture));
        submit(meshHandle);
        m_graphics.Render();

        // 無効な Mesh の行は描かずに飛ばし、UI は提出を断る
        submit({});
        m_graphics.Render();
        EXPECT_FALSE(Hestia::GraphicsSystem::SubmitUI({}));
    }

    TEST_F(AssetGraphicsFixture, DynamicRowsFollowStateChangesFromTheSameFrame)
    {
        using namespace Hestia;
        RecordProperty("target", "MeshRendererProcess::Run, StaticRenderSync::PreRender, GraphicsSystem render rows");

        ECSSystem ecs;
        ecs.Initialize();
        ECSSystem::SetStaticEntityChangedCallback(nullptr, [](void*, EntityHandle entity)
        {
            StaticRenderSync::MarkDirty(entity);
        });
        const auto mesh = AssetSystem::Load<Mesh>("Quad");
        const auto create = [&]
        {
            const auto entity = ECSSystem::CreateEntity();
            ECSSystem::AddProcess<&MeshRendererProcess::Run>(entity);
            EXPECT_TRUE(MeshRendererProcess::SetMesh(entity, mesh));
            return entity;
        };

        // Engine と同じ順で 1 フレームを進め、描画に渡した配列のうち原点付近に見える行を返す
        const RenderObjects* objects = nullptr;
        std::vector<std::uint32_t> rows;
        const auto runFrame = [&]
        {
            objects = GraphicsSystem::BeginRenderObjects(ECSSystem::CountEntities<MeshRenderer>());
            ECSSystem::Run(ECSProcessPhase::PreRender);
            StaticRenderSync::PreRender();
            objects->bounds.IntersectFrustum(FrustumPlanes::FromViewProjection(Matrix4x4_SIMD::Identity()), rows);
            const auto count = rows.size();
            m_graphics.Render();
            ECSSystem::EndFrame();
            return count;
        };
        // 変更したフレームと、受け渡し枠を 2 周する間の後続フレームで、見える行の数を確かめる
        const auto expectFrames = [&](std::size_t first, std::size_t following, const char* what)
        {
            EXPECT_EQ(runFrame(), first) << what << ": first frame";
            for (std::size_t frame = 1; frame < DX12_FRAME_COUNT * 2; ++frame)
                EXPECT_EQ(runFrame(), following) << what << ": frame " << frame;
        };

        auto entity = create();
        expectFrames(1, 1, "create");
        ASSERT_TRUE(ECSSystem::SetActive(entity, false));
        expectFrames(0, 0, "hide entity");
        ASSERT_TRUE(ECSSystem::SetActive(entity, true));
        expectFrames(1, 1, "show entity");
        ASSERT_TRUE(MeshRendererProcess::SetActive(entity, false));
        expectFrames(0, 0, "hide renderer");
        ASSERT_TRUE(MeshRendererProcess::SetActive(entity, true));
        expectFrames(1, 1, "show renderer");
        ASSERT_TRUE(TransformProcess::SetLocalPosition(entity, { 100, 0, 0 }));
        expectFrames(0, 0, "move out");
        ASSERT_TRUE(TransformProcess::SetLocalPosition(entity, {}));
        expectFrames(1, 1, "move in");

        // Static にしたフレームだけは、Dynamic の行も残る
        ASSERT_TRUE(TransformProcess::SetStatic(entity, true).has_value());
        expectFrames(1, 0, "to static");
        ASSERT_TRUE(TransformProcess::SetStatic(entity, false).has_value());
        expectFrames(1, 1, "to dynamic");

        // 上書き値は両方の枠へ届き、解除すると使われなくなる
        const auto color = Material::MakePropertyID("color");
        const auto expectProperties = [&](std::size_t count)
        {
            for (std::size_t frame = 0; frame < DX12_FRAME_COUNT * 2; ++frame)
            {
                objects = GraphicsSystem::BeginRenderObjects(ECSSystem::CountEntities<MeshRenderer>());
                ECSSystem::Run(ECSProcessPhase::PreRender);
                objects->bounds.IntersectFrustum(FrustumPlanes::FromViewProjection(Matrix4x4_SIMD::Identity()), rows);
                ASSERT_EQ(rows.size(), 1u);
                EXPECT_EQ(objects->materials[rows[0]].hasProperties, count > 0);
                if (count > 0)
                    EXPECT_EQ(objects->properties[rows[0]].size(), count);
                m_graphics.Render();
            }
        };
        ASSERT_TRUE(MeshRendererProcess::SetInstanceProperty(entity, color, Color::Red()));
        expectProperties(1);
        ASSERT_TRUE(MeshRendererProcess::RemoveInstanceProperty(entity, color));
        expectProperties(0);

        // 破棄を予約したフレームから消え、同じフレームに作った物だけが見える
        ECSSystem::DestroyEntity(entity);
        entity = create();
        expectFrames(1, 1, "replace");
        ECSSystem::DestroyEntity(entity);
        expectFrames(0, 0, "destroy");
        entity = create();
        expectFrames(1, 1, "reuse row");

        ECSSystem::SetStaticEntityChangedCallback(nullptr, nullptr);
        ecs.Finalize();
        StaticRenderSync::MarkWorldReset();
    }

    TEST(RenderCommandOrderTests, ResolvesResourcesBeforeMaterialsAndPreservesPresentationOrder)
    {
        using namespace Hestia;

        std::vector<std::unique_ptr<IRenderCommand>> commands;
        commands.push_back(std::make_unique<ResizeBackBufferCommand>(640, 480));
        const auto* firstResize = commands.back().get();
        commands.push_back(std::make_unique<SyncMaterialCommand>(MaterialSyncData{}));
        commands.push_back(std::make_unique<ResizeBackBufferCommand>(800, 600));
        commands.push_back(std::make_unique<UploadMeshCommand>(AssetHandle<Mesh>{}, nullptr));

        // 転送、Material の同期、表示の順に並べ、同じ順位では要求順を保つ
        std::ranges::stable_sort(commands, {}, &IRenderCommand::GetOrder);
        EXPECT_EQ(commands[0]->GetOrder(), RenderCommandOrder::ResourceUpload);
        EXPECT_EQ(commands[1]->GetOrder(), RenderCommandOrder::MaterialSync);
        EXPECT_EQ(commands[2].get(), firstResize);
        EXPECT_EQ(commands[3]->GetOrder(), RenderCommandOrder::Presentation);
    }

    class DX12GpuTimestampSmokeTests : public testing::Test
    {
    protected:
        // Engine::Initialize と同じく、Profiler の直後に描画のパスが使う JobSystem を起動する
        void SetUp() override
        {
            Hestia::Profiler::Initialize();
            m_jobs.Initialize(Hestia::JobSystemConfig{ .workerCount = 2 });
        }

        void TearDown() override
        {
            m_jobs.Finalize();
            Hestia::Profiler::Shutdown();
        }

        Hestia::JobSystem m_jobs;

        void DrawFrames(bool forceWarp)
        {
            HiddenWindow window(L"HestiaDX12BackendTestWindow", 1600, 900);
            ASSERT_NE(window.Get(), nullptr);

            // 対象 Device を作る前に Debug Layer を有効にする
            ComPtr<ID3D12Debug> debug;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debug.GetAddressOf()))))
                debug->EnableDebugLayer();

            Hestia::RenderTarget target(320, 180);
            auto backend = std::make_unique<Hestia::DX12Backend>();
            backend->SetGameTarget(&target);
            backend->ForceWarpAdapterForTest(forceWarp);
            backend->Initialize(window.Get(), 320, 180);
            UINT64 frequency = 0;
            const bool supported = SUCCEEDED(backend->GetCommandQueue()->GetTimestampFrequency(&frequency))
                && frequency != 0;
            RecordProperty("timestamp_frequency", std::to_string(frequency));

            // 使われたアダプタが指定どおりかを確かめる
            ComPtr<IDXGIFactory7> factory;
            ASSERT_TRUE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))));
            ComPtr<IDXGIAdapter4> adapter;
            ASSERT_TRUE(SUCCEEDED(factory->EnumAdapterByLuid(backend->GetDevice()->GetAdapterLuid(),
                IID_PPV_ARGS(adapter.GetAddressOf()))));
            DXGI_ADAPTER_DESC3 desc{};
            ASSERT_TRUE(SUCCEEDED(adapter->GetDesc3(&desc)));
            if (!forceWarp && (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE))
                GTEST_SKIP() << "Hardware D3D12 adapter unavailable";
            if (forceWarp)
                EXPECT_NE(desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE, 0u);

            ComPtr<ID3D12InfoQueue> messages;
            const bool hasDebugLayer = SUCCEEDED(backend->GetDevice()->QueryInterface(IID_PPV_ARGS(messages.GetAddressOf())));
            RecordProperty("debug_layer", hasDebugLayer ? "available" : "unavailable");
            if (hasDebugLayer)
                messages->ClearStoredMessages();

            // FrameContext が再利用されるまで実フレームを送り、最初の Readback を待つ
            Hestia::RenderFramePacket packet;
            packet.profileMode = Hestia::ProfileRecordMode::FullHistory;
            packet.cameras.push_back({ .target = &target, .targetWidth = 320, .targetHeight = 180 });
            for (std::uint64_t id = 1; id <= Hestia::DX12_FRAME_COUNT + 1; ++id)
            {
                packet.frameNumber = id;
                Hestia::Profiler::BeginMainFrame(id);
                Hestia::Profiler::EndMainFrame();
                Hestia::Profiler::BeginRenderFrame(id);
                backend->RenderFrame(packet, 0);
                Hestia::Profiler::EndRenderFrame();
            }
            backend->WaitForGPU();
            {
                const Hestia::Profiler::ReadHistory history;
                const auto* first = history.Find(1);
                ASSERT_NE(first, nullptr);
                EXPECT_EQ(first->HasGpu(), supported);
                EXPECT_TRUE(first->Has(Hestia::FrameValidFlags::Memory));
                EXPECT_GE(first->memory.renderTargetCount, 1u);
                EXPECT_GT(first->memory.ramWorkingSetBytes, 0u);
                if (first->HasGpu())
                {
                    EXPECT_GE(first->gpu.totalMs, 0.0f);
                    EXPECT_FALSE(first->gpu.scopes.empty());
                }
            }

            // Timestamp の記録・解決・回収で Debug Layer の診断が出ていないことを確かめる
            if (!hasDebugLayer)
                return;
            for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i)
            {
                SIZE_T size = 0;
                ASSERT_TRUE(SUCCEEDED(messages->GetMessage(i, nullptr, &size)));
                std::vector<std::byte> storage(size);
                auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                ASSERT_TRUE(SUCCEEDED(messages->GetMessage(i, message, &size)));
                EXPECT_GT(message->Severity, D3D12_MESSAGE_SEVERITY_WARNING) << message->pDescription;
            }
        }
    };

    TEST_F(DX12GpuTimestampSmokeTests, RecordsOnHardware)
    {
        DrawFrames(false);
    }

    TEST_F(DX12GpuTimestampSmokeTests, RecordsOnWarp)
    {
        DrawFrames(true);
    }
}
