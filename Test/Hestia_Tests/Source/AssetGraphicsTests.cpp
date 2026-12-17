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
        mesh.m_positions = {
            { { -0.5f,  0.5f, 0.0f } },
            { {  0.5f,  0.5f, 0.0f } },
            { { -0.5f, -0.5f, 0.0f } },
            { {  0.5f, -0.5f, 0.0f } },
        };
        mesh.m_indices = { 0, 1, 2, 2, 1, 3 };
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

    class TimeSystemGuard
    {
    public:
        explicit TimeSystemGuard(Hestia::TimeSystem& time)
            : m_time(time)
        {
            m_time.Initialize();
            m_active = true;
        }

        ~TimeSystemGuard()
        {
            Finalize();
        }

        void Finalize()
        {
            if (!m_active)
                return;

            m_time.Finalize();
            m_active = false;
        }

    private:
        Hestia::TimeSystem& m_time;
        bool m_active = false;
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
        EXPECT_EQ(mesh->m_boundsCenter, Vector3::Zero());
        EXPECT_EQ(mesh->m_boundsExtents, (Vector3{ 0.5f, 0.5f, 0.0f }));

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
        ASSERT_TRUE(Hestia::GraphicsSystem::SubmitUI({ .m_mesh = meshHandle, .m_material = material, .m_priority = -1 }));
        ASSERT_TRUE(submit());
        m_graphics.Render();

        ASSERT_TRUE(material->SetTexture("_BaseMap", textureHandle));
        ASSERT_TRUE(submit());
        m_graphics.Render();

        Hestia::AssetHandle<Hestia::Texture> missingTexture;
        missingTexture.m_index = 0xfffffffeu;
        missingTexture.m_generation = 1;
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

    TEST(DX12BackendIntegration, DrawsForwardSubMeshWithDefaultNormalTangentStream)
    {
        BackendTestEnvironment environment;
        ASSERT_TRUE(environment.IsValid());
        Hestia::TimeSystem time;
        TimeSystemGuard timeGuard(time);
        auto backend = std::make_unique<Hestia::DX12Backend>();
        ASSERT_TRUE(backend->Initialize(environment.GetWindow(), 1600, 900));

        // NORMAL だけを要求する Pass をコンパイルし、Material を通常の Asset として登録
        Hestia::GraphicsSystem graphics;
        Hestia::AssetSystem assets;
        ASSERT_TRUE(assets.Initialize(&graphics, TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT));
        Hestia::ParsedMaterialShader parsed;
        std::string error;
        ASSERT_TRUE(Hestia::ParseMaterialShader(R"(
MaterialShader "Test/ForwardSubMesh"
{
    RenderType = Forward;
    Cull = None;
    Properties
    {
        _Tint ("Tint", Color) = (1, 1, 1, 1)
        _BaseMap ("Base Map", 2D) = "white"
    }
    Pass "Forward"
    {
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma pixel PSMain
        SamplerState TestSampler : register(s0);
        float4 VSMain(float3 position : POSITION, float3 normal : NORMAL) : SV_Position
        {
            // 既定の normal.z = -1 なら可視。0 の場合は遠クリップ面の外になる
            return float4(position.xy, normal.z + 1.5f, 1);
        }
        float4 PSMain() : SV_Target0
        {
            return _Tint * _BaseMap.SampleLevel(TestSampler, float2(0, 0), 0);
        }
        HLSL_END
    }
}
)", parsed, error)) << error;
        Hestia::DXMaterialShaderCompiler::Result compiled;
        ASSERT_TRUE(Hestia::DXMaterialShaderCompiler::Compile(
            std::filesystem::absolute("ForwardSubMesh.matsh"), parsed, compiled, error)) << error;
        auto shader = Hestia::MaterialShader::Create(std::move(parsed.m_name),
            std::move(compiled.m_properties), compiled.m_constantBufferSize, std::move(compiled.m_passes),
            std::move(compiled.m_instanceLayout), compiled.m_usesInstances);
        ASSERT_NE(shader, nullptr);
        const auto shaderHandle = Hestia::AssetSystem::Register("TestForwardShader", shader.release());
        ASSERT_TRUE(shaderHandle.IsValid());
        auto material = std::make_unique<Hestia::Material>();
        material->SetShader(Hestia::AssetSystem::Get(shaderHandle));
        const auto materialHandle = Hestia::AssetSystem::Register("TestForwardMaterial", material.release());
        const auto* registeredMaterial = Hestia::AssetSystem::Get(materialHandle);
        ASSERT_NE(registeredMaterial, nullptr);

        // Slot 0 は代替Materialで描画し、Slot 1 は既定法線で描画する
        auto mesh = MakePlane();
        mesh.m_handle = { 0, 1 };
        mesh.m_indices = { 0, 0, 0, 2, 1, 3 }; // Slot 0 の範囲を描いてもピクセルは出ない
        mesh.m_subMeshes = { { 0, 3, 0 }, { 3, 3, 1 } };
        mesh.ComputeBounds();
        ASSERT_TRUE(backend->UploadMesh(mesh.m_handle, mesh));
        Hestia::RenderFramePacket draws;
        draws.m_dynamicMaterials = { nullptr, registeredMaterial };
        draws.m_dynamicSubmissions.push_back({ .m_mesh = mesh.m_handle, .m_materialCount = 2 });

        // 画面外の Dynamic は GPU へ渡さず、AABB の一部が入る Static は残す
        draws.m_dynamicSubmissions.push_back({ .m_worldMatrix = Matrix4x4_SIMD::Translation(-2, 0, 0),
            .m_mesh = mesh.m_handle, .m_materialCount = 2 });
        backend->SyncMaterial(Hestia::DX12Resources::BuildMaterialSyncData(*registeredMaterial));
        backend->UpsertStatic({ .m_entity = { 5, 1 }, .m_worldMatrix = Matrix4x4_SIMD::Translation(1.25f, 0, 0),
            .m_mesh = mesh.m_handle, .m_materials = { registeredMaterial, registeredMaterial } });

        // 同じバッチにカスタム値の既定・上書きを並べ、64バイトの描画とも同じビューで記録する
        Hestia::ParsedMaterialShader customParsed;
        ASSERT_TRUE(Hestia::ParseMaterialShader(R"(
MaterialShader "Test/CustomBatch"
{
    RenderType = Forward;
    Cull = None;
    ZTest = Off;
    [InstancedStruct] struct Instance { float depth = 0.5; };
    Pass "Forward"
    {
        HLSL_BEGIN
        #pragma vertex Vertex
        #pragma pixel Pixel
        float4 Vertex(float3 position : POSITION) : SV_Position
        {
            return float4(position.xy, Instances[__hestia_instanceID].depth, 1);
        }
        float4 Pixel() : SV_Target0 { return float4(1, 1, 1, 1); }
        HLSL_END
    }
})", customParsed, error)) << error;
        Hestia::DXMaterialShaderCompiler::Result customCompiled;
        ASSERT_TRUE(Hestia::DXMaterialShaderCompiler::Compile(std::filesystem::absolute("CustomBatch.matsh"),
            customParsed, customCompiled, error)) << error;
        const auto customShader = Hestia::MaterialShader::Create(std::move(customParsed.m_name),
            std::move(customCompiled.m_properties), customCompiled.m_constantBufferSize, std::move(customCompiled.m_passes),
            std::move(customCompiled.m_instanceLayout), customCompiled.m_usesInstances);
        ASSERT_NE(customShader, nullptr);
        Hestia::Material customMaterial;
        customMaterial.SetShader(customShader.get());
        draws.m_dynamicMaterials.insert(draws.m_dynamicMaterials.end(), { nullptr, &customMaterial });
        draws.m_dynamicOverrides.push_back({ Hestia::Material::MakePropertyID("depth"), 2.0f });
        draws.m_dynamicSubmissions.push_back({ .m_mesh = mesh.m_handle, .m_materialOffset = 2, .m_materialCount = 2 });
        draws.m_dynamicSubmissions.push_back({
            .m_mesh = mesh.m_handle, .m_materialOffset = 2, .m_materialCount = 2, .m_overrideCount = 1 });

        // GPU の統計を読み戻し、PSO の作成だけでなく実際の描画を確認
        auto* device = backend->GetDevice();
        const D3D12_QUERY_HEAP_DESC queryDesc{ D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 1, 0 };
        ComPtr<ID3D12QueryHeap> query;
        ASSERT_TRUE(SUCCEEDED(device->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(query.GetAddressOf()))));
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> readback;
        ASSERT_TRUE(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(readback.GetAddressOf()))));

        ASSERT_TRUE(backend->BeginDraw(draws, Hestia::CameraConstants{}));
        auto* commandList = backend->GetCommandList();
        commandList->BeginQuery(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
        backend->Draw();
        commandList->EndQuery(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
        commandList->ResolveQueryData(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 1, readback.Get(), 0);
        backend->EndDraw();
        backend->Finalize();

        const D3D12_RANGE readRange{ 0, sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS) };
        void* data = nullptr;
        ASSERT_TRUE(SUCCEEDED(readback->Map(0, &readRange, &data)));
        const auto& statistics = *static_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(data);
        EXPECT_EQ(statistics.IAPrimitives, 8u); // 可視な通常2件とカスタム2件がそれぞれ2三角形
        EXPECT_GT(statistics.PSInvocations, 0u);
        const D3D12_RANGE writtenRange{ 0, 0 };
        readback->Unmap(0, &writtenRange);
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
            packet.m_profileMode = Hestia::ProfileRecordMode::FullHistory;
            packet.m_cameras.emplace_back(&target, Hestia::CameraConstants{}, Hestia::CameraClearMode::ClearColor);
            for (std::uint64_t id = 1; id <= Hestia::DX12_FRAME_COUNT + 1; ++id)
            {
                packet.m_frameNumber = id;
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
                EXPECT_GE(first->m_memory.m_renderTargetCount, 1u);
                EXPECT_GT(first->m_memory.m_ramWorkingSetBytes, 0u);
                if (first->HasGpu())
                {
                    EXPECT_GE(first->m_gpu.m_totalMs, 0.0f);
                    EXPECT_FALSE(first->m_gpu.m_scopes.empty());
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

    TEST(DX12BackendIntegration, DrawsFallbackBindingsGrowsStreamsAndReportsNoDeviceErrors)
    {
        RecordProperty("target", "DX12Backend upload, fallback texture binding, stream growth and debug-layer diagnostics");

        BackendTestEnvironment environment;
        ASSERT_TRUE(environment.IsValid());

        Hestia::TimeSystem time;
        TimeSystemGuard timeGuard(time);

        auto backend = std::make_unique<Hestia::DX12Backend>();
        ASSERT_TRUE(backend->Initialize(environment.GetWindow(), 1600, 900));

        ComPtr<ID3D12Device> device;
        device = backend->GetDevice();
        ComPtr<ID3D12InfoQueue> infoQueue;
        const bool hasInfoQueue = device && SUCCEEDED(device.As(&infoQueue));
        RecordProperty("debug_layer", hasInfoQueue ? "available" : "unavailable");

        const Hestia::AssetHandle<Hestia::Mesh> smallMeshHandle{ 0, 1 };
        Hestia::Mesh smallMesh;
        smallMesh.m_handle = smallMeshHandle;
        smallMesh.m_positions = {
            { { -0.5f,  0.5f, 0.0f } },
            { {  0.5f,  0.5f, 0.0f } },
            { { -0.5f, -0.5f, 0.0f } },
            { {  0.5f, -0.5f, 0.0f } },
        };
        smallMesh.m_indices = { 0, 1, 2, 2, 1, 3 };
        Hestia::Mesh invalidMesh;
        invalidMesh.m_handle = smallMeshHandle;
        EXPECT_FALSE(backend->UploadMesh(smallMeshHandle, invalidMesh));
        ASSERT_TRUE(backend->UploadMesh(smallMeshHandle, smallMesh));

        const Hestia::AssetHandle<Hestia::Texture> textureHandle{ 0, 1 };
        const Hestia::TextureDesc textureDesc{ 1, 1, 1, Hestia::TextureFormat::RGBA8Unorm };
        const std::array<uint8_t, 4> pixel = { 255, 255, 255, 255 };
        ASSERT_TRUE(backend->UploadTexture(textureHandle, textureDesc, pixel.data(), pixel.size(), pixel.size()));
        EXPECT_FALSE(backend->UploadTexture({}, textureDesc, pixel.data(), pixel.size(), pixel.size()));

        // 提出で使う Material を解決し、Texture は Backend に直接登録した Handle を設定する。
        Hestia::GraphicsSystem graphics;
        Hestia::AssetSystem assets;
        ASSERT_TRUE(assets.Initialize(&graphics, TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT));
        auto* shader = Hestia::AssetSystem::Get(
            Hestia::AssetSystem::Load<Hestia::MaterialShader>("Shaders/MatShaders/Sprite.matsh"));
        ASSERT_NE(shader, nullptr);
        auto materialAsset = std::make_unique<Hestia::Material>();
        materialAsset->SetShader(shader);
        const auto materialHandle = Hestia::AssetSystem::Register("BackendTestSprite", materialAsset.release());
        auto* material = Hestia::AssetSystem::Get(materialHandle);
        ASSERT_NE(material, nullptr);

        const auto draw = [&](const Hestia::Mesh& mesh)
        {
            Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
            worldMatrix.Scale(64.0f, 64.0f, 1.0f);
            worldMatrix.Translate(0.0f, 0.0f, 1.0f);

            Hestia::RenderFramePacket renderData;
            renderData.m_dynamicMaterials = { material };
            renderData.m_dynamicSubmissions.push_back({
                .m_worldMatrix = worldMatrix, .m_mesh = mesh.m_handle, .m_materialCount = 1 });

            if (!backend->BeginDraw(renderData, Hestia::CameraConstants{}))
                return false;

            backend->Draw();
            backend->EndDraw();
            return true;
        };

        ASSERT_TRUE(draw(smallMesh));

        ASSERT_TRUE(material->SetTexture("_BaseMap", textureHandle));
        ASSERT_TRUE(draw(smallMesh));

        ASSERT_TRUE(material->SetTexture("_BaseMap", {}));
        ASSERT_TRUE(draw(smallMesh));

        auto staleTextureHandle = textureHandle;
        ++staleTextureHandle.m_generation;
        ASSERT_TRUE(material->SetTexture("_BaseMap", staleTextureHandle));
        ASSERT_TRUE(draw(smallMesh));

        auto missingTextureHandle = textureHandle;
        missingTextureHandle.m_index = 1;
        ASSERT_TRUE(material->SetTexture("_BaseMap", missingTextureHandle));
        ASSERT_TRUE(draw(smallMesh));

        Hestia::AssetHandle<Hestia::Mesh> largeMeshHandle{ 1, 1 };
        Hestia::Mesh largeMesh;
        largeMesh.m_handle = largeMeshHandle;
        largeMesh.m_positions.resize(256);
        largeMesh.m_indices = { 0, 1, 2 };
        ASSERT_TRUE(backend->UploadMesh(largeMeshHandle, largeMesh));
        ASSERT_TRUE(material->SetTexture("_BaseMap", {}));
        ASSERT_TRUE(draw(largeMesh));

        backend->Finalize();
        backend.reset();
        timeGuard.Finalize();

        if (hasInfoQueue)
        {
            std::vector<std::string> errors;
            const UINT64 messageCount = infoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
            for (UINT64 index = 0; index < messageCount; ++index)
            {
                SIZE_T messageSize = 0;
                if (FAILED(infoQueue->GetMessage(index, nullptr, &messageSize)))
                    continue;

                std::vector<uint8_t> storage(messageSize);
                auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                if (FAILED(infoQueue->GetMessage(index, message, &messageSize)))
                    continue;
                if (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                    message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)
                    errors.emplace_back(message->pDescription);
            }

            EXPECT_TRUE(errors.empty()) << (errors.empty() ? std::string{} : errors.front());
        }

    }
}
