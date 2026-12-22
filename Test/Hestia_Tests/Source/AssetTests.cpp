/*=============================================================================

 File   : AssetTests.cpp
 Desc   : Asset の索引・読み込み・保存・所有権と、Prefab・Scene の保存と展開を検証する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <d3d12shader.h>
#include <dxcapi.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <wrl/client.h>

#include "Asset/AssetDB.h"
#include "Asset/AssetMetadata.h"
#include "Asset/AssetStorage.h"
#include "Asset/AssetSystem.h"
#include "Asset/AssetTraits.h"
#include "Asset/MaterialShaderParser.h"
#include "Asset/ModelImporter.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Rendering/MeshRenderer.h"
#include "ECSComponents/Rendering/WorldBounds.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "Editor/Command/AssetBrowserCommands.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/MaterialCommands.h"
#include "Graphics/DXMaterialShaderCompiler.h"
#include "Graphics/GraphicsSystem.h"
#include "Job/JobSystem.h"
#include "Log/LogSystem.h"
#include "Serialize/EntitySnapshot.h"
#include "Serialize/EntityYamlReader.h"
#include "Time/TimeSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    const std::filesystem::path SDK_ROOT = HESTIA_SDK_ROOT;
    const auto TEST_ASSETS_ROOT = SDK_ROOT / "Test" / "Hestia_Tests" / "Assets";
    const auto BUILTIN_ASSETS_ROOT = SDK_ROOT / "BuiltinAssets";

    void WriteAssetFile(const std::filesystem::path& path, std::string_view source)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << source;
        file.close();
        ASSERT_TRUE(file.good());
    }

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

    /// @brief Mesh の読み込み（GPU 転送の依頼）に要る Graphics を、Engine::Initialize と同じ順で Asset・ECS と用意する
    /// @note Asset ルートはテストごとの一時フォルダー。SDK の組み込み Asset も索引に含める
    class MeshAssetFixture : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_NE(m_window.Get(), nullptr);
            const auto suffix = Hestia::AssetMetadata::FormatGuid(Hestia::AssetMetadata::GenerateGuid());
            m_directory = std::filesystem::temp_directory_path() / ("HestiaMeshAsset-" + suffix);
            ASSERT_TRUE(std::filesystem::create_directories(m_directory));

            // Engine::Initialize と同じく、描画のパスが使う JobSystem を Graphics より先に起動する
            m_jobs.Initialize(Hestia::JobSystemConfig{ .workerCount = 2 });
            m_time.Initialize();
            StartGraphicsAndAssets();
            m_ecs.Initialize();
        }

        // Engine::Finalize と同じく、描画を静止させてから ECS、Graphics、Asset の順に終了し、最後に JobSystem を止める
        void TearDown() override
        {
            m_graphics.Flush(true);
            m_ecs.Finalize();
            StopGraphicsAndAssets();
            m_time.Finalize();
            m_jobs.Finalize();
            std::filesystem::remove_all(m_directory);
        }

        /// @brief 保存したファイルをキャッシュなしで読み直すため、Graphics と Asset を作り直す
        /// @pre Scene の Entity を消し、Mesh と Material を借用する Component が残っていない
        void RestartAssets()
        {
            m_graphics.Flush(true);
            StopGraphicsAndAssets();
            StartGraphicsAndAssets();
        }

        std::filesystem::path m_directory;
        Hestia::JobSystem m_jobs;
        HiddenWindow m_window{ L"HestiaAssetTestWindow", 640, 360 };
        Hestia::TimeSystem m_time;
        Hestia::GraphicsSystem m_graphics;
        Hestia::AssetSystem m_assets;
        Hestia::ECSSystem m_ecs;

    private:
        void StartGraphicsAndAssets()
        {
            m_graphics.Initialize(m_window.Get(), 640, 360);
            m_graphics.StartRenderThread();
            m_assets.Initialize(m_directory, BUILTIN_ASSETS_ROOT);
        }

        // 転送待ちのコマンドは CPU Mesh を借用するため、Graphics を終了してから Asset を破棄する
        void StopGraphicsAndAssets()
        {
            m_graphics.StopRenderThread();
            m_graphics.Finalize();
            m_assets.Finalize();
        }
    };

    using PrefabTest = MeshAssetFixture;
    using SceneSerializationTest = MeshAssetFixture;
    using BuiltinMeshTest = MeshAssetFixture;

    class AssetBrowserFilesTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto suffix = Hestia::AssetMetadata::FormatGuid(Hestia::AssetMetadata::GenerateGuid());
            m_root = std::filesystem::temp_directory_path() / ("HestiaBrowser-" + suffix);
            m_assets = m_root / "Assets";
            m_sources = m_root / "Sources";
            ASSERT_TRUE(std::filesystem::create_directories(m_assets));
            ASSERT_TRUE(std::filesystem::create_directories(m_sources));
            m_database.Initialize(m_assets, BUILTIN_ASSETS_ROOT);
        }

        void TearDown() override
        {
            std::filesystem::remove_all(m_root);
        }

        std::filesystem::path m_root;
        std::filesystem::path m_assets;
        std::filesystem::path m_sources;
        Hestia::AssetDB m_database;
        bool m_dirty = false;
    };

    TEST_F(AssetBrowserFilesTest, MovesAssetAndMetadataWithTheSameGuidThroughUndoAndRedo)
    {
        using namespace Hestia;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "Before.scene", "entities: []\n"));
        m_database.Initialize(m_assets);
        const auto guid = m_database.FindByPath("Before.scene")->guid;

        // メタデータ単体が衝突する場合も、元の本体と登録を保つ
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "After.scene.meta", "existing"));
        MoveAssetItemCmd move(m_database, guid, "Before.scene", "After.scene");
        EXPECT_EQ(move.Execute(), EditorCommandResult::Rejected);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Before.scene"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "After.scene"));
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "Before.scene");

        ASSERT_TRUE(std::filesystem::remove(m_assets / "After.scene.meta"));
        ASSERT_EQ(move.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(m_database.FindByPath("Before.scene"), nullptr);
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "After.scene");
        ASSERT_EQ(move.Undo(), EditorCommandResult::Applied);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Before.scene.meta"));
        ASSERT_EQ(move.Redo(), EditorCommandResult::Applied);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "After.scene.meta"));
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "After.scene");

        MoveAssetItemCmd renameCase(m_database, guid, "After.scene", "after.scene");
        ASSERT_EQ(renameCase.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "after.scene");
    }

    TEST_F(AssetBrowserFilesTest, CopiesFolderAndRegistersItsModelAfterCopyingDependencies)
    {
        using namespace Hestia;
        ECSSystem ecs;
        ecs.Initialize();
        const auto folder = m_sources / "Collection";
        ASSERT_TRUE(std::filesystem::create_directory(folder));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(folder / "Body.obj",
            "mtllib Body.mtl\no Body\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl Paint\nf 1 2 3\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(folder / "Body.mtl", "newmtl Paint\nKd 0 1 0\n"));
        const AssetGuid guid{ { 310, 137 } };
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_sources / "Sample.scene", "entities: []\n"));
        std::string error;
        ASSERT_TRUE(AssetMetadata::Write(m_sources / "Sample.scene", { guid, AssetType::Scene }, error));

        DropItemCmd drop(m_database, { folder, m_sources / "Sample.scene" }, ".", m_dirty);
        EXPECT_FALSE(drop.CanUndo());
        ASSERT_EQ(drop.Execute(), EditorCommandResult::Applied);
        EXPECT_TRUE(m_dirty);
        EXPECT_TRUE(std::filesystem::exists(m_sources / "Sample.scene.meta"));
        EXPECT_FALSE(std::filesystem::exists(folder / "Body"));
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "Sample.scene");
        EXPECT_EQ(m_database.FindByPath("Collection/Body.obj"), nullptr);
        const auto* prefab = m_database.FindByPath("Collection/Body/Body.prefab");
        ASSERT_NE(prefab, nullptr);
        EXPECT_NE(m_database.FindByPath("Collection/Body/Paint.material"), nullptr);

        // 展開済みフォルダを別プロジェクトへコピーしても既存 .meta の GUID を引き継ぐ
        const auto secondRoot = m_root / "SecondAssets";
        ASSERT_TRUE(std::filesystem::create_directory(secondRoot));
        AssetDB second;
        second.Initialize(secondRoot, BUILTIN_ASSETS_ROOT);
        DropItemCmd transfer(second, { m_assets / "Collection" }, ".", m_dirty);
        ASSERT_EQ(transfer.Execute(), EditorCommandResult::Applied);
        const auto* transferred = second.FindByGuid(prefab->guid);
        ASSERT_NE(transferred, nullptr);
        EXPECT_EQ(transferred->path, prefab->path);
    }

    TEST_F(AssetBrowserFilesTest, NonUndoableDropPreservesExistingRedoAndUndo)
    {
        using namespace Hestia;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_sources / "Dropped.scene", "entities: []\n"));
        EditorCommandHistory history;
        history.Enqueue(std::make_unique<CreateFolderCmd>(m_database, "First", m_dirty));
        history.Enqueue(std::make_unique<CreateFolderCmd>(m_database, "Second", m_dirty));
        history.RequestUndo();
        history.ApplyPending();
        ASSERT_TRUE(history.CanUndo());
        ASSERT_TRUE(history.CanRedo());

        history.Enqueue(std::make_unique<DropItemCmd>(m_database,
            std::vector{ m_sources / "Dropped.scene" }, ".", m_dirty));
        history.ApplyPending();
        EXPECT_NE(m_database.FindByPath("Dropped.scene"), nullptr);
        EXPECT_TRUE(history.CanRedo());
        history.RequestUndo();
        history.ApplyPending();
        EXPECT_FALSE(std::filesystem::exists(m_assets / "First"));
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Dropped.scene"));
        EXPECT_FALSE(history.CanUndo());

        history.RequestRedo();
        history.ApplyPending();
        ASSERT_TRUE(std::filesystem::is_directory(m_assets / "First"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "First" / "Keep.txt", "keep"));
        history.RequestUndo();
        history.ApplyPending();
        EXPECT_TRUE(std::filesystem::exists(m_assets / "First" / "Keep.txt"));
        EXPECT_TRUE(history.CanUndo());
    }

    TEST_F(AssetBrowserFilesTest, LaterInvalidModelRollsBackOnlyThisDrop)
    {
        using namespace Hestia;
        ECSSystem ecs;
        ecs.Initialize();
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "Existing.scene", "entities: []\n"));
        m_database.Initialize(m_assets, BUILTIN_ASSETS_ROOT);
        const auto guid = m_database.FindByPath("Existing.scene")->guid;
        const auto initialCount = m_database.GetEntries().size();
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_sources / "Fresh.scene", "entities: []\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_sources / "Invalid.obj", ""));

        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_sources / "Valid.obj",
            "o Body\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
        DropItemCmd drop(m_database, { m_sources / "Fresh.scene", m_sources / "Valid.obj", m_sources / "Invalid.obj" },
            ".", m_dirty);
        ASSERT_EQ(drop.Execute(), EditorCommandResult::Rejected);
        EXPECT_EQ(m_database.FindByPath("Fresh.scene"), nullptr);
        EXPECT_FALSE(std::filesystem::exists(m_assets / "Fresh.scene"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "Fresh.scene.meta"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "Invalid.obj"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "Invalid"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "Valid"));
        EXPECT_EQ(m_database.FindByPath("Valid/Valid.prefab"), nullptr);
        EXPECT_EQ(m_database.GetEntries().size(), initialCount);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Existing.scene.meta"));
        EXPECT_TRUE(std::filesystem::exists(m_sources / "Fresh.scene"));
        EXPECT_EQ(m_database.FindByGuid(guid)->path, "Existing.scene");
    }

    TEST_F(AssetBrowserFilesTest, WriteFailureOrConflictPreservesExistingFile)
    {
        using namespace Hestia;
        const auto file = m_assets / "Existing.txt";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(file, "original"));
        const auto write = [](std::ostream& output, const void*) -> bool
        {
            output << "new";
            return true;
        };
        const auto fail = [](std::ostream& output, const void*) -> bool
        {
            output << "partial";
            return false;
        };
        EXPECT_FALSE(WinFileSystem::WriteFile(file, false, write, nullptr));
        EXPECT_FALSE(WinFileSystem::WriteFile(file, true, fail, nullptr));
        std::ifstream input(file, std::ios::binary);
        EXPECT_EQ(std::string((std::istreambuf_iterator<char>(input)), {}), "original");
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(m_assets), std::filesystem::directory_iterator{}), 1);
    }

    TEST(AssetDB, IgnoresExternalModelSources)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaModelSource-" + std::to_string(GetCurrentProcessId()));
        ASSERT_TRUE(std::filesystem::create_directory(directory));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Source.obj", "o Model\n"));

        AssetDB database;
        database.Initialize(directory);
        EXPECT_EQ(database.FindByPath("Source.obj"), nullptr);
        EXPECT_FALSE(std::filesystem::exists(directory / "Source.obj.meta"));
        std::filesystem::remove_all(directory);
    }

    TEST(Mesh, LoadsStandaloneFileAndRejectsTruncatedPayload)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaMeshFile-" + std::to_string(GetCurrentProcessId()));
        ASSERT_TRUE(std::filesystem::create_directory(directory));

        // ファイル形式 v1 の固定順で、二つの MaterialSlot がある Mesh を用意する
        const std::array<uint32_t, 7> header{ 1, 3, 0, 0, 0, 6, 2 };
        const std::array<float, 9> positions{ 0, 0, 0, 1, 0, 0, 0, 1, 0 };
        const std::array<uint32_t, 12> indicesAndSlots{ 0, 1, 2, 0, 2, 1, 0, 3, 0, 3, 3, 1 };
        std::string bytes = "HMSH";
        const auto append = [&bytes](const auto& array)
        {
            bytes.append(reinterpret_cast<const char*>(array.data()), sizeof(array));
        };
        append(header);
        append(positions);
        append(indicesAndSlots);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Body.mesh", bytes));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Broken.mesh", std::string_view(bytes).substr(0, bytes.size() - 1)));
        // ファイル長を変えず、Positionの件数だけをGPUバッファ上限より大きくする
        bytes.replace(8, sizeof(uint32_t), sizeof(uint32_t), static_cast<char>(0xff));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "BadCount.mesh", bytes));

        // 登録と GPU 転送をせず、型ごとの読み込みにファイルを直接渡す
        const auto load = [&directory](std::string_view name)
        {
            const AssetInfo info{ AssetMetadata::GenerateGuid(), AssetType::Mesh, std::string(name) };
            return AssetTraits<Mesh>::Load({ info, PathToUtf8(directory / name), BUILTIN_ASSETS_ROOT });
        };
        const auto body = load("Body.mesh");
        EXPECT_NE(body, nullptr);
        if (body)
        {
            EXPECT_EQ(body->indices.size(), 6u);
            ASSERT_EQ(body->subMeshes.size(), 2u);
            EXPECT_EQ(body->subMeshes[1].materialSlot, 1u);
        }
        EXPECT_FALSE(load("Broken.mesh"));
        EXPECT_FALSE(load("BadCount.mesh"));
        std::filesystem::remove_all(directory);
    }

    class MaterialAssetTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* test = ::testing::UnitTest::GetInstance()->current_test_info();
            m_directory = std::filesystem::temp_directory_path() /
                ("HestiaMaterial-" + std::to_string(GetCurrentProcessId()) + "-" + test->name());
            ASSERT_TRUE(std::filesystem::create_directory(m_directory));
            ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Shader.matsh.meta",
                "type: MaterialShader\nguid: b4c019ce-181f-46c4-bf5f-c6c2cdc634a2\n"));
            ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Shader.matsh", R"(
MaterialShader "Tests/Material"
{
    RenderType = Forward;
    RenderQueue = Geometry+1;
    Properties
    {
        _Color ("Color", Color) = (1, 1, 1, 1)
        _Roughness ("Surface Roughness", Range(0.1, 0.9)) = 0.5
        _Matrix ("Matrix", Matrix3x3) = (1, 0, 0, 0, 1, 0, 0, 0, 1)
        _Albedo ("Albedo", Texture2D) = "white"
    }
    Pass "Forward"
    {
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma pixel PSMain
        float4 VSMain(float3 position : POSITION) : SV_POSITION { return float4(position, 1); }
        float4 PSMain() : SV_TARGET { return _Color; }
        HLSL_END
    }
}
)"));
        }

        void TearDown() override
        {
            m_assets.Finalize();
            std::filesystem::remove_all(m_directory);
        }

        static constexpr std::string_view MATERIAL_HEADER =
            "version: 2\nshader: { guid: b4c019ce-181f-46c4-bf5f-c6c2cdc634a2 }\n";

        // Material と MaterialShader だけを読むため Graphics は起動しない（GPU 転送を依頼する型を読まない）
        std::filesystem::path m_directory;
        Hestia::AssetSystem m_assets;
    };

    TEST_F(MaterialAssetTest, LoadsOverridesAndRejectsInvalidProperties)
    {
        using namespace Hestia;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Valid.material", std::string(MATERIAL_HEADER) +
            "properties:\n  _Color: [0.25, 0.5, 0.75, 1]\n  _Albedo: null\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Invalid.material", std::string(MATERIAL_HEADER) +
            "properties:\n  _Roughness: 0.25\n  _Roughness: 0.75\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "MissingTexture.material", std::string(MATERIAL_HEADER) +
            "properties:\n  _Albedo: { guid: 8810ccc3-339e-4408-9dc2-57be100dad4a }\n"));
        const std::array metadata{
            std::pair{ "Valid.material.meta", "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33e\n" },
            std::pair{ "Invalid.material.meta", "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33f\n" },
            std::pair{ "MissingTexture.material.meta", "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b340\n" }
        };
        for (const auto& [name, text] : metadata)
            ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / name, text));
        m_assets.Initialize(m_directory);

        // Shaderから継承した既定値と、ファイル側の上書きを同じMaterialから取得する
        const auto handle = AssetSystem::Load<Material>("Valid.material");
        const auto* material = AssetSystem::Get(handle);
        ASSERT_NE(material, nullptr);
        ASSERT_NE(material->GetShader(), nullptr);
        const auto* roughness = material->GetShader()->FindProperty("_Roughness");
        ASSERT_NE(roughness, nullptr);
        EXPECT_EQ(roughness->displayName, "Surface Roughness");
        ASSERT_TRUE(roughness->range);
        EXPECT_FLOAT_EQ((*roughness->range)[0], 0.1f);
        EXPECT_FLOAT_EQ((*roughness->range)[1], 0.9f);
        EXPECT_FLOAT_EQ(material->GetPropertyOr<Color>(Material::MakePropertyID("_Color")).r, 0.25f);
        EXPECT_FLOAT_EQ(material->GetPropertyOr<float>(Material::MakePropertyID("_Roughness")), 0.5f);
        EXPECT_FALSE(material->GetPropertyOr<AssetHandle<Texture>>(Material::MakePropertyID("_Albedo")).IsValid());
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Material>(AssetSystem::GetReference(handle))), material);

        EXPECT_FALSE(AssetSystem::Load<Material>("Invalid.material").IsValid());
        EXPECT_FALSE(AssetSystem::Load<Material>("MissingTexture.material").IsValid());
    }

    TEST_F(MaterialAssetTest, SavesOnlyOverridesToANewPathAndKeepsTheGuidOnOverwrite)
    {
        using namespace Hestia;
        const auto colorId = Material::MakePropertyID("_Color");
        const auto matrixId = Material::MakePropertyID("_Matrix");
        const auto roughnessId = Material::MakePropertyID("_Roughness");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material", MATERIAL_HEADER));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material.meta",
            "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33e\n"));
        m_assets.Initialize(m_directory);
        const auto source = AssetSystem::Load<Material>("Body.material");
        auto* material = AssetSystem::Get(source);
        ASSERT_NE(material, nullptr);
        ASSERT_TRUE(material->SetProperty(colorId, Color{ 0.25f, 0.75f, 0.5f, 1.0f }));
        const Matrix3x3 matrix{ 1, 0, 0, 5, 1, 0, 0, 7, 1 };
        ASSERT_TRUE(material->SetProperty(matrixId, matrix));

        // 保存先に .meta だけが残っていれば、その GUID を新しい Material に引き継がせずに断る
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Copy.material.meta", "existing metadata"));
        EXPECT_FALSE(AssetSystem::Save(source, "Copy.material"));
        EXPECT_FALSE(std::filesystem::exists(m_directory / "Copy.material"));
        ASSERT_TRUE(std::filesystem::remove(m_directory / "Copy.material.meta"));

        // 別名で保存したファイルは新しい GUID で索引に登録され、すぐに読み込める
        const auto path = AssetSystem::Save(source, "Copy.material");
        ASSERT_EQ(path, std::optional<std::string>("Copy.material"));
        const auto loaded = AssetSystem::Load<Material>(*path);
        const auto* restored = AssetSystem::Get(loaded);
        ASSERT_NE(restored, nullptr);
        EXPECT_NE(AssetSystem::GetReference(loaded), AssetSystem::GetReference(source));
        EXPECT_FLOAT_EQ(restored->GetPropertyOr<Color>(colorId).g, 0.75f);
        EXPECT_FLOAT_EQ(restored->GetPropertyOr<Matrix3x3>(matrixId).m[1][0], 5.0f);
        EXPECT_FLOAT_EQ(restored->GetPropertyOr<Matrix3x3>(matrixId).m[2][1], 7.0f);
        EXPECT_FLOAT_EQ(restored->GetPropertyOr<float>(roughnessId), 0.5f);

        // 別の Asset が持つパスへは上書きしない
        EXPECT_FALSE(AssetSystem::Save(source, *path));

        // 既定値をYAMLへ固定せず、上書き後も同じ参照で再起動時に復元できる
        std::ifstream file(m_directory / *path, std::ios::binary);
        const std::string yaml((std::istreambuf_iterator<char>(file)), {});
        file.close();
        EXPECT_EQ(yaml.find("_Roughness"), std::string::npos);
        const auto ref = AssetSystem::GetReference(loaded);
        ASSERT_TRUE(ref);
        ASSERT_TRUE(AssetSystem::Get(loaded)->SetProperty(roughnessId, 0.75f));
        EXPECT_EQ(AssetSystem::Save(loaded), path);
        m_assets.Finalize();
        m_assets.Initialize(m_directory);
        const auto reopened = AssetSystem::Load<Material>(*path);
        const auto* updated = AssetSystem::Get(reopened);
        ASSERT_NE(updated, nullptr);
        EXPECT_EQ(AssetSystem::GetReference(reopened), ref);
        EXPECT_FLOAT_EQ(updated->GetPropertyOr<float>(roughnessId), 0.75f);
    }

    TEST_F(MaterialAssetTest, SavesLoadedValueByGuidAfterRename)
    {
        using namespace Hestia;
        const auto roughnessId = Material::MakePropertyID("_Roughness");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material", MATERIAL_HEADER));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material.meta",
            "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33e\n"));
        m_assets.Initialize(m_directory);
        auto& database = m_assets.GetDatabase();
        const auto* entry = database.FindByPath("Body.material");
        ASSERT_NE(entry, nullptr);
        const auto guid = entry->guid;
        EXPECT_FALSE(AssetSystem::Save(guid));

        // 改名後に現在のパスを引き直し、ディスクの旧値ではなく編集済みの実体を保存する
        auto* material = AssetSystem::Get(AssetSystem::Load<Material>(guid));
        ASSERT_NE(material, nullptr);
        ASSERT_TRUE(material->SetProperty(roughnessId, 0.75f));
        MoveAssetItemCmd rename(database, guid, "Body.material", "Renamed.material");
        ASSERT_EQ(rename.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(AssetSystem::Save(guid), std::optional<std::string>("Renamed.material"));
        m_assets.Finalize();
        m_assets.Initialize(m_directory);
        const auto* restored = AssetSystem::Get(AssetSystem::Load<Material>(guid));
        ASSERT_NE(restored, nullptr);
        EXPECT_FLOAT_EQ(restored->GetPropertyOr<float>(roughnessId), 0.75f);
        EXPECT_FALSE(std::filesystem::exists(m_directory / "Body.material"));
    }

    TEST_F(MaterialAssetTest, MaterialHistoryMergesDragAndRestoresPropertiesRemovedByShader)
    {
        using namespace Hestia;
        const auto colorId = Material::MakePropertyID("_Color");
        const auto roughnessId = Material::MakePropertyID("_Roughness");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material", MATERIAL_HEADER));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material.meta",
            "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33e\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Alternate.matsh.meta",
            "type: MaterialShader\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33f\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Alternate.matsh", R"(
MaterialShader "Tests/Alternate"
{
    RenderType = Forward;
    RenderQueue = 2000;
    Properties
    {
        _Color ("Color", Color) = (0, 0, 0, 1)
    }
    Pass "Forward"
    {
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma pixel PSMain
        float4 VSMain(float3 position : POSITION) : SV_POSITION { return float4(position, 1); }
        float4 PSMain() : SV_TARGET { return _Color; }
        HLSL_END
    }
}
)"));
        m_assets.Initialize(m_directory);
        const auto handle = AssetSystem::Load<Material>("Body.material");
        auto* material = AssetSystem::Get(handle);
        ASSERT_NE(material, nullptr);
        const auto* original = material->GetShader();
        ASSERT_NE(original, nullptr);
        ASSERT_TRUE(material->SetProperty(colorId, Color{ 0.25f, 0.5f, 0.75f, 1.0f }));
        const auto guid = AssetSystem::GetReference(handle);
        const auto* alternate = m_assets.GetDatabase().FindByPath("Alternate.matsh");
        ASSERT_NE(alternate, nullptr);

        EditorCommandHistory commands;
        std::vector<AssetGuid> changes;
        const auto onChange = [&changes](AssetGuid changed) { changes.push_back(changed); };
        for (const float value : { 0.6f, 0.8f })
        {
            commands.EnqueueMaterialEdit(std::make_unique<SetMaterialPropertyCmd>(guid, roughnessId, value), 1);
            commands.ApplyPending(onChange);
        }
        commands.EnqueueMaterialEdit(std::make_unique<SetMaterialShaderCmd>(guid, alternate->guid));
        commands.ApplyPending(onChange);
        ASSERT_NE(material->GetShader(), original);
        ASSERT_EQ(material->GetShader()->FindProperty("_Roughness"), nullptr);

        // 旧 Shader 固有の値を復元してから、ドラッグ全体を一度で取り消す
        commands.RequestUndo();
        commands.ApplyPending(onChange);
        ASSERT_EQ(material->GetShader(), original);
        EXPECT_FLOAT_EQ(material->GetPropertyOr<float>(roughnessId), 0.8f);
        commands.RequestUndo();
        commands.ApplyPending(onChange);
        EXPECT_FLOAT_EQ(material->GetPropertyOr<float>(roughnessId), 0.5f);
        EXPECT_FALSE(commands.CanUndo());
        commands.RequestRedo();
        commands.RequestRedo();
        commands.ApplyPending(onChange);
        EXPECT_EQ(material->GetShader()->GetName(), "Tests/Alternate");
        EXPECT_FLOAT_EQ(material->GetPropertyOr<Color>(colorId).r, 0.25f);
        EXPECT_EQ(changes, std::vector<AssetGuid>(7, guid));
    }

    TEST_F(PrefabTest, ExposesTheInstantiatedMeshChildThroughTransform)
    {
        using namespace Hestia;
        const auto source = m_directory / "Triangle.obj";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(source,
            "mtllib Triangle.mtl\no Triangle\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
            "usemtl Red\nf 1 2 3\nusemtl Green\nf 2 4 3\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Triangle.mtl",
            "newmtl Red\nKd 1 0 0\nnewmtl Green\nKd 0 1 0\n"));

        ASSERT_TRUE(ModelImporter::Import(source, m_assets.GetDatabase()));
        EXPECT_FALSE(ModelImporter::Import(source, m_assets.GetDatabase()));
        const auto mesh = AssetSystem::Load<Mesh>("Triangle/Triangle.mesh");
        EXPECT_TRUE(mesh.IsValid());
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Mesh>(AssetSystem::GetReference(mesh))), AssetSystem::Get(mesh));
        const auto root = EntitySnapshot::Instantiate(AssetSystem::Load<Prefab>("Triangle/Triangle.prefab"));
        ASSERT_TRUE(root.IsValid());

        // 展開後の直属の子から描画対象を見つけ、破棄予約後の一覧から外れることを確認する
        const auto children = TransformProcess::GetChildren(root);
        ASSERT_EQ(children.size(), 1u);
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(children.front());
        ASSERT_NE(renderer, nullptr);
        ASSERT_NE(renderer->mesh, nullptr);
        EXPECT_EQ(renderer->mesh->subMeshes.size(), 2u);
        EXPECT_EQ(renderer->materials.size(), 2u);
        ECSSystem::DestroyEntity(children.front());
        EXPECT_TRUE(TransformProcess::GetChildren(root).empty());

        // 元のモデルを消して Mesh を移動しても、再起動後の Prefab は GUID で同じ Mesh を解決する
        ASSERT_TRUE(std::filesystem::remove(source));
        ASSERT_TRUE(std::filesystem::remove(m_directory / "Triangle.mtl"));
        ASSERT_TRUE(std::filesystem::is_regular_file(m_directory / "Triangle/Triangle.mesh.meta"));
        const auto meshGuid = AssetSystem::GetReference(mesh);
        std::filesystem::rename(m_directory / "Triangle/Triangle.mesh", m_directory / "Moved.mesh");
        std::filesystem::rename(m_directory / "Triangle/Triangle.mesh.meta", m_directory / "Moved.mesh.meta");
        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        RestartAssets();
        const auto reopened = EntitySnapshot::Instantiate(AssetSystem::Load<Prefab>("Triangle/Triangle.prefab"));
        ASSERT_TRUE(reopened.IsValid());
        const auto moved = AssetSystem::Load<Mesh>("Moved.mesh");
        ASSERT_TRUE(moved.IsValid());
        EXPECT_EQ(AssetSystem::GetReference(moved), meshGuid);
        const auto reopenedChildren = TransformProcess::GetChildren(reopened);
        ASSERT_EQ(reopenedChildren.size(), 1u);
        EXPECT_EQ(ECSSystem::GetComponent<MeshRenderer>(reopenedChildren.front())->mesh, AssetSystem::Get(moved));
    }

    TEST(Prefab, ModelImportDisambiguatesNamesAndCleansUpInvalidInput)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaImportNames-" + std::to_string(GetCurrentProcessId()));
        ASSERT_TRUE(std::filesystem::create_directory(directory));
        const auto source = directory / "Model.obj";
        const auto invalid = directory / "Invalid.obj";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(source,
            "o Body\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"
            "o body\nv 0 0 1\nv 1 0 1\nv 0 1 1\nf 4 5 6\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(invalid, ""));
        ECSSystem ecs;
        AssetDB database;
        ecs.Initialize();
        database.Initialize(directory, BUILTIN_ASSETS_ROOT);

        EXPECT_FALSE(ModelImporter::Import(invalid, database));
        EXPECT_FALSE(std::filesystem::exists(directory / "Invalid"));
        EXPECT_TRUE(std::filesystem::is_regular_file(invalid));
        ASSERT_TRUE(ModelImporter::Import(source, database));
        const auto* first = database.FindByPath("Model/Body.mesh");
        const auto* second = database.FindByPath("Model/body_2.mesh");
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        EXPECT_NE(first->guid, second->guid);
        std::filesystem::remove_all(directory);
    }

    TEST_F(PrefabTest, SavesLoadsAndInstantiatesIndependentHierarchies)
    {
        using namespace Hestia;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Triangle.obj",
            "o Triangle\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
        ASSERT_TRUE(ModelImporter::Import(m_directory / "Triangle.obj", m_assets.GetDatabase()));
        const auto model = AssetSystem::Load<Prefab>("Triangle/Triangle.prefab");
        const auto root = EntitySnapshot::Instantiate(model);
        ASSERT_TRUE(root.IsValid());
        const auto children = TransformProcess::GetChildren(root);
        ASSERT_EQ(children.size(), 1u);
        const auto child = children.front();
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(child);
        ASSERT_TRUE(renderer && renderer->mesh);
        const auto meshRef = AssetSystem::GetReference(renderer->mesh->handle);
        ASSERT_TRUE(meshRef);
        ECSSystem::GetComponent<Name>(child)->value = "Saved Triangle";
        ASSERT_TRUE(TransformProcess::SetLocalTRS(child, *ECSSystem::GetComponent<Transform>(child),
            *ECSSystem::GetComponent<TransformHierarchy>(child), Vector3(4, 5, 6),
            Quaternion::Identity(), Vector3::One()));

        const auto snapshot = EntitySnapshot::Capture(root, {});
        ASSERT_TRUE(snapshot);
        const auto saved = AssetSystem::Save(*snapshot, "Saved");
        ASSERT_TRUE(saved);
        EXPECT_EQ(*saved, "Saved.prefab");
        EXPECT_TRUE(AssetSystem::Load<Prefab>(*saved).IsValid());
        ECSSystem::DestroyEntity(root);
        ECSSystem::EndFrame();
        RestartAssets();

        // 保存した Prefab をファイルから読み直し、既定と指定の TRS で独立した階層を2つ展開する
        const auto handle = AssetSystem::Load<Prefab>("Saved.prefab");
        const auto* prefab = AssetSystem::Get(handle);
        ASSERT_NE(prefab, nullptr);
        EXPECT_EQ(prefab->name, "Saved");
        const auto first = EntitySnapshot::Instantiate(*prefab);
        const auto second = EntitySnapshot::Instantiate(handle, Vector3(1, 2, 3),
            Quaternion(0, 1, 0, 0), Vector3(2, 2, 2));
        ASSERT_TRUE(first.IsValid() && second.IsValid());
        EXPECT_NE(first, second);
        const auto firstChildren = TransformProcess::GetChildren(first);
        const auto secondChildren = TransformProcess::GetChildren(second);
        ASSERT_EQ(firstChildren.size(), 1u);
        ASSERT_EQ(secondChildren.size(), 1u);
        EXPECT_NE(firstChildren.front(), secondChildren.front());
        for (const auto instance : { first, second })
        {
            const auto restored = TransformProcess::GetChildren(instance).front();
            EXPECT_EQ(EntityHierarchy::GetParent(restored), instance);
            EXPECT_EQ(ECSSystem::GetComponent<Name>(restored)->value, "Saved Triangle");
            EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Transform>(restored)->localPosition.x, 4.0f);
            const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(restored);
            ASSERT_TRUE(restoredRenderer && restoredRenderer->mesh);
            EXPECT_EQ(AssetSystem::GetReference(restoredRenderer->mesh->handle), meshRef);
        }
        EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Transform>(first)->localPosition.x, 0.0f);
        const auto* overrideTransform = ECSSystem::GetComponent<Transform>(second);
        EXPECT_FLOAT_EQ(overrideTransform->localPosition.x, 1.0f);
        EXPECT_FLOAT_EQ(overrideTransform->localRotation.y, 1.0f);
        EXPECT_FLOAT_EQ(overrideTransform->localScale.x, 2.0f);
    }

    TEST_F(PrefabTest, RestoresMissingMeshAndMaterialAsEmptyReferences)
    {
        using namespace Hestia;
        const auto cube = AssetSystem::GetReference(AssetSystem::Load<Mesh>("Cube"));
        ASSERT_TRUE(cube);
        const auto missingMesh = AssetMetadata::ParseGuid("3aba726e-bf73-4ff6-8701-4141668a2129");
        const auto missingMaterial = AssetMetadata::ParseGuid("3aba726e-bf73-4ff6-8701-4141668a2130");

        // 保存名は Registry の登録名を使い、解決できない Mesh と Material を参照する Prefab を組み立てる
        const auto& registry = *ECSSystem::GetRegistry();
        const auto& rendererName = registry.NameOf<MeshRenderer>();
        Prefab prefab;
        const std::vector<SerializedComponent> hierarchy{
            { registry.NameOf<Name>(), {} }, { registry.NameOf<Tag>(), {} }, { registry.NameOf<Layer>(), {} },
            { registry.NameOf<Transform>(), {} }, { registry.NameOf<TransformCache>(), {} },
            { registry.NameOf<TransformHierarchy>(), {} }, { registry.NameOf<TransformVersion>(), {} },
            { registry.NameOf<WorldBounds>(), {} }
        };
        prefab.root.components = hierarchy;
        prefab.root.components.push_back({ rendererName, {
            { "mesh", SerializedValue{ cube } },
            { "materials", SerializeDetail::ToSerializedValue(std::vector{ missingMaterial, AssetGuid{} }) }
        } });
        prefab.root.children.resize(1);
        prefab.root.children.front().components = hierarchy;
        prefab.root.children.front().components.push_back({ rendererName, {
            { "mesh", SerializedValue{ missingMesh } }
        } });
        const auto instance = EntitySnapshot::Instantiate(prefab);
        ASSERT_TRUE(instance.IsValid());
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(instance);
        ASSERT_TRUE(renderer);
        ASSERT_EQ(renderer->materials.size(), 2u);
        EXPECT_EQ(renderer->materials[0], nullptr);
        EXPECT_EQ(renderer->materials[1], nullptr);

        const auto snapshot = EntitySnapshot::Capture(instance, {});
        ASSERT_TRUE(snapshot);
        ASSERT_EQ(snapshot->children.size(), 1u);
        const auto findRenderer = [&rendererName](const SerializedEntity& entity)
        {
            return std::ranges::find(entity.components, rendererName, &SerializedComponent::typeName);
        };
        const auto savedRenderer = findRenderer(*snapshot);
        ASSERT_NE(savedRenderer, snapshot->components.end());
        EXPECT_EQ(SerializeDetail::FromSerializedValue<std::vector<AssetGuid>>(
            savedRenderer->fields.at("materials")), (std::vector<AssetGuid>(2)));
        const auto& child = snapshot->children.front();
        const auto savedChildRenderer = findRenderer(child);
        ASSERT_NE(savedChildRenderer, child.components.end());
        EXPECT_FALSE(std::get<AssetGuid>(savedChildRenderer->fields.at("mesh").value));

        // 代替Materialも永続参照にならず、保存したスロットは未設定のまま復元される
        const auto path = AssetSystem::Save(*snapshot, "EmptyReferences");
        ASSERT_TRUE(path);
        const auto reopened = EntitySnapshot::Instantiate(AssetSystem::Load<Prefab>(*path));
        ASSERT_TRUE(reopened.IsValid());
        const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(reopened);
        ASSERT_NE(restoredRenderer, nullptr);
        ASSERT_EQ(restoredRenderer->materials.size(), 2u);
        EXPECT_EQ(restoredRenderer->materials[0], nullptr);
        const auto children = TransformProcess::GetChildren(reopened);
        ASSERT_EQ(children.size(), 1u);
        const auto* restoredChild = ECSSystem::GetComponent<MeshRenderer>(children.front());
        ASSERT_NE(restoredChild, nullptr);
        EXPECT_EQ(restoredChild->mesh, nullptr);
    }

    TEST(AssetDB, FindsSceneAndNestedScriptWithStableGuids)
    {
        const auto root = std::filesystem::temp_directory_path() /
            ("HestiaAssetDB-SceneScript-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(root / "Actors");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Main.scene", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Actors" / "Spin.cpp", ""));

        Hestia::AssetDB db;
        db.Initialize(root);
        const auto* scene = db.FindByPath("Main.scene");
        const auto* script = db.FindByPath("Actors/Spin.cpp");
        EXPECT_NE(scene, nullptr);
        EXPECT_NE(script, nullptr);
        if (scene && script)
        {
            const auto sceneGuid = scene->guid;
            const auto scriptGuid = script->guid;
            EXPECT_NE(sceneGuid, scriptGuid);
            db.Initialize(root);
            EXPECT_EQ(db.FindByGuid(sceneGuid), db.FindByPath("Main.scene"));
            EXPECT_EQ(db.FindByGuid(scriptGuid), db.FindByPath("Actors/Spin.cpp"));
        }
        EXPECT_TRUE(std::filesystem::exists(root / "Main.scene.meta"));
        EXPECT_TRUE(std::filesystem::exists(root / "Actors" / "Spin.cpp.meta"));
        std::filesystem::remove_all(root);
    }

    TEST(AssetDB, ExcludesUnknownMetadataVersionAndStillCreatesMissingMetadata)
    {
        const auto root = std::filesystem::temp_directory_path() /
            ("HestiaAssetDB-Version-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(root);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "A.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Z.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Z.png.meta",
            "version: 2\ntype: Texture\nguid: 94b2374d-0a87-420d-9e11-16dcacbde2fd\n"));

        // 未対応の版の項目だけを除き、他の項目の不足した .meta は作って登録する
        Hestia::AssetDB db;
        db.Initialize(root);
        EXPECT_EQ(db.FindByPath("Z.png"), nullptr);
        EXPECT_EQ(db.FindByGuid(Hestia::AssetMetadata::ParseGuid("94b2374d-0a87-420d-9e11-16dcacbde2fd")), nullptr);
        EXPECT_TRUE(std::filesystem::exists(root / "A.png.meta"));
        EXPECT_NE(db.FindByPath("A.png"), nullptr);
        std::filesystem::remove_all(root);
    }

    TEST(SceneSerialization, RoundTripsStaticTagsAndNormalizesDynamicBranches)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaStaticScene-" + AssetMetadata::FormatGuid(AssetMetadata::GenerateGuid()));
        std::filesystem::create_directories(directory);

        // Scene の保存だけを使うため Graphics は起動しない
        AssetSystem assets;
        assets.Initialize(directory);
        ECSSystem ecs;
        ecs.Initialize();
        const auto& staticName = ECSSystem::GetRegistry()->NameOf<StaticTag>();

        const auto root = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, root, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetStatic(child, true));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));
        const auto snapshot = EntitySnapshot::Capture(root, {});
        ASSERT_TRUE(snapshot);
        const std::array roots{ *snapshot };
        ASSERT_TRUE(AssetSystem::Save(roots, "Static.scene"));

        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        auto loaded = EntityYamlReader::LoadSceneSnapshot(directory / "Static.scene");
        ASSERT_TRUE(loaded);
        auto& loadedRoots = loaded->roots;
        ASSERT_EQ(loadedRoots.size(), 1u);
        ASSERT_EQ(loadedRoots.front().children.size(), 1u);
        auto& savedChild = loadedRoots.front().children.front();
        const auto tag = std::ranges::find(savedChild.components, staticName, &SerializedComponent::typeName);
        ASSERT_NE(tag, savedChild.components.end());
        EXPECT_TRUE(tag->fields.empty());

        std::vector<SceneScriptAttachment> scripts;
        InstantiatedEntityHierarchies restored;
        ASSERT_TRUE(EntitySnapshot::Instantiate(loadedRoots, scripts, {}, &restored));
        ASSERT_EQ(restored.entities.size(), 3u);
        EXPECT_TRUE(ECSSystem::HasComponent<StaticTag>(restored.entities[0]));
        EXPECT_TRUE(ECSSystem::HasComponent<StaticTag>(restored.entities[1]));
        EXPECT_FALSE(ECSSystem::HasComponent<StaticTag>(restored.entities[2]));

        // Dynamic親の下にStaticの子孫が残る保存データも、リンク構築後に正規化される
        std::erase_if(loadedRoots.front().components,
            [&staticName](const SerializedComponent& component) { return component.typeName == staticName; });
        ASSERT_EQ(savedChild.children.size(), 1u);
        savedChild.children.front().components.push_back({ staticName, {} });
        ASSERT_TRUE(EntitySnapshot::Instantiate(loadedRoots, scripts, {}, &restored));
        ASSERT_EQ(restored.entities.size(), 3u);
        for (const auto entity : restored.entities)
            EXPECT_FALSE(ECSSystem::HasComponent<StaticTag>(entity));

        const Prefab prefab{ {}, "Static", loadedRoots.front() };
        const auto instance = EntitySnapshot::Instantiate(prefab);
        ASSERT_TRUE(instance.IsValid());
        const auto hierarchy = EntityHierarchy::GetAllHierarchy(instance);
        ASSERT_EQ(hierarchy.size(), 3u);
        for (const auto entity : hierarchy)
            EXPECT_FALSE(ECSSystem::HasComponent<StaticTag>(entity));

        std::filesystem::remove_all(directory);
    }

    TEST_F(SceneSerializationTest, RoundTripsMultipleRootsActiveStateAndChildScript)
    {
        using namespace Hestia;
        const auto parent = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto other = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, parent, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetActive(child, false));
        ECSSystem::GetComponent<Name>(other)->value = "Second root";
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(child);
        auto* renderer = ECSSystem::GetComponent<MeshRenderer>(child);
        ASSERT_NE(renderer, nullptr);
        renderer->mesh = AssetSystem::Get(AssetSystem::Load<Mesh>("Cube"));
        ASSERT_NE(renderer->mesh, nullptr);
        const AssetGuid guid{ { 8, 1 } };
        const SerializedScriptsByEntity scripts{ { child, { { guid, { { "m_speed", SerializedValue{ 4.25 } } } } } } };
        auto first = EntitySnapshot::Capture(parent, scripts);
        auto second = EntitySnapshot::Capture(other, {});
        ASSERT_TRUE(first && second);
        const std::array roots{ std::move(*first), std::move(*second) };

        const auto path = m_directory / "Saved.scene";
        ASSERT_TRUE(AssetSystem::Save(roots, "Saved.scene"));
        ASSERT_NE(m_assets.GetDatabase().FindByPath("Saved.scene"), nullptr);

        // キャッシュを作り直し、Sceneの参照だけから組み込みMeshを生成できるようにする
        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        RestartAssets();
        const auto loaded = EntityYamlReader::LoadSceneSnapshot(path);
        ASSERT_TRUE(loaded);
        const auto& loadedRoots = loaded->roots;
        ASSERT_EQ(loadedRoots.size(), 2u);
        EXPECT_TRUE(loadedRoots.at(0).active);
        ASSERT_EQ(loadedRoots.at(0).children.size(), 1u);
        const auto& savedChild = loadedRoots.at(0).children.front();
        EXPECT_FALSE(savedChild.active);
        ASSERT_EQ(savedChild.scripts.size(), 1u);
        EXPECT_EQ(savedChild.scripts.front().guid, guid);
        EXPECT_EQ(savedChild.scripts.front().fields.at("m_speed"), (SerializedValue{ 4.25 }));
        EXPECT_FALSE(savedChild.source.IsValid());
        EXPECT_TRUE(loadedRoots.at(1).children.empty());

        std::vector<SceneScriptAttachment> restoredScripts;
        ASSERT_TRUE(EntitySnapshot::Instantiate(loadedRoots, restoredScripts));
        ASSERT_EQ(restoredScripts.size(), 1u);
        const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(restoredScripts.front().entity);
        ASSERT_TRUE(restoredRenderer && restoredRenderer->mesh);
        const auto* restoredMesh = restoredRenderer->mesh;
        const auto cubeRef = AssetMetadata::ParseGuid("e9bba8da-8941-4ec8-9b7a-90ff8eee3708");
        EXPECT_EQ(AssetSystem::GetReference(restoredMesh->handle), cubeRef);
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Mesh>("Cube")), restoredMesh);
    }

    TEST(SceneSerialization, RejectsDisconnectedParentCycle)
    {
        using namespace Hestia;
        const auto path = std::filesystem::temp_directory_path() /
            ("HestiaScene-Cycle-" + std::to_string(GetCurrentProcessId()) + ".scene");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(path,
            "version: 2\nentities:\n"
            "  - { id: 1, parent: 2, active: true, components: {} }\n"
            "  - { id: 2, parent: 1, active: true, components: {} }\n"));
        ECSSystem ecs;
        ecs.Initialize();
        EXPECT_FALSE(EntityYamlReader::LoadSceneSnapshot(path));
        std::filesystem::remove(path);
    }

    Hestia::Mesh MakeValidMesh()
    {
        Hestia::Mesh mesh;
        mesh.positions.resize(3);
        mesh.indices = { 0, 1, 2 };
        return mesh;
    }

    struct TrackedAsset
    {
        explicit TrackedAsset(int* destroyedCount)
            : destroyedCount(destroyedCount)
        {
        }

        ~TrackedAsset()
        {
            ++*destroyedCount;
        }

        Hestia::AssetHandle<TrackedAsset> handle;
        int* destroyedCount;
    };

    TEST(TextureDesc, RequiresPositiveDimensionsAndOneMip)
    {
        Hestia::TextureDesc desc;
        EXPECT_FALSE(desc.IsValid());

        desc.width = 1;
        desc.height = 1;
        EXPECT_TRUE(desc.IsValid());

        desc.width = 0;
        EXPECT_FALSE(desc.IsValid());

        desc.width = 1;
        desc.mipLevels = 2;
        EXPECT_FALSE(desc.IsValid());

        desc.mipLevels = 1;
        desc.format = static_cast<Hestia::TextureFormat>(99);
        EXPECT_FALSE(desc.IsValid());
    }

    TEST(Mesh, RequiresPositionsAndIndices)
    {
        Hestia::Mesh mesh;
        EXPECT_FALSE(mesh.IsValid());

        mesh.positions.resize(3);
        EXPECT_FALSE(mesh.IsValid());

        mesh.indices = { 0, 1, 2 };
        EXPECT_TRUE(mesh.IsValid());
    }

    TEST(Mesh, OptionalStreamsMustMatchPositionsAndIndicesMustBeInRange)
    {
        Hestia::Mesh mesh = MakeValidMesh();
        EXPECT_TRUE(mesh.IsValid());

        mesh.normalTangents.resize(2);
        EXPECT_FALSE(mesh.IsValid());

        mesh.normalTangents.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.primaryTexCoords.resize(2);
        EXPECT_FALSE(mesh.IsValid());
        mesh.primaryTexCoords.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.colors.resize(4);
        EXPECT_FALSE(mesh.IsValid());
        mesh.colors.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.indices.back() = 3;
        EXPECT_FALSE(mesh.IsValid());
    }

    TEST(AssetDB, GeneratesMetadataAndFindsTheSameAssetByPathAndGuid)
    {
        const auto root = std::filesystem::temp_directory_path()
            / ("HestiaAssetDB-Generate-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(root);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.PNG", ""));

        Hestia::AssetDB db;
        db.Initialize(root);
        EXPECT_TRUE(std::filesystem::exists(root / "One.PNG.meta"));
        const auto* texture = db.FindByPath("one.png");
        ASSERT_NE(texture, nullptr);
        EXPECT_EQ(texture->type, Hestia::AssetType::Texture);
        EXPECT_EQ(texture->path, "One.PNG");
        const auto guid = texture->guid;
        EXPECT_EQ(db.FindByGuid(guid), texture);

        db.Initialize(root);
        EXPECT_EQ(db.FindByPath("One.PNG"), db.FindByGuid(guid));
        EXPECT_NE(db.FindByGuid(guid), nullptr);
        EXPECT_EQ(db.FindByPath("missing.png"), nullptr);

        std::filesystem::remove(root / "One.PNG.meta");
        std::filesystem::remove(root / "One.PNG");
        std::filesystem::remove(root);
    }

    TEST(AssetDB, ExcludesInvalidMetadataAndEveryDuplicateGuid)
    {
        const auto root = std::filesystem::temp_directory_path()
            / ("HestiaAssetDB-Invalid-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(root);
        const auto guid = Hestia::AssetMetadata::ParseGuid("2db48ec9-7a6f-49a2-8c79-73639d0a8572");
        constexpr std::string_view validMeta =
            "type: Texture\nguid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572\n";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.png.meta", validMeta));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png.meta", validMeta));

        // どちらが正しいか決められないため、GUID が重複した項目はすべて除く
        Hestia::AssetDB db;
        db.Initialize(root);
        EXPECT_EQ(db.FindByPath("One.png"), nullptr);
        EXPECT_EQ(db.FindByPath("Two.png"), nullptr);
        EXPECT_EQ(db.FindByGuid(guid), nullptr);

        // 不正な .meta の項目だけを除き、正しい項目は登録する
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png.meta", "type: [\n"));
        db.Initialize(root);
        EXPECT_EQ(db.FindByPath("Two.png"), nullptr);
        const auto* one = db.FindByPath("One.png");
        ASSERT_NE(one, nullptr);
        EXPECT_EQ(one->guid, guid);
        EXPECT_EQ(db.FindByGuid(guid), one);

        std::filesystem::remove_all(root);
    }

    TEST(AssetStorage, ReturnsStableBorrowedAddressAndChecksGeneration)
    {
        Hestia::AssetStorage<Hestia::Mesh> storage;
        auto firstAsset = std::make_unique<Hestia::Mesh>(MakeValidMesh());
        Hestia::Mesh* expectedAddress = firstAsset.get();

        const auto first = storage.Register(Hestia::AssetGuid{ { 1, 1 } }, std::move(firstAsset));
        ASSERT_TRUE(first.IsValid());
        ASSERT_EQ(storage.Get(first), expectedAddress);
        EXPECT_EQ(first.index, 0u);
        EXPECT_EQ(first.generation, 1u);

        // 登録が増えて内部の配列が伸びても、借用中のアドレスは変わらない
        for (uint64_t index = 0; index < 64; ++index)
        {
            auto asset = std::make_unique<Hestia::Mesh>(MakeValidMesh());
            ASSERT_TRUE(storage.Register(Hestia::AssetGuid{ { 2, index } }, std::move(asset)).IsValid());
        }

        EXPECT_EQ(storage.Get(first), expectedAddress);

        // 範囲外の Index と世代の異なる Handle は借用できない
        EXPECT_EQ(storage.Get(Hestia::AssetHandle<Hestia::Mesh>{ 1024, 1 }), nullptr);
        auto stale = first;
        ++stale.generation;
        EXPECT_EQ(storage.Get(stale), nullptr);
    }

    TEST(AssetStorage, FindsRegisteredGuidAndRejectsNullAssets)
    {
        Hestia::AssetStorage<Hestia::Mesh> storage;
        const Hestia::AssetGuid guid{ { 7, 11 } };
        const auto handle = storage.Register(guid, std::make_unique<Hestia::Mesh>(MakeValidMesh()));

        ASSERT_TRUE(handle.IsValid());
        const auto found = storage.Find(guid);
        EXPECT_EQ(found.index, handle.index);
        EXPECT_EQ(found.generation, handle.generation);
        EXPECT_EQ(storage.GetReference(handle), guid);
        EXPECT_FALSE(storage.Find(Hestia::AssetGuid{ { 7, 12 } }).IsValid());
        EXPECT_FALSE(storage.GetReference({}));

        // 実体のない登録は断り、GUID の索引にも残さない
        const Hestia::AssetGuid empty{ { 7, 13 } };
        EXPECT_FALSE(storage.Register(empty, nullptr).IsValid());
        EXPECT_FALSE(storage.Find(empty).IsValid());
    }

    TEST(AssetStorage, ConsumesRejectedAssetsAndOwnsAcceptedAssetsUntilDestruction)
    {
        int destroyedCount = 0;
        {
            Hestia::AssetStorage<TrackedAsset> storage;
            const Hestia::AssetGuid guid{ { 3, 5 } };
            const auto accepted = storage.Register(guid, std::make_unique<TrackedAsset>(&destroyedCount));
            ASSERT_TRUE(accepted.IsValid());
            EXPECT_EQ(destroyedCount, 0);

            // 同じ GUID の再登録は断り、受け取った Asset をその場で破棄する
            EXPECT_FALSE(storage.Register(guid, std::make_unique<TrackedAsset>(&destroyedCount)).IsValid());
            EXPECT_EQ(destroyedCount, 1);

            EXPECT_FALSE(storage.Register(Hestia::AssetGuid{ { 3, 6 } }, nullptr).IsValid());
            EXPECT_EQ(destroyedCount, 1);
            EXPECT_NE(storage.Get(accepted), nullptr);
        }

        EXPECT_EQ(destroyedCount, 2);
    }

    TEST(AssetSystem, RejectsUnregisteredPathsAndTypeMismatches)
    {
        using namespace Hestia;
        // 型の照合は読み込みの前に行うため、GPU 転送を依頼する型でも Graphics なしで確かめられる
        AssetSystem system;
        system.Initialize(TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT);

        // 索引にないパスと、索引の型と異なる要求は読み込まずに無効 Handle を返す
        EXPECT_FALSE(AssetSystem::Load<MaterialShader>("Shaders/MatShaders/NotFound.matsh").IsValid());
        EXPECT_FALSE(AssetSystem::Load<Mesh>("Shaders/MatShaders/Unlit.matsh").IsValid());
        EXPECT_FALSE(AssetSystem::Load<Texture>("Cube").IsValid());

        // GUID からの要求も同じ型の照合を通る
        const auto* cube = system.GetDatabase().FindByPath("Cube");
        ASSERT_NE(cube, nullptr);
        EXPECT_TRUE(cube->isVirtual);
        EXPECT_FALSE(AssetSystem::Load<Material>(cube->guid).IsValid());
    }

    TEST_F(BuiltinMeshTest, GeneratesAndCachesBuiltinMeshesOnFirstLoad)
    {
        using namespace Hestia;
        // 組み込み Mesh の名前も、ファイルのパスと同じく ASCII の大文字小文字を区別しない
        const auto cube = AssetSystem::Load<Mesh>("cUbE");
        ASSERT_TRUE(cube.IsValid());
        EXPECT_EQ(AssetSystem::Load<Mesh>("Cube").index, cube.index);
        const auto* cubeMesh = AssetSystem::Get(cube);
        ASSERT_NE(cubeMesh, nullptr);
        EXPECT_EQ(cubeMesh->positions.size(), 24u);
        EXPECT_EQ(cubeMesh->indices.size(), 36u);

        const auto plane = AssetSystem::Load<Mesh>("Plane");
        const auto* planeMesh = AssetSystem::Get(plane);
        ASSERT_NE(planeMesh, nullptr);
        EXPECT_EQ(planeMesh->positions.size(), 121u);
        EXPECT_EQ(planeMesh->indices.size(), 600u);
        EXPECT_FLOAT_EQ(planeMesh->positions[1].position[0] -
            planeMesh->positions[0].position[0], 1.0f);

        const auto quad = AssetSystem::Load<Mesh>("Quad");
        const auto* quadMesh = AssetSystem::Get(quad);
        ASSERT_NE(quadMesh, nullptr);
        EXPECT_EQ(quadMesh->positions.size(), 4u);
        EXPECT_EQ(quadMesh->indices.size(), 6u);

        const auto sphere = AssetSystem::Load<Mesh>("Sphere");
        const auto* sphereMesh = AssetSystem::Get(sphere);
        ASSERT_NE(sphereMesh, nullptr);
        EXPECT_EQ(sphereMesh->positions.size(), 153u);
        EXPECT_EQ(sphereMesh->indices.size(), 768u);
        for (const auto& vertex : sphereMesh->positions)
        {
            const auto& position = vertex.position;
            const float radius = std::sqrt(
                position[0] * position[0] + position[1] * position[1] + position[2] * position[2]);
            EXPECT_NEAR(radius, 1.0f, 0.00001f);
        }

        // 名前と永続参照で同じHandleを引き、組み込み間でGUIDが重複しないことを確認する
        std::vector<AssetGuid> guids;
        for (const auto handle : { cube, plane, quad, sphere })
        {
            const auto ref = AssetSystem::GetReference(handle);
            ASSERT_TRUE(ref);
            EXPECT_EQ(std::ranges::find(guids, ref), guids.end());
            guids.push_back(ref);
            const auto reloaded = AssetSystem::Load<Mesh>(ref);
            EXPECT_EQ(reloaded.index, handle.index);
            EXPECT_EQ(reloaded.generation, handle.generation);
        }
    }

    class MaterialShaderLoaderTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            // GPU を起動せず、読み込みの診断を一時フォルダーのログファイルで確認する
            m_directory = std::filesystem::temp_directory_path() / ("HestiaMaterialShaderTests-" +
                Hestia::AssetMetadata::FormatGuid(Hestia::AssetMetadata::GenerateGuid()));
            ASSERT_TRUE(std::filesystem::create_directory(m_directory));
            m_log.Initialize({ m_directory / "Load.log", 256 });
            m_assets.Initialize(TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT);
        }

        void TearDown() override
        {
            m_assets.Finalize();
            m_log.Finalize();
            std::filesystem::remove_all(m_directory);
        }

        // AssetDB を通さず、一時フォルダーに書いた Shader を型ごとの読み込みへ直接渡す。登録はしない
        std::unique_ptr<Hestia::MaterialShader> LoadShaderSource(std::string_view source)
        {
            const auto path = m_directory / "Shader.matsh";
            WriteAssetFile(path, source);
            const Hestia::AssetInfo info{ Hestia::AssetMetadata::ParseGuid("18f898be-8721-4ee2-a30e-7386a2bb9c2b"),
                Hestia::AssetType::MaterialShader, "Shader.matsh" };
            return Hestia::AssetTraits<Hestia::MaterialShader>::Load({ info, Hestia::PathToUtf8(path), BUILTIN_ASSETS_ROOT });
        }

        // ログの書き出しを終えてから読み、Error の記録の本文に診断が含まれるか確かめる
        bool LoggedErrorContains(std::string_view diagnostic)
        {
            m_log.Finalize();
            std::ifstream file(m_directory / "Load.log", std::ios::binary);
            bool inError = false;
            for (std::string line; std::getline(file, line);)
            {
                // ヘッダー行で重要度を切り替え、2スペース下げた本文行を照合する
                if (!line.starts_with("  "))
                    inError = line.find("] [Error] [") != std::string::npos;
                else if (inError && line.find(diagnostic) != std::string::npos)
                    return true;
            }
            return false;
        }

        void ExpectRejectedSource(std::string_view source, std::string_view diagnostic)
        {
            EXPECT_FALSE(LoadShaderSource(source));
            EXPECT_TRUE(LoggedErrorContains(diagnostic)) << diagnostic;

            // 意図した失敗経路を確認してから、通常のAssetパスから正常なファイルをロード
            const auto valid = Hestia::AssetSystem::Load<Hestia::MaterialShader>("Shaders/MatShaders/Unlit.matsh");
            const auto* shader = Hestia::AssetSystem::Get(valid);
            ASSERT_NE(shader, nullptr);
            EXPECT_EQ(shader->GetName(), "Hestia/Unlit");
        }

        std::filesystem::path m_directory;
        Hestia::LogSystem m_log;
        Hestia::AssetSystem m_assets;
    };

    TEST(InstancedStructTests, AcceptsOrderedFieldsAndRejectsUnsupportedDeclarations)
    {
        using namespace Hestia;
        const auto tryParse = [](std::string_view declaration, ParsedMaterialShader& parsed, std::string& error)
        {
            return ParseMaterialShader("MaterialShader \"Test/Instance\" { RenderType = Forward; " +
                std::string(declaration) + R"(
                Pass "Forward" {
                    HLSL_BEGIN
                    #pragma vertex VSMain
                    #pragma pixel PSMain
                    float4 VSMain() : SV_Position { return 0; }
                    float4 PSMain() : SV_Target0 { return 0; }
                    HLSL_END
                } })", parsed, error);
        };

        ParsedMaterialShader parsed;
        std::string error;
        ASSERT_TRUE(tryParse("[InstancedStruct] struct Data { bool enabled = true; float3 scale; int count = -2; };",
            parsed, error)) << error;
        ASSERT_EQ(parsed.instanceFields.size(), 3u);
        EXPECT_EQ(parsed.instanceFields[0].name, "enabled");
        EXPECT_TRUE(std::get<bool>(parsed.instanceFields[0].defaultValue));
        EXPECT_EQ(std::get<Vector3>(parsed.instanceFields[1].defaultValue), Vector3::Zero());
        EXPECT_EQ(std::get<int32_t>(parsed.instanceFields[2].defaultValue), -2);
        EXPECT_FALSE(tryParse("[InstancedStruct] struct Data { Texture2D image; };", parsed, error));
        EXPECT_NE(error.find("unsupported instance field type"), std::string::npos);
        EXPECT_FALSE(tryParse("[InstancedStruct] struct Data { float4x4 worldMatrix; };", parsed, error));
        EXPECT_NE(error.find("reserved worldMatrix"), std::string::npos);
        EXPECT_FALSE(tryParse("[InstancedStruct] struct A {}; [InstancedStruct] struct B {};", parsed, error));
        EXPECT_NE(error.find("duplicate InstancedStruct"), std::string::npos);
    }

    TEST(InstancedStructTests, PacksStructuredFieldsAndTransfersIdOnlyForPixelUse)
    {
        using namespace Hestia;
        const std::string source = R"(
MaterialShader "Test/InstancePacking"
{
    RenderType = Forward;
    [InstancedStruct] struct Data
    {
        bool enabled = true;
        float3 tint = (1, 2, 3);
        float3x3 transform = (1, 2, 3, 4, 5, 6, 7, 8, 9);
        float amount;
    };

    SHARED_HLSL_BEGIN
    float4 Vertex(float3 position : POSITION, uint id : SV_InstanceID) : SV_Position
    {
        return mul(float4(position, 1), Instances[__hestia_instanceID].worldMatrix);
    }

    float4 PixelEmpty(void) : SV_Target0 { return 1; }
    float4 PixelInstance() : SV_Target0
    {
        Data item = Instances[__hestia_instanceID];
        return float4(item.tint * item.transform[1][2], item.enabled ? 1 : item.amount);
    }
    SHARED_HLSL_END

    Pass "UsesPixelInstance"
    {
        HLSL_BEGIN
        #pragma vertex Vertex
        #pragma pixel PixelInstance
        HLSL_END
    }
    Pass "VertexOnly"
    {
        HLSL_BEGIN
        #pragma vertex Vertex
        #pragma pixel PixelEmpty
        HLSL_END
    }
}
)";
        ParsedMaterialShader parsed;
        std::string error;
        ASSERT_TRUE(ParseMaterialShader(source, parsed, error)) << error;
        DXMaterialShaderCompiler::Result compiled;
        ASSERT_TRUE(DXMaterialShaderCompiler::Compile(SDK_ROOT / "InstancePacking.matsh", parsed, compiled, error))
            << error;
        EXPECT_TRUE(compiled.usesInstances);
        const auto& layout = compiled.instanceLayout;
        ASSERT_EQ(layout.stride, 120u); // 64 + 4 + 12 + 36 + 4
        ASSERT_EQ(layout.fields.size(), 4u);
        EXPECT_EQ(layout.fields[1].offset, 68u);
        EXPECT_EQ(layout.fields[2].offset, 80u);
        EXPECT_EQ(layout.fields[2].size, 36u);
        EXPECT_EQ(layout.fields[3].offset, 116u);
        ASSERT_EQ(layout.defaultTemplate.size(), 120u);
        const auto readFloat = [&](std::size_t offset)
        {
            float value = 0;
            std::memcpy(&value, layout.defaultTemplate.data() + offset, sizeof(value));
            return value;
        };
        uint32_t enabled = 0;
        std::memcpy(&enabled, layout.defaultTemplate.data() + 64, sizeof(enabled));
        EXPECT_EQ(enabled, 1u);
        EXPECT_EQ(readFloat(0), 1.0f);
        EXPECT_EQ(readFloat(76), 3.0f);
        EXPECT_EQ(readFloat(80 + 5 * 4), 6.0f);
        EXPECT_EQ(readFloat(116), 0.0f);

        // コンパイラの判定結果だけでなく、生成後の VS 出力と PS 入力を照合する
        ComPtr<IDxcUtils> utils;
        ASSERT_TRUE(SUCCEEDED(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(utils.GetAddressOf()))));
        const auto checkSignature = [&](const std::vector<std::byte>& bytecode, bool output, bool expected)
        {
            ComPtr<IDxcContainerReflection> container;
            ASSERT_TRUE(SUCCEEDED(DxcCreateInstance(CLSID_DxcContainerReflection, IID_PPV_ARGS(container.GetAddressOf()))));
            ComPtr<IDxcBlobEncoding> blob;
            ASSERT_TRUE(SUCCEEDED(utils->CreateBlobFromPinned(bytecode.data(), static_cast<UINT32>(bytecode.size()),
                0, blob.GetAddressOf())));
            ASSERT_TRUE(SUCCEEDED(container->Load(blob.Get())));
            UINT32 part = 0;
            ASSERT_TRUE(SUCCEEDED(container->FindFirstPartKind(DXC_PART_DXIL, &part)));
            ComPtr<ID3D12ShaderReflection> reflection;
            ASSERT_TRUE(SUCCEEDED(container->GetPartReflection(part, IID_PPV_ARGS(reflection.GetAddressOf()))));
            D3D12_SHADER_DESC shader{};
            ASSERT_TRUE(SUCCEEDED(reflection->GetDesc(&shader)));
            bool found = false;
            for (UINT index = 0; index < (output ? shader.OutputParameters : shader.InputParameters); ++index)
            {
                D3D12_SIGNATURE_PARAMETER_DESC parameter{};
                const auto result = output ? reflection->GetOutputParameterDesc(index, &parameter)
                    : reflection->GetInputParameterDesc(index, &parameter);
                ASSERT_TRUE(SUCCEEDED(result));
                found |= std::string_view(parameter.SemanticName) == "HESTIA_INSTANCE_ID";
            }
            EXPECT_EQ(found, expected);
        };
        ASSERT_EQ(compiled.passes.size(), 2u);
        for (std::size_t index = 0; index < compiled.passes.size(); ++index)
        {
            const auto& pipeline = compiled.passes[index].pipeline;
            checkSignature(pipeline.vertexShader, true, index == 0);
            checkSignature(pipeline.pixelShader, false, index == 0);
        }
    }

    TEST_F(MaterialShaderLoaderTest, BuiltinShadersLoadAndOnlySkyOmitsInstances)
    {
        using namespace Hestia;
        for (const std::string_view name : { "DefaultPBR", "Unlit", "Unlit_Inst", "Missing", "UI", "Sprite", "Sky" })
        {
            SCOPED_TRACE(name);
            const auto handle = AssetSystem::Load<MaterialShader>("Shaders/MatShaders/" + std::string(name) + ".matsh");
            const auto* shader = AssetSystem::Get(handle);
            ASSERT_NE(shader, nullptr);
            EXPECT_EQ(shader->UsesInstances(), name != "Sky");
            EXPECT_EQ(shader->GetInstanceLayout().stride, name == "Unlit_Inst" ? 80u : 64u);
        }
    }

    TEST_F(MaterialShaderLoaderTest, LoadsForwardPassAndMergesReflectionAcrossStages)
    {
        // AssetSystem の通常経路でコンパイルし、別表記のロードで同じ Asset を取得
        const auto handle = Hestia::AssetSystem::Load<Hestia::MaterialShader>("Shaders/MatShaders/Unlit.matsh");
        ASSERT_TRUE(handle.IsValid());
        const auto* shader = Hestia::AssetSystem::Get(handle);
        ASSERT_NE(shader, nullptr);
        EXPECT_EQ(shader->GetName(), "Hestia/Unlit");
        EXPECT_EQ(shader->GetHandle().index, handle.index);
        EXPECT_EQ(shader->GetHandle().generation, handle.generation);

        const auto cached = Hestia::AssetSystem::Load<Hestia::MaterialShader>("shaders/matshaders/uNLIT.matsh");
        EXPECT_EQ(cached.index, handle.index);
        EXPECT_EQ(cached.generation, handle.generation);
        EXPECT_EQ(Hestia::AssetSystem::Get(cached), shader);

        // Forward の両 Stage の出力と頂点入力を確認
        const auto passes = shader->GetPasses();
        ASSERT_FALSE(passes.empty());
        const auto& pass = passes.front();
        EXPECT_EQ(pass.info.name, "Unlit");
        EXPECT_EQ(pass.info.renderType, Hestia::RenderType::Forward);
        EXPECT_FALSE(pass.pipeline.vertexShader.empty());
        EXPECT_FALSE(pass.pipeline.pixelShader.empty());

        const auto& streams = pass.pipeline.requiredVertexStreams;
        EXPECT_EQ(streams.size(), 2u);
        EXPECT_EQ(std::ranges::count(streams, Hestia::VertexStream::Position), 1);
        EXPECT_EQ(std::ranges::count(streams, Hestia::VertexStream::PrimaryTexCoord), 1);

        // PS と VS で使う値の配置、未使用の値、SRV インデックスの配置を一つのスキーマから取得
        const auto* tint = shader->FindProperty("_Tint");
        ASSERT_NE(tint, nullptr);
        const auto* color = std::get_if<Color>(&tint->defaultValue);
        ASSERT_NE(color, nullptr);
        EXPECT_FLOAT_EQ(color->r, 1.0f);
        EXPECT_FLOAT_EQ(color->g, 1.0f);
        EXPECT_FLOAT_EQ(color->b, 1.0f);
        EXPECT_FLOAT_EQ(color->a, 1.0f);
        EXPECT_EQ(tint->offset, 0u);
        EXPECT_EQ(tint->size, 16u);

        const auto* scale = shader->FindProperty("_Scale");
        ASSERT_NE(scale, nullptr);
        const auto* scaleDefault = std::get_if<float>(&scale->defaultValue);
        ASSERT_NE(scaleDefault, nullptr);
        EXPECT_FLOAT_EQ(*scaleDefault, 1.0f);
        EXPECT_EQ(scale->offset, 16u);
        EXPECT_EQ(scale->size, 4u);
        EXPECT_GE(shader->GetConstantBufferSize(), 20u);

        const auto* unused = shader->FindProperty("_Unused");
        ASSERT_NE(unused, nullptr);
        const auto* unusedDefault = std::get_if<float>(&unused->defaultValue);
        ASSERT_NE(unusedDefault, nullptr);
        EXPECT_FLOAT_EQ(*unusedDefault, 2.0f);
        EXPECT_EQ(unused->offset, UINT32_MAX);

        const auto* baseMap = shader->FindProperty("_BaseMap");
        ASSERT_NE(baseMap, nullptr);
        EXPECT_TRUE(std::holds_alternative<Hestia::AssetHandle<Hestia::Texture>>(baseMap->defaultValue));
        EXPECT_EQ(baseMap->offset, 24u);
        EXPECT_EQ(baseMap->size, 4u);
    }

    TEST_F(MaterialShaderLoaderTest, ReflectsMoreThanSixteenTextureProperties)
    {
        // 旧上限を超える全 Texture を参照し、未使用として最適化されないようにする
        constexpr uint32_t textureCount = 17;
        std::string source = R"(
MaterialShader "Test/BindlessTextures"
{
    RenderType = Forward;
    Properties
    {
)";
        for (uint32_t index = 0; index < textureCount; ++index)
            source += "        _Map" + std::to_string(index) + " (\"Map\", Texture2D) = \"white\"\n";

        // Common.hlsl を読み込まない Shader でも Texture Property が使えることを確認する
        source += R"(
    }
    Pass "Forward"
    {
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma pixel PSMain
        SamplerState TestSampler : register(s0);

        float4 VSMain(float3 position : POSITION) : SV_Position
        {
            return float4(position, 1.0f);
        }

        float4 PSMain(float4 position : SV_Position) : SV_Target0
        {
            float4 color = 0.0f;
)";
        for (uint32_t index = 0; index < textureCount; ++index)
            source += "            color += _Map" + std::to_string(index) + ".Sample(TestSampler, position.xy);\n";

        source += R"(
            return color;
        }
        HLSL_END
    }
}
)";

        const auto shader = LoadShaderSource(source);
        ASSERT_NE(shader, nullptr);
        ASSERT_EQ(shader->GetProperties().size(), textureCount);

        // すべてのインデックスが PerMaterial 内の独立した 4 バイト領域に配置される
        EXPECT_GE(shader->GetConstantBufferSize(), 4u * textureCount);
        for (uint32_t index = 0; index < textureCount; ++index)
        {
            const auto name = "_Map" + std::to_string(index);
            SCOPED_TRACE(name);
            const auto* property = shader->FindProperty(name);
            ASSERT_NE(property, nullptr);
            EXPECT_TRUE(std::holds_alternative<Hestia::AssetHandle<Hestia::Texture>>(property->defaultValue));
            EXPECT_EQ(property->offset, 4u * index);
            EXPECT_EQ(property->size, 4u);
        }
    }

    TEST_F(MaterialShaderLoaderTest, RequiresOneNormalTangentStreamForEitherOrBothInputs)
    {
        // 同じ Stream を共有する入力を、片方ずつと両方で宣言する
        const auto shader = LoadShaderSource(R"(
MaterialShader "Test/NormalTangent"
{
    RenderType = Forward;

    SHARED_HLSL_BEGIN
    float4 VSNormal(float3 normal : NORMAL) : SV_Position { return float4(normal, 1); }
    float4 VSTangent(float4 tangent : TANGENT) : SV_Position { return tangent; }
    float4 VSBoth(float3 normal : NORMAL, float4 tangent : TANGENT) : SV_Position
    {
        return float4(normal, 0) + tangent;
    }
    float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }
    SHARED_HLSL_END

    Pass "Normal"
    {
        HLSL_BEGIN
        #pragma vertex VSNormal
        #pragma pixel PSMain
        HLSL_END
    }
    Pass "Tangent"
    {
        HLSL_BEGIN
        #pragma vertex VSTangent
        #pragma pixel PSMain
        HLSL_END
    }
    Pass "Both"
    {
        HLSL_BEGIN
        #pragma vertex VSBoth
        #pragma pixel PSMain
        HLSL_END
    }
}
)");

        // どの Pass もバッファの要求は NormalTangent 1件
        ASSERT_NE(shader, nullptr);
        ASSERT_EQ(shader->GetPasses().size(), 3u);
        for (const auto& pass : shader->GetPasses())
        {
            SCOPED_TRACE(pass.info.name);
            EXPECT_EQ(pass.pipeline.requiredVertexStreams,
                std::vector<Hestia::VertexStream>{ Hestia::VertexStream::NormalTangent });
        }
    }

    TEST_F(MaterialShaderLoaderTest, RejectsUnsupportedGBufferBeforeRegistration)
    {
        ExpectRejectedSource(R"(
MaterialShader "Test/Unsupported"
{
    Pass
    {
        RenderType = GBuffer;
        ShadingModel = None;
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma surface SurfaceMain
        float4 VSMain(float3 position : POSITION) : SV_Position { return float4(position, 1); }
        float4 SurfaceMain() : SV_Target { return float4(1, 1, 1, 1); }
        HLSL_END
    }
}
)", "GBuffer Pass compilation is not implemented");
    }

    TEST_F(MaterialShaderLoaderTest, RejectsHlslCompilationFailureBeforeRegistration)
    {
        ExpectRejectedSource(R"(
MaterialShader "Test/Broken"
{
    Pass
    {
        RenderType = Forward;
        HLSL_BEGIN
        #pragma vertex VSMain
        #pragma pixel PSMain
        float4 VSMain(float3 position : POSITION) : SV_Position { return float4(position, 1); }
        float4 PSMain() : SV_Target { return MissingShaderValue; }
        HLSL_END
    }
}
)", "MissingShaderValue");
    }
}
