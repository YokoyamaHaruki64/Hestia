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
#include <filesystem>
#include <memory>
#include <d3d12sdklayers.h>
#include <objbase.h>
#include <string>
#include <vector>

#include "API/AssetAPI.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShaderParser.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/DXMaterialShaderCompiler.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/RenderCommand.h"
#include "Profiler/Profiler.h"
#include "Time/TimeSystem.h"

namespace
{
    const std::filesystem::path SDK_ROOT = HESTIA_SDK_ROOT;
    const auto TEST_ASSETS_ROOT = SDK_ROOT / "Test" / "Hestia_Tests" / "Assets";
    const auto BUILTIN_ASSETS_ROOT = SDK_ROOT / "BuiltinAssets";

    Hestia::Mesh MakePlane()
    {
        Hestia::Mesh mesh;
        mesh.positions = {
            { { -0.5f,  0.5f, 0.0f } },
            { {  0.5f,  0.5f, 0.0f } },
            { { -0.5f, -0.5f, 0.0f } },
            { {  0.5f, -0.5f, 0.0f } },
        };
        mesh.indices = { 0, 1, 2, 2, 1, 3 };
        return mesh;
    }

    LRESULT CALLBACK HiddenWindowProcedure(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    class BackendTestEnvironment
    {
    public:
        BackendTestEnvironment()
            : m_originalWorkingDirectory(std::filesystem::current_path()),
              m_instance(GetModuleHandleW(nullptr))
        {
            std::filesystem::current_path(SDK_ROOT / "Engine");

            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.lpfnWndProc = HiddenWindowProcedure;
            windowClass.hInstance = m_instance;
            windowClass.lpszClassName = L"HestiaDX12BackendTestWindow";
            m_registeredClass = RegisterClassExW(&windowClass) != 0;
            if (!m_registeredClass && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return;

            m_window = CreateWindowExW(
                0,
                windowClass.lpszClassName,
                L"",
                WS_OVERLAPPEDWINDOW,
                0,
                0,
                1600,
                900,
                nullptr,
                nullptr,
                m_instance,
                nullptr);
        }

        ~BackendTestEnvironment()
        {
            if (m_window != nullptr)
                DestroyWindow(m_window);
            if (m_registeredClass)
                UnregisterClassW(L"HestiaDX12BackendTestWindow", m_instance);
            std::filesystem::current_path(m_originalWorkingDirectory);
        }

        bool IsValid() const
        {
            return m_window != nullptr;
        }

        HWND GetWindow() const
        {
            return m_window;
        }

    private:
        std::filesystem::path m_originalWorkingDirectory;
        HINSTANCE m_instance = nullptr;
        HWND m_window = nullptr;
        bool m_registeredClass = false;
    };

    class AssetGraphicsFixture : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            m_comInitialized = SUCCEEDED(comResult);
            ASSERT_TRUE(m_comInitialized || comResult == RPC_E_CHANGED_MODE);

            m_originalWorkingDirectory = std::filesystem::current_path();
            std::filesystem::current_path(SDK_ROOT / "Engine");
            m_time.Initialize();
            m_timeInitialized = true;

            m_instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.lpfnWndProc = HiddenWindowProcedure;
            windowClass.hInstance = m_instance;
            windowClass.lpszClassName = L"HestiaAssetGraphicsTestWindow";
            if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                FAIL() << "Failed to register hidden test window class";

            m_window = CreateWindowExW(
                0,
                windowClass.lpszClassName,
                L"",
                WS_OVERLAPPEDWINDOW,
                0,
                0,
                1600,
                900,
                nullptr,
                nullptr,
                m_instance,
                nullptr);
            ASSERT_NE(m_window, nullptr);

            ASSERT_TRUE(m_graphics.Initialize(m_window, 1600, 900));
            m_graphicsInitialized = true;

            ASSERT_TRUE(m_assets.Initialize(&m_graphics, TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT));
            m_assetsInitialized = true;
            m_assetAPI.Initialize(&m_assets);
            m_assetAPIInitialized = true;
        }

        void TearDown() override
        {
            if (m_assetAPIInitialized)
                m_assetAPI.Finalize();
            if (m_assetsInitialized)
                m_assets.Finalize();
            if (m_graphicsInitialized)
                m_graphics.Finalize();
            if (m_timeInitialized)
                m_time.Finalize();
            if (m_window != nullptr)
                DestroyWindow(m_window);
            if (m_instance != nullptr)
                UnregisterClassW(L"HestiaAssetGraphicsTestWindow", m_instance);
            if (!m_originalWorkingDirectory.empty())
                std::filesystem::current_path(m_originalWorkingDirectory);
            if (m_comInitialized)
                CoUninitialize();
        }

        Hestia::GraphicsSystem m_graphics;
        Hestia::AssetSystem m_assets;
        Hestia::AssetAPI m_assetAPI;
        Hestia::TimeSystem m_time;
        std::filesystem::path m_originalWorkingDirectory;
        HINSTANCE m_instance = nullptr;
        HWND m_window = nullptr;
        bool m_graphicsInitialized = false;
        bool m_assetsInitialized = false;
        bool m_assetAPIInitialized = false;
        bool m_timeInitialized = false;
        bool m_comInitialized = false;
    };

    TEST_F(AssetGraphicsFixture, LoadsAndDrawsMeshWithTextureAndFallbackBindings)
    {
        RecordProperty("target", "AssetAPI texture load, mesh registration, GraphicsSystem submit and fallback draws");

        const auto& textures = m_assetAPI.GetOperations<Hestia::Texture>();
        const auto textureHandle = textures.Load("Textures/texture_test_2048_rgba.png");
        ASSERT_TRUE(textureHandle.IsValid());
        ASSERT_NE(textures.Get(textureHandle), nullptr);

        auto plane = std::make_unique<Hestia::Mesh>(MakePlane());
        const auto& meshes = m_assetAPI.GetOperations<Hestia::Mesh>();
        const auto meshHandle = meshes.Register("GraphicsTestPlane", plane.release());
        const auto* mesh = meshes.Get(meshHandle);
        ASSERT_NE(mesh, nullptr);
        EXPECT_EQ(mesh->boundsCenter, Vector3::Zero());
        EXPECT_EQ(mesh->boundsExtents, (Vector3{ 0.5f, 0.5f, 0.0f }));

        // 実行時に Sprite をロードし、各フレームで同じ Material の Texture を切り替える。
        auto* shader = Hestia::AssetSystem::Get(
            Hestia::AssetSystem::Load<Hestia::MaterialShader>("Shaders/MatShaders/Sprite.matsh"));
        ASSERT_NE(shader, nullptr);
        auto materialAsset = std::make_unique<Hestia::Material>();
        materialAsset->SetShader(shader);
        const auto materialHandle = Hestia::AssetSystem::Register("GraphicsTestSprite", materialAsset.release());
        auto* material = Hestia::AssetSystem::Get(materialHandle);
        ASSERT_NE(material, nullptr);

        Matrix4x4_SIMD planeTransform = Matrix4x4_SIMD::Identity();
        planeTransform.Scale(64.0f, 64.0f, 1.0f);
        planeTransform.Translate(0.0f, 0.0f, 1.0f);

        const std::array<const Hestia::Material*, 1> materials{ material };
        const auto submit = [&]
        {
            return Hestia::GraphicsSystem::SubmitDynamic(planeTransform, meshHandle, materials);
        };

        // UI は独立した投影で、同じフレームに 3D と混在できる
        ASSERT_TRUE(Hestia::GraphicsSystem::SubmitUI({ .mesh = meshHandle, .material = material, .priority = -1 }));
        ASSERT_TRUE(submit());
        m_graphics.Render();

        ASSERT_TRUE(material->SetTexture("_BaseMap", textureHandle));
        ASSERT_TRUE(submit());
        m_graphics.Render();

        Hestia::AssetHandle<Hestia::Texture> missingTexture;
        missingTexture.index = 0xfffffffeu;
        missingTexture.generation = 1;
        ASSERT_TRUE(material->SetTexture("_BaseMap", missingTexture));
        ASSERT_TRUE(submit());
        m_graphics.Render();

        EXPECT_FALSE(Hestia::GraphicsSystem::SubmitDynamic(planeTransform, {}, materials));
        EXPECT_FALSE(Hestia::GraphicsSystem::SubmitUI({}));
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

        std::ranges::stable_sort(commands, {}, &IRenderCommand::GetOrder);
        EXPECT_EQ(commands[0]->GetOrder(), RenderCommandOrder::ResourceUpload);
        EXPECT_EQ(commands[1]->GetOrder(), RenderCommandOrder::MaterialSync);
        EXPECT_EQ(commands[2].get(), firstResize);
        EXPECT_EQ(commands[3]->GetOrder(), RenderCommandOrder::Presentation);
    }

    class DX12GpuTimestampSmokeTests : public testing::Test
    {
    protected:
        void SetUp() override { Hestia::Profiler::Initialize(); }
        void TearDown() override { Hestia::Profiler::Shutdown(); }

        void DrawFrames(bool forceWarp, bool enableTimestamps)
        {
            BackendTestEnvironment environment;
            ASSERT_TRUE(environment.IsValid());

            // 対象Deviceを作る前にDebug Layerを有効にする
            ComPtr<ID3D12Debug> debug;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debug.GetAddressOf()))))
                debug->EnableDebugLayer();

            Hestia::RenderTarget target(320, 180);
            auto backend = std::make_unique<Hestia::DX12Backend>();
            backend->SetGameTarget(&target);
            backend->ConfigureTimestampSmokeTest(forceWarp, enableTimestamps);
            ASSERT_TRUE(backend->Initialize(environment.GetWindow(), 320, 180));
            UINT64 frequency = 0;
            const bool supported = SUCCEEDED(backend->GetCommandQueue()->GetTimestampFrequency(&frequency))
                && frequency != 0;
            RecordProperty("timestamp_frequency", std::to_string(frequency));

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

            // FrameContextが再利用されるまで実フレームを送り、最初のReadbackを待つ
            Hestia::RenderFramePacket packet;
            packet.profileMode = Hestia::ProfileRecordMode::FullHistory;
            packet.cameras.emplace_back(&target, Hestia::CameraConstants{}, Hestia::CameraClearMode::ClearColor);
            for (std::uint64_t id = 1; id <= Hestia::DX12_FRAME_COUNT + 1; ++id)
            {
                packet.frameNumber = id;
                Hestia::Profiler::BeginMainFrame(id);
                Hestia::Profiler::EndMainFrame();
                Hestia::Profiler::BeginRenderFrame(id);
                backend->RenderFrame(packet, 0);
                Hestia::Profiler::EndRenderFrame();
            }
            ASSERT_TRUE(backend->WaitForGPU());
            {
                const Hestia::Profiler::ReadHistory history;
                const auto* first = history.Find(1);
                ASSERT_NE(first, nullptr);
                EXPECT_EQ(first->HasGpu(), enableTimestamps && supported);
                EXPECT_TRUE(first->Has(Hestia::FrameValidFlags::Memory));
                EXPECT_GE(first->memory.renderTargetCount, 1u);
                EXPECT_GT(first->memory.ramWorkingSetBytes, 0u);
                if (first->HasGpu())
                {
                    EXPECT_GE(first->gpu.totalMs, 0.0f);
                    EXPECT_FALSE(first->gpu.scopes.empty());
                }
            }

            // Timestampの記録・解決・回収でDebug Layer診断が出ていないことを検証する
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
        DrawFrames(false, true);
    }

    TEST_F(DX12GpuTimestampSmokeTests, RecordsOnWarp)
    {
        DrawFrames(true, true);
    }

    TEST_F(DX12GpuTimestampSmokeTests, DrawsWithZeroTimestampFrequency)
    {
        DrawFrames(true, false);
    }
}
