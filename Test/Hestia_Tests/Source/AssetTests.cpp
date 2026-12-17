/*=============================================================================

 File   : AssetTests.cpp
 Desc   : Asset CPU 公開契約の妥当性、名前、所有権、寿命を検証する。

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
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "API/ECSProcess/TransformAPI.h"
#include "Asset/AssetDB.h"
#include "Asset/AssetLoader.h"
#include "Asset/AssetMetadata.h"
#include "Asset/MaterialShaderParser.h"
#include "Asset/AssetStorage.h"
#include "Asset/AssetSystem.h"
#include "Asset/ModelImporter.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/AssetBrowserCommands.h"
#include "Editor/Command/MaterialCommands.h"
#include "Utility/Include/WinFileSystem.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Graphics/DXMaterialShaderCompiler.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/MeshRenderer.h"
#include "Log/Logger.h"
#include "Log/LogStorage.h"
#include "GameCore/Include/API/GameAssets.h"
#include "Serialize/EntityYamlReader.h"
#include "Transform/EntityHierarchy.h"
#include "Transform/TransformData.h"
#include "Transform/TransformProcess.h"

namespace
{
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
            ASSERT_TRUE(m_database.Initialize(m_assets, BUILTIN_ASSETS_ROOT));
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
        ASSERT_TRUE(m_database.Initialize(m_assets));
        const auto guid = m_database.FindByPath("Before.scene")->m_guid;

        // メタデータ単体が衝突する場合も、元の本体と登録を保つ
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "After.scene.meta", "existing"));
        MoveAssetItemCmd move(m_database, guid, "Before.scene", "After.scene");
        EXPECT_EQ(move.Execute(), EditorCommandResult::Rejected);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Before.scene"));
        EXPECT_FALSE(std::filesystem::exists(m_assets / "After.scene"));
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "Before.scene");

        ASSERT_TRUE(std::filesystem::remove(m_assets / "After.scene.meta"));
        ASSERT_EQ(move.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(m_database.FindByPath("Before.scene"), nullptr);
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "After.scene");
        ASSERT_EQ(move.Undo(), EditorCommandResult::Applied);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "Before.scene.meta"));
        ASSERT_EQ(move.Redo(), EditorCommandResult::Applied);
        EXPECT_TRUE(std::filesystem::exists(m_assets / "After.scene.meta"));
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "After.scene");

        MoveAssetItemCmd renameCase(m_database, guid, "After.scene", "after.scene");
        ASSERT_EQ(renameCase.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "after.scene");
    }

    TEST_F(AssetBrowserFilesTest, CopiesFolderAndRegistersItsModelAfterCopyingDependencies)
    {
        using namespace Hestia;
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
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
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "Sample.scene");
        EXPECT_EQ(m_database.FindByPath("Collection/Body.obj"), nullptr);
        const auto* prefab = m_database.FindByPath("Collection/Body/Body.prefab");
        ASSERT_NE(prefab, nullptr);
        EXPECT_NE(m_database.FindByPath("Collection/Body/Paint.material"), nullptr);

        // 展開済みフォルダを別プロジェクトへコピーしても既存 .meta の GUID を引き継ぐ
        const auto secondRoot = m_root / "SecondAssets";
        ASSERT_TRUE(std::filesystem::create_directory(secondRoot));
        AssetDB second;
        ASSERT_TRUE(second.Initialize(secondRoot, BUILTIN_ASSETS_ROOT));
        DropItemCmd transfer(second, { m_assets / "Collection" }, ".", m_dirty);
        ASSERT_EQ(transfer.Execute(), EditorCommandResult::Applied);
        const auto* transferred = second.FindByGuid(prefab->m_guid);
        ASSERT_NE(transferred, nullptr);
        EXPECT_EQ(transferred->m_path, prefab->m_path);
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
        ASSERT_TRUE(ecs.Initialize());
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_assets / "Existing.scene", "entities: []\n"));
        ASSERT_TRUE(m_database.Initialize(m_assets, BUILTIN_ASSETS_ROOT));
        const auto guid = m_database.FindByPath("Existing.scene")->m_guid;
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
        EXPECT_EQ(m_database.FindByGuid(guid)->m_path, "Existing.scene");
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
        EXPECT_TRUE(database.Initialize(directory));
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
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Body.mesh.meta",
            "type: Mesh\nguid: 6d6f9ad4-a84a-4c20-8382-4e9d2d694948\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Broken.mesh.meta",
            "type: Mesh\nguid: 57393edc-0252-4c83-ba1c-036ab4762f32\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "BadCount.mesh.meta",
            "type: Mesh\nguid: b658b1d6-7928-4d3a-a0b4-b60b561d1501\n"));

        GraphicsSystem graphics;
        AssetSystem assets;
        ASSERT_TRUE(assets.Initialize(&graphics, directory));
        const auto body = AssetSystem::Load<Mesh>("Body.mesh");
        EXPECT_TRUE(body.IsValid());
        if (const auto* mesh = AssetSystem::Get(body))
        {
            EXPECT_EQ(mesh->m_indices.size(), 6u);
            ASSERT_EQ(mesh->m_subMeshes.size(), 2u);
            EXPECT_EQ(mesh->m_subMeshes[1].m_materialSlot, 1u);
        }
        EXPECT_FALSE(AssetSystem::Load<Mesh>("Broken.mesh").IsValid());
        EXPECT_FALSE(AssetSystem::Load<Mesh>("BadCount.mesh").IsValid());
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

        std::filesystem::path m_directory;
        Hestia::GraphicsSystem m_graphics;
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
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));

        // Shaderから継承した既定値と、ファイル側の上書きを同じMaterialから取得する
        const auto handle = AssetSystem::Load<Material>("Valid.material");
        const auto* material = AssetSystem::Get(handle);
        ASSERT_NE(material, nullptr);
        ASSERT_NE(material->GetShader(), nullptr);
        const auto* roughness = material->GetShader()->FindProperty("_Roughness");
        ASSERT_NE(roughness, nullptr);
        EXPECT_EQ(roughness->m_displayName, "Surface Roughness");
        ASSERT_TRUE(roughness->m_range);
        EXPECT_FLOAT_EQ((*roughness->m_range)[0], 0.1f);
        EXPECT_FLOAT_EQ((*roughness->m_range)[1], 0.9f);
        EXPECT_FLOAT_EQ(material->GetColor("_Color").r, 0.25f);
        EXPECT_FLOAT_EQ(material->GetFloat("_Roughness"), 0.5f);
        EXPECT_FALSE(material->GetTexture("_Albedo").IsValid());
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Material>(AssetSystem::GetReference(handle))), material);

        EXPECT_FALSE(AssetSystem::Load<Material>("Invalid.material").IsValid());
        EXPECT_FALSE(AssetSystem::Load<Material>("MissingTexture.material").IsValid());
    }

    TEST_F(MaterialAssetTest, SavesOverridesToAnAvailablePathAndKeepsTheGuidOnOverwrite)
    {
        using namespace Hestia;
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));
        auto* shader = AssetSystem::Get(AssetSystem::Load<MaterialShader>("Shader.matsh"));
        ASSERT_NE(shader, nullptr);
        auto material = std::make_unique<Material>();
        material->SetShader(shader);
        ASSERT_TRUE(material->SetColor("_Color", Color{ 0.25f, 0.75f, 0.5f, 1.0f }));
        const Matrix3x3 matrix{ 1, 0, 0, 5, 1, 0, 0, 7, 1 };
        ASSERT_TRUE(material->SetMatrix3x3("_Matrix", matrix));
        const auto runtime = AssetSystem::Register<Material>("paint", material.release());
        ASSERT_TRUE(runtime.IsValid());

        // 同名のメタデータを保護し、空き名で登録されたMaterialをすぐにロードする
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "paint.material.meta", "existing metadata"));
        const auto path = AssetSystem::Save(runtime);
        ASSERT_TRUE(path);
        EXPECT_EQ(*path, "paint_1.material");
        EXPECT_FALSE(std::filesystem::exists(m_directory / "paint.material"));
        std::filesystem::remove(m_directory / "paint.material.meta");
        const auto loaded = AssetSystem::Load<Material>(*path);
        const auto* restored = AssetSystem::Get(loaded);
        ASSERT_NE(restored, nullptr);
        EXPECT_FLOAT_EQ(restored->GetColor("_Color").g, 0.75f);
        EXPECT_FLOAT_EQ(restored->GetMatrix3x3("_Matrix").m[1][0], 5.0f);
        EXPECT_FLOAT_EQ(restored->GetMatrix3x3("_Matrix").m[2][1], 7.0f);
        EXPECT_FLOAT_EQ(restored->GetFloat("_Roughness"), 0.5f);
        EXPECT_FALSE(AssetSystem::Save(runtime, *path));

        // 既定値をYAMLへ固定せず、上書き後も同じ参照で再起動時に復元できる
        std::ifstream file(m_directory / *path, std::ios::binary);
        const std::string yaml((std::istreambuf_iterator<char>(file)), {});
        file.close();
        EXPECT_EQ(yaml.find("_Roughness"), std::string::npos);
        const auto ref = AssetSystem::GetReference(loaded);
        ASSERT_TRUE(ref);
        ASSERT_TRUE(AssetSystem::Get(loaded)->SetFloat("_Roughness", 0.75f));
        EXPECT_EQ(AssetSystem::Save(loaded), path);
        m_assets.Finalize();
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));
        const auto reopened = AssetSystem::Load<Material>(*path);
        const auto* updated = AssetSystem::Get(reopened);
        ASSERT_NE(updated, nullptr);
        EXPECT_EQ(AssetSystem::GetReference(reopened), ref);
        EXPECT_FLOAT_EQ(updated->GetFloat("_Roughness"), 0.75f);
    }

    TEST_F(MaterialAssetTest, SavesLoadedValueByGuidAfterRename)
    {
        using namespace Hestia;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material", MATERIAL_HEADER));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(m_directory / "Body.material.meta",
            "type: Material\nguid: b1a29e9b-c024-4aa0-9000-2d425a26b33e\n"));
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));
        auto& database = m_assets.GetDatabase();
        const auto* entry = database.FindByPath("Body.material");
        ASSERT_NE(entry, nullptr);
        const auto guid = entry->m_guid;
        EXPECT_FALSE(AssetSystem::Save(guid));

        // 改名後に現在のパスを引き直し、ディスクの旧値ではなく編集済みの実体を保存する
        auto* material = AssetSystem::Get(AssetSystem::Load<Material>(guid));
        ASSERT_NE(material, nullptr);
        ASSERT_TRUE(material->SetFloat("_Roughness", 0.75f));
        MoveAssetItemCmd rename(database, guid, "Body.material", "Renamed.material");
        ASSERT_EQ(rename.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(AssetSystem::Save(guid), std::optional<std::string>("Renamed.material"));
        m_assets.Finalize();
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));
        const auto* restored = AssetSystem::Get(AssetSystem::Load<Material>(guid));
        ASSERT_NE(restored, nullptr);
        EXPECT_FLOAT_EQ(restored->GetFloat("_Roughness"), 0.75f);
        EXPECT_FALSE(std::filesystem::exists(m_directory / "Body.material"));
    }

    TEST_F(MaterialAssetTest, MaterialHistoryMergesDragAndRestoresPropertiesRemovedByShader)
    {
        using namespace Hestia;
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
        ASSERT_TRUE(m_assets.Initialize(&m_graphics, m_directory));
        const auto handle = AssetSystem::Load<Material>("Body.material");
        auto* material = AssetSystem::Get(handle);
        ASSERT_NE(material, nullptr);
        const auto* original = material->GetShader();
        ASSERT_NE(original, nullptr);
        ASSERT_TRUE(material->SetColor("_Color", Color{ 0.25f, 0.5f, 0.75f, 1.0f }));
        const auto guid = AssetSystem::GetReference(handle);
        const auto* alternate = m_assets.GetDatabase().FindByPath("Alternate.matsh");
        ASSERT_NE(alternate, nullptr);

        EditorCommandHistory commands;
        std::vector<AssetGuid> changes;
        const auto onChange = [&changes](AssetGuid changed) { changes.push_back(changed); };
        const auto property = Material::MakePropertyID("_Roughness");
        for (const float value : { 0.6f, 0.8f })
        {
            commands.EnqueueMaterialEdit(std::make_unique<SetMaterialPropertyCmd>(guid, property, value), 1);
            commands.ApplyPending(onChange);
        }
        commands.EnqueueMaterialEdit(std::make_unique<SetMaterialShaderCmd>(guid, alternate->m_guid));
        commands.ApplyPending(onChange);
        ASSERT_NE(material->GetShader(), original);
        ASSERT_EQ(material->GetShader()->FindProperty("_Roughness"), nullptr);

        // 旧 Shader 固有の値を復元してから、ドラッグ全体を一度で取り消す
        commands.RequestUndo();
        commands.ApplyPending(onChange);
        ASSERT_EQ(material->GetShader(), original);
        EXPECT_FLOAT_EQ(material->GetFloat("_Roughness"), 0.8f);
        commands.RequestUndo();
        commands.ApplyPending(onChange);
        EXPECT_FLOAT_EQ(material->GetFloat("_Roughness"), 0.5f);
        EXPECT_FALSE(commands.CanUndo());
        commands.RequestRedo();
        commands.RequestRedo();
        commands.ApplyPending(onChange);
        EXPECT_EQ(material->GetShader()->GetName(), "Tests/Alternate");
        EXPECT_FLOAT_EQ(material->GetColor("_Color").r, 0.25f);
        EXPECT_EQ(changes, std::vector<AssetGuid>(7, guid));
    }

    TEST(Prefab, ExposesTheInstantiatedMeshChildThroughTransform)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaPrefabChildren-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(directory);
        const auto source = directory / "Triangle.obj";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(source,
            "mtllib Triangle.mtl\no Triangle\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
            "usemtl Red\nf 1 2 3\nusemtl Green\nf 2 4 3\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Triangle.mtl",
            "newmtl Red\nKd 1 0 0\nnewmtl Green\nKd 0 1 0\n"));

        GraphicsSystem graphics;
        AssetSystem assets;
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
        ASSERT_TRUE(assets.Initialize(&graphics, directory, BUILTIN_ASSETS_ROOT));
        ASSERT_TRUE(ModelImporter::Import(source, assets.GetDatabase()));
        EXPECT_FALSE(ModelImporter::Import(source, assets.GetDatabase()));
        const auto mesh = AssetSystem::Load<Mesh>("Triangle/Triangle.mesh");
        EXPECT_TRUE(mesh.IsValid());
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Mesh>(AssetSystem::GetReference(mesh))), AssetSystem::Get(mesh));
        const auto root = ECSSystem::Instantiate(AssetSystem::Load<Prefab>("Triangle/Triangle.prefab"));
        ASSERT_TRUE(root.IsValid());

        // 展開後の直属の子から描画対象を見つけ、破棄予約後の一覧から外れることを確認する
        const auto transform = TransformAPIImpl::CreateAPI();
        ASSERT_NE(transform.GetChildren, nullptr);
        const auto children = transform.GetChildren(root);
        ASSERT_EQ(children.size(), 1u);
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(children.front());
        ASSERT_NE(renderer, nullptr);
        EXPECT_NE(renderer->m_mesh, nullptr);
        ASSERT_TRUE(renderer->m_mesh);
        EXPECT_EQ(renderer->m_mesh->m_subMeshes.size(), 2u);
        EXPECT_EQ(renderer->m_materials.size(), 2u);
        ECSSystem::DestroyEntity(children.front());
        EXPECT_TRUE(transform.GetChildren(root).empty());

        ASSERT_TRUE(std::filesystem::remove(source));
        ASSERT_TRUE(std::filesystem::remove(directory / "Triangle.mtl"));
        ASSERT_TRUE(std::filesystem::is_regular_file(directory / "Triangle/Triangle.mesh.meta"));
        const auto meshGuid = AssetSystem::GetReference(mesh);
        std::filesystem::rename(directory / "Triangle/Triangle.mesh", directory / "Moved.mesh");
        std::filesystem::rename(directory / "Triangle/Triangle.mesh.meta", directory / "Moved.mesh.meta");
        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        assets.Finalize();
        ASSERT_TRUE(assets.Initialize(&graphics, directory, BUILTIN_ASSETS_ROOT));
        const auto reopened = ECSSystem::Instantiate(AssetSystem::Load<Prefab>("Triangle/Triangle.prefab"));
        ASSERT_TRUE(reopened.IsValid());
        const auto moved = AssetSystem::Load<Mesh>("Moved.mesh");
        ASSERT_TRUE(moved.IsValid());
        EXPECT_EQ(AssetSystem::GetReference(moved), meshGuid);
        ASSERT_EQ(transform.GetChildren(reopened).size(), 1u);
        EXPECT_EQ(ECSSystem::GetComponent<MeshRenderer>(transform.GetChildren(reopened).front())->m_mesh,
            AssetSystem::Get(moved));
        std::filesystem::remove_all(directory);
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
        ASSERT_TRUE(ecs.Initialize());
        ASSERT_TRUE(database.Initialize(directory, BUILTIN_ASSETS_ROOT));

        EXPECT_FALSE(ModelImporter::Import(invalid, database));
        EXPECT_FALSE(std::filesystem::exists(directory / "Invalid"));
        EXPECT_TRUE(std::filesystem::is_regular_file(invalid));
        ASSERT_TRUE(ModelImporter::Import(source, database));
        const auto* first = database.FindByPath("Model/Body.mesh");
        const auto* second = database.FindByPath("Model/body_2.mesh");
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        EXPECT_NE(first->m_guid, second->m_guid);
        std::filesystem::remove_all(directory);
    }

    TEST(Prefab, SavesLoadsAndInstantiatesIndependentHierarchies)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaPrefab-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(directory);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(directory / "Triangle.obj",
            "o Triangle\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));

        GraphicsSystem graphics;
        AssetSystem assets;
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
        ASSERT_TRUE(assets.Initialize(&graphics, directory, BUILTIN_ASSETS_ROOT));
        ASSERT_TRUE(ModelImporter::Import(directory / "Triangle.obj", assets.GetDatabase()));
        const auto model = AssetSystem::Load<Prefab>("Triangle/Triangle.prefab");
        const auto root = ECSSystem::Instantiate(model);
        ASSERT_TRUE(root.IsValid());
        const auto& children = ECSSystem::GetComponent<TransformHierarchy>(root)->m_children;
        ASSERT_EQ(children.size(), 1u);
        const auto child = children.front();
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(child);
        ASSERT_TRUE(renderer && renderer->m_mesh);
        const auto meshRef = AssetSystem::GetReference(renderer->m_mesh->m_handle);
        ASSERT_TRUE(meshRef);
        ECSSystem::GetComponent<Name>(child)->m_value = "Saved Triangle";
        ASSERT_TRUE(TransformProcess::SetLocalTRS(*ECSSystem::GetComponent<Transform>(child),
            *ECSSystem::GetComponent<TransformHierarchy>(child), Vector3(4, 5, 6),
            Quaternion::Identity(), Vector3::One()));

        const auto snapshot = ECSSystem::SaveEntity(root);
        ASSERT_TRUE(snapshot);
        const auto saved = AssetSystem::Save(*snapshot, "Saved");
        ASSERT_TRUE(saved);
        EXPECT_EQ(*saved, "Saved.prefab");
        EXPECT_TRUE(AssetSystem::Load<Prefab>(*saved).IsValid());
        ECSSystem::DestroyEntity(root);
        ECSSystem::EndFrame();
        assets.Finalize();
        ASSERT_TRUE(assets.Initialize(&graphics, directory, BUILTIN_ASSETS_ROOT));

        const auto handle = AssetSystem::Load<Prefab>("Saved.prefab");
        const auto* prefab = AssetSystem::Get(handle);
        ASSERT_NE(prefab, nullptr);
        EXPECT_EQ(prefab->m_name, "Saved");
        const auto first = ECSSystem::Instantiate(*prefab);
        const auto second = ECSSystem::Instantiate(handle, Vector3(1, 2, 3),
            Quaternion(0, 1, 0, 0), Vector3(2, 2, 2));
        ASSERT_TRUE(first.IsValid() && second.IsValid());
        EXPECT_NE(first, second);
        const auto& firstChildren = ECSSystem::GetComponent<TransformHierarchy>(first)->m_children;
        const auto& secondChildren = ECSSystem::GetComponent<TransformHierarchy>(second)->m_children;
        ASSERT_EQ(firstChildren.size(), 1u);
        ASSERT_EQ(secondChildren.size(), 1u);
        EXPECT_NE(firstChildren.front(), secondChildren.front());
        for (const auto instance : { first, second })
        {
            const auto restored = ECSSystem::GetComponent<TransformHierarchy>(instance)->m_children.front();
            EXPECT_EQ(ECSSystem::GetComponent<TransformHierarchy>(restored)->m_parent, instance);
            EXPECT_EQ(ECSSystem::GetComponent<Name>(restored)->m_value, "Saved Triangle");
            EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Transform>(restored)->m_localPosition.x, 4.0f);
            const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(restored);
            ASSERT_TRUE(restoredRenderer && restoredRenderer->m_mesh);
            EXPECT_EQ(AssetSystem::GetReference(restoredRenderer->m_mesh->m_handle), meshRef);
        }
        EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Transform>(first)->m_localPosition.x, 0.0f);
        const auto* overrideTransform = ECSSystem::GetComponent<Transform>(second);
        EXPECT_FLOAT_EQ(overrideTransform->m_localPosition.x, 1.0f);
        EXPECT_FLOAT_EQ(overrideTransform->m_localRotation.y, 1.0f);
        EXPECT_FLOAT_EQ(overrideTransform->m_localScale.x, 2.0f);

        std::filesystem::remove_all(directory);
    }

    TEST(Prefab, RestoresMissingMeshAndMaterialAsEmptyReferences)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaMissingAssets-" + std::to_string(GetCurrentProcessId()));
        ASSERT_TRUE(std::filesystem::create_directory(directory));
        GraphicsSystem graphics;
        AssetSystem assets;
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
        ASSERT_TRUE(assets.Initialize(&graphics, directory, BUILTIN_ASSETS_ROOT));

        const auto cube = AssetSystem::GetReference(AssetSystem::Load<Mesh>("Cube"));
        ASSERT_TRUE(cube);
        const auto missingMesh = AssetMetadata::ParseGuid("3aba726e-bf73-4ff6-8701-4141668a2129");
        const auto missingMaterial = AssetMetadata::ParseGuid("3aba726e-bf73-4ff6-8701-4141668a2130");
        Prefab prefab;
        const std::vector<SerializedComponent> hierarchy{
            { "Hestia::Name", {} }, { "Hestia::Tag", {} }, { "Hestia::Layer", {} },
            { "Hestia::Transform", {} }, { "Hestia::TransformCache", {} }, { "Hestia::TransformHierarchy", {} }
        };
        prefab.m_root.m_components = hierarchy;
        prefab.m_root.m_components.push_back({ "Hestia::MeshRenderer", {
            { "mesh", SerializedValue{ cube } },
            { "materials", SerializeDetail::ToSerializedValue(std::vector{ missingMaterial, AssetGuid{} }) }
        } });
        prefab.m_root.m_children.resize(1);
        prefab.m_root.m_children.front().m_components = hierarchy;
        prefab.m_root.m_children.front().m_components.push_back({ "Hestia::MeshRenderer", {
            { "mesh", SerializedValue{ missingMesh } }
        } });
        const auto instance = ECSSystem::Instantiate(prefab);
        ASSERT_TRUE(instance.IsValid());
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(instance);
        ASSERT_TRUE(renderer);
        ASSERT_EQ(renderer->m_materials.size(), 2u);
        EXPECT_EQ(renderer->m_materials[0], nullptr);
        EXPECT_EQ(renderer->m_materials[1], nullptr);

        const auto snapshot = ECSSystem::SaveEntity(instance);
        ASSERT_TRUE(snapshot);
        ASSERT_EQ(snapshot->m_children.size(), 1u);
        const auto readRenderer = [](const auto& entity)
        {
            return std::ranges::find(entity.m_components, "Hestia::MeshRenderer", &SerializedComponent::m_typeName);
        };
        const auto savedRenderer = readRenderer(*snapshot);
        ASSERT_NE(savedRenderer, snapshot->m_components.end());
        EXPECT_EQ(SerializeDetail::FromSerializedValue<std::vector<AssetGuid>>(
            savedRenderer->m_fields.at("materials")), (std::vector<AssetGuid>(2)));
        const auto& child = snapshot->m_children.front();
        const auto savedChildRenderer = readRenderer(child);
        ASSERT_NE(savedChildRenderer, child.m_components.end());
        EXPECT_FALSE(std::get<AssetGuid>(savedChildRenderer->m_fields.at("mesh").m_value));

        // 代替Materialも永続参照にならず、保存したスロットは未設定のまま復元される
        const auto path = AssetSystem::Save(*snapshot, "EmptyReferences");
        ASSERT_TRUE(path);
        const auto reopened = ECSSystem::Instantiate(AssetSystem::Load<Prefab>(*path));
        ASSERT_TRUE(reopened.IsValid());
        const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(reopened);
        ASSERT_NE(restoredRenderer, nullptr);
        ASSERT_EQ(restoredRenderer->m_materials.size(), 2u);
        EXPECT_EQ(restoredRenderer->m_materials[0], nullptr);
        const auto children = TransformAPIImpl::CreateAPI().GetChildren(reopened);
        ASSERT_EQ(children.size(), 1u);
        const auto* restoredChild = ECSSystem::GetComponent<MeshRenderer>(children.front());
        ASSERT_NE(restoredChild, nullptr);
        EXPECT_EQ(restoredChild->m_mesh, nullptr);
        std::filesystem::remove_all(directory);
    }

    TEST(AssetDB, FindsSceneAndNestedScriptWithStableGuids)
    {
        const auto root = std::filesystem::temp_directory_path() /
            ("HestiaAssetDB-SceneScript-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(root / "Actors");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Main.scene", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Actors" / "Spin.cpp", ""));

        Hestia::AssetDB db;
        ASSERT_TRUE(db.Initialize(root));
        const auto* scene = db.FindByPath("Main.scene");
        const auto* script = db.FindByPath("Actors/Spin.cpp");
        EXPECT_NE(scene, nullptr);
        EXPECT_NE(script, nullptr);
        if (scene && script)
        {
            const auto sceneGuid = scene->m_guid;
            const auto scriptGuid = script->m_guid;
            EXPECT_NE(sceneGuid, scriptGuid);
            ASSERT_TRUE(db.Initialize(root));
            EXPECT_EQ(db.FindByGuid(sceneGuid), db.FindByPath("Main.scene"));
            EXPECT_EQ(db.FindByGuid(scriptGuid), db.FindByPath("Actors/Spin.cpp"));
        }
        EXPECT_TRUE(std::filesystem::exists(root / "Main.scene.meta"));
        EXPECT_TRUE(std::filesystem::exists(root / "Actors" / "Spin.cpp.meta"));
        std::filesystem::remove_all(root);
    }

    TEST(AssetDB, RejectsUnknownMetadataVersionBeforeCreatingMissingMetadata)
    {
        const auto root = std::filesystem::temp_directory_path() /
            ("HestiaAssetDB-Version-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(root);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "A.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Z.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Z.png.meta",
            "version: 2\ntype: Texture\nguid: 94b2374d-0a87-420d-9e11-16dcacbde2fd\n"));

        Hestia::AssetDB db;
        EXPECT_FALSE(db.Initialize(root));
        EXPECT_FALSE(std::filesystem::exists(root / "A.png.meta"));
        std::filesystem::remove_all(root);
    }

    TEST(SceneSerialization, RoundTripsMultipleRootsActiveStateAndChildScript)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaScene-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(directory);
        GraphicsSystem graphics;
        AssetSystem assets;
        ASSERT_TRUE(assets.Initialize(&graphics, directory));
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
        const auto parent = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto other = ECSSystem::CreateEntity();
        ECSSystem::GetComponent<TransformHierarchy>(parent)->m_children.push_back(child);
        ECSSystem::GetComponent<TransformHierarchy>(child)->m_parent = parent;
        ASSERT_TRUE(ECSSystem::SetActive(child, false));
        ECSSystem::GetComponent<Name>(other)->m_value = "Second root";
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(child);
        auto* renderer = ECSSystem::GetComponent<MeshRenderer>(child);
        ASSERT_NE(renderer, nullptr);
        renderer->m_mesh = AssetSystem::Get(AssetSystem::Load<Mesh>("Cube"));
        ASSERT_NE(renderer->m_mesh, nullptr);
        const AssetGuid guid{ { 8, 1 } };
        const SerializedScriptsByEntity scripts{ { child, { { guid, { { "m_speed", SerializedValue{ 4.25 } } } } } } };
        auto first = ECSSystem::SaveEntity(parent, scripts);
        auto second = ECSSystem::SaveEntity(other);
        ASSERT_TRUE(first && second);
        const std::array roots{ std::move(*first), std::move(*second) };

        const auto path = directory / "Saved.scene";
        ASSERT_TRUE(AssetSystem::Save(roots, "Saved.scene"));
        ASSERT_NE(assets.GetDatabase().FindByPath("Saved.scene"), nullptr);

        // キャッシュを初期化し直し、Sceneの参照だけから組み込みMeshを生成できるようにする
        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        assets.Finalize();
        ASSERT_TRUE(assets.Initialize(&graphics, directory));
        auto loaded = EntityYamlReader::LoadScene(path);
        ASSERT_TRUE(loaded);
        ASSERT_EQ(loaded->size(), 2u);
        EXPECT_TRUE(loaded->at(0).m_active);
        ASSERT_EQ(loaded->at(0).m_children.size(), 1u);
        const auto& savedChild = loaded->at(0).m_children.front();
        EXPECT_FALSE(savedChild.m_active);
        ASSERT_EQ(savedChild.m_scripts.size(), 1u);
        EXPECT_EQ(savedChild.m_scripts.front().m_guid, guid);
        EXPECT_EQ(savedChild.m_scripts.front().m_fields.at("m_speed"), (SerializedValue{ 4.25 }));
        EXPECT_FALSE(savedChild.m_source.IsValid());
        EXPECT_TRUE(loaded->at(1).m_children.empty());

        std::vector<SceneScriptAttachment> restoredScripts;
        ASSERT_TRUE(ECSSystem::InstantiateScene(*loaded, restoredScripts));
        ASSERT_EQ(restoredScripts.size(), 1u);
        const auto* restoredRenderer = ECSSystem::GetComponent<MeshRenderer>(restoredScripts.front().m_entity);
        ASSERT_TRUE(restoredRenderer && restoredRenderer->m_mesh);
        const auto* restoredMesh = restoredRenderer->m_mesh;
        const auto cubeRef = AssetMetadata::ParseGuid("e9bba8da-8941-4ec8-9b7a-90ff8eee3708");
        EXPECT_EQ(AssetSystem::GetReference(restoredMesh->m_handle), cubeRef);
        EXPECT_EQ(AssetSystem::Get(AssetSystem::Load<Mesh>("Cube")), restoredMesh);
        std::filesystem::remove_all(directory);
    }

    TEST(SceneSerialization, RoundTripsStaticTagsAndNormalizesDynamicBranches)
    {
        using namespace Hestia;
        const auto directory = std::filesystem::temp_directory_path() /
            ("HestiaStaticScene-" + AssetMetadata::FormatGuid(AssetMetadata::GenerateGuid()));
        std::filesystem::create_directories(directory);
        GraphicsSystem graphics;
        AssetSystem assets;
        ASSERT_TRUE(assets.Initialize(&graphics, directory));
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());

        const auto root = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, root, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetStatic(child, true));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));
        const auto snapshot = ECSSystem::SaveEntity(root);
        ASSERT_TRUE(snapshot);
        const std::array roots{ *snapshot };
        ASSERT_TRUE(AssetSystem::Save(roots, "Static.scene"));

        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        auto loaded = EntityYamlReader::LoadScene(directory / "Static.scene");
        ASSERT_TRUE(loaded);
        ASSERT_EQ(loaded->size(), 1u);
        ASSERT_EQ(loaded->front().m_children.size(), 1u);
        auto& savedChild = loaded->front().m_children.front();
        const auto tag = std::ranges::find(savedChild.m_components, "Hestia::StaticTag",
            &SerializedComponent::m_typeName);
        ASSERT_NE(tag, savedChild.m_components.end());
        EXPECT_TRUE(tag->m_fields.empty());

        std::vector<SceneScriptAttachment> scripts;
        InstantiatedEntityHierarchies restored;
        ASSERT_TRUE(ECSSystem::InstantiateScene(*loaded, scripts, {}, &restored));
        ASSERT_EQ(restored.m_entities.size(), 3u);
        EXPECT_TRUE(ECSSystem::IsStatic(restored.m_entities[0]));
        EXPECT_TRUE(ECSSystem::IsStatic(restored.m_entities[1]));
        EXPECT_FALSE(ECSSystem::IsStatic(restored.m_entities[2]));

        // Dynamic親の下にStaticの子孫が残る保存データも、リンク構築後に正規化される
        std::erase_if(loaded->front().m_components,
            [](const SerializedComponent& component) { return component.m_typeName == "Hestia::StaticTag"; });
        ASSERT_EQ(savedChild.m_children.size(), 1u);
        savedChild.m_children.front().m_components.emplace_back("Hestia::StaticTag");
        ASSERT_TRUE(ECSSystem::InstantiateScene(*loaded, scripts, {}, &restored));
        ASSERT_EQ(restored.m_entities.size(), 3u);
        for (const auto entity : restored.m_entities)
            EXPECT_FALSE(ECSSystem::IsStatic(entity));

        const Prefab prefab{ {}, "Static", loaded->front() };
        const auto instance = ECSSystem::Instantiate(prefab);
        ASSERT_TRUE(instance.IsValid());
        const auto hierarchy = EntityHierarchy::GetAllHierarchy(instance);
        ASSERT_EQ(hierarchy.size(), 3u);
        for (const auto entity : hierarchy)
            EXPECT_FALSE(ECSSystem::IsStatic(entity));

        std::filesystem::remove_all(directory);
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
        ASSERT_TRUE(ecs.Initialize());
        EXPECT_FALSE(EntityYamlReader::LoadScene(path));
        std::filesystem::remove(path);
    }

    Hestia::Mesh MakeValidMesh()
    {
        Hestia::Mesh mesh;
        mesh.m_positions.resize(3);
        mesh.m_indices = { 0, 1, 2 };
        return mesh;
    }

    struct TrackedAsset
    {
        explicit TrackedAsset(int* destroyedCount)
            : m_destroyedCount(destroyedCount)
        {
        }

        ~TrackedAsset()
        {
            ++*m_destroyedCount;
        }

        Hestia::AssetHandle<TrackedAsset> m_handle;
        int* m_destroyedCount;
    };

    TEST(AssetHandle, DefaultIsInvalidAndGenerationDoesNotDefineValidity)
    {
        Hestia::AssetHandle<Hestia::Mesh> handle;
        EXPECT_FALSE(handle.IsValid());

        handle.m_index = 0;
        EXPECT_TRUE(handle.IsValid());
        EXPECT_EQ(handle.m_generation, 0u);
    }

    TEST(TextureDesc, RequiresPositiveDimensionsAndOneMip)
    {
        Hestia::TextureDesc desc;
        EXPECT_FALSE(desc.IsValid());

        desc.m_width = 1;
        desc.m_height = 1;
        EXPECT_TRUE(desc.IsValid());

        desc.m_width = 0;
        EXPECT_FALSE(desc.IsValid());

        desc.m_width = 1;
        desc.m_mipLevels = 2;
        EXPECT_FALSE(desc.IsValid());

        desc.m_mipLevels = 1;
        desc.m_format = static_cast<Hestia::TextureFormat>(99);
        EXPECT_FALSE(desc.IsValid());
    }

    TEST(Mesh, RequiresPositionsAndIndices)
    {
        Hestia::Mesh mesh;
        EXPECT_FALSE(mesh.IsValid());

        mesh.m_positions.resize(3);
        EXPECT_FALSE(mesh.IsValid());

        mesh.m_indices = { 0, 1, 2 };
        EXPECT_TRUE(mesh.IsValid());
    }

    TEST(Mesh, OptionalStreamsMustMatchPositionsAndIndicesMustBeInRange)
    {
        Hestia::Mesh mesh = MakeValidMesh();
        EXPECT_TRUE(mesh.IsValid());

        mesh.m_normalTangents.resize(2);
        EXPECT_FALSE(mesh.IsValid());

        mesh.m_normalTangents.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.m_primaryTexCoords.resize(2);
        EXPECT_FALSE(mesh.IsValid());
        mesh.m_primaryTexCoords.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.m_colors.resize(4);
        EXPECT_FALSE(mesh.IsValid());
        mesh.m_colors.resize(3);
        EXPECT_TRUE(mesh.IsValid());

        mesh.m_indices.back() = 3;
        EXPECT_FALSE(mesh.IsValid());
    }

    TEST(AssetDB, GeneratesMetadataAndFindsTheSameAssetByPathAndGuid)
    {
        const auto root = std::filesystem::temp_directory_path()
            / ("HestiaAssetDB-Generate-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(root);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.PNG", ""));

        Hestia::AssetDB db;
        ASSERT_TRUE(db.Initialize(root));
        EXPECT_TRUE(std::filesystem::exists(root / "One.PNG.meta"));
        const auto* texture = db.FindByPath("one.png");
        ASSERT_NE(texture, nullptr);
        EXPECT_EQ(texture->m_type, Hestia::AssetType::Texture);
        EXPECT_EQ(texture->m_path, "One.PNG");
        const auto guid = texture->m_guid;
        EXPECT_EQ(db.FindByGuid(guid), texture);

        ASSERT_TRUE(db.Initialize(root));
        EXPECT_EQ(db.FindByPath("One.PNG"), db.FindByGuid(guid));
        EXPECT_NE(db.FindByGuid(guid), nullptr);
        EXPECT_EQ(db.FindByPath("missing.png"), nullptr);

        std::filesystem::remove(root / "One.PNG.meta");
        std::filesystem::remove(root / "One.PNG");
        std::filesystem::remove(root);
    }

    TEST(AssetDB, RejectsInvalidMetadataAndDuplicateGuids)
    {
        const auto root = std::filesystem::temp_directory_path()
            / ("HestiaAssetDB-Invalid-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directory(root);
        constexpr std::string_view validMeta =
            "type: Texture\nguid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572\n";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "One.png.meta", validMeta));

        Hestia::AssetDB db;
        ASSERT_TRUE(db.Initialize(root));
        const auto* existing = db.FindByPath("One.png");
        ASSERT_NE(existing, nullptr);

        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png", ""));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png.meta", validMeta));
        EXPECT_FALSE(db.Initialize(root));
        EXPECT_EQ(db.FindByPath("One.png"), existing);

        ASSERT_NO_FATAL_FAILURE(WriteAssetFile(root / "Two.png.meta", "type: [\n"));
        EXPECT_FALSE(db.Initialize(root));
        EXPECT_EQ(db.FindByPath("Two.png"), nullptr);

        std::filesystem::remove(root / "Two.png.meta");
        std::filesystem::remove(root / "Two.png");
        std::filesystem::remove(root / "One.png.meta");
        std::filesystem::remove(root / "One.png");
        std::filesystem::remove(root);
    }

    TEST(AssetStorage, ReturnsStableBorrowedAddressAndChecksGeneration)
    {
        Hestia::AssetStorage<Hestia::Mesh> storage;
        auto firstAsset = std::make_unique<Hestia::Mesh>(MakeValidMesh());
        Hestia::Mesh* expectedAddress = firstAsset.get();

        const auto first = storage.Register("Primary", std::move(firstAsset));
        ASSERT_TRUE(first.IsValid());
        ASSERT_EQ(storage.Get(first), expectedAddress);
        EXPECT_EQ(first.m_index, 0u);
        EXPECT_EQ(first.m_generation, 1u);

        for (uint32_t index = 0; index < 64; ++index)
        {
            auto asset = std::make_unique<Hestia::Mesh>(MakeValidMesh());
            ASSERT_TRUE(storage.Register("Mesh" + std::to_string(index), std::move(asset)).IsValid());
        }

        EXPECT_EQ(storage.Get(first), expectedAddress);

        auto stale = first;
        ++stale.m_generation;
        EXPECT_EQ(storage.Get(stale), nullptr);
    }

    TEST(AssetStorage, FindsNamesWithoutAsciiCaseAndRejectsInvalidRegistration)
    {
        Hestia::AssetStorage<Hestia::Mesh> storage;
        const auto handle = storage.Register(
            "StaticMesh", std::make_unique<Hestia::Mesh>(MakeValidMesh()));

        ASSERT_TRUE(handle.IsValid());
        const auto found = storage.Find("sTaTiCmEsH");
        EXPECT_EQ(found.m_index, handle.m_index);
        EXPECT_EQ(found.m_generation, handle.m_generation);
        EXPECT_FALSE(storage.Find("Missing").IsValid());
        EXPECT_FALSE(storage.Register("", std::make_unique<Hestia::Mesh>(MakeValidMesh())).IsValid());
        EXPECT_FALSE(storage.Register("NoAsset", nullptr).IsValid());
        EXPECT_FALSE(storage.Contains(""));
        EXPECT_FALSE(storage.Contains("NoAsset"));
    }

    TEST(AssetStorage, ConsumesRejectedAssetsAndOwnsAcceptedAssetsUntilDestruction)
    {
        int destroyedCount = 0;
        {
            Hestia::AssetStorage<TrackedAsset> storage;
            const auto accepted = storage.Register(
                "Tracked", std::make_unique<TrackedAsset>(&destroyedCount));
            ASSERT_TRUE(accepted.IsValid());
            EXPECT_EQ(destroyedCount, 0);

            EXPECT_FALSE(storage.Register(
                "tRaCkEd", std::make_unique<TrackedAsset>(&destroyedCount)).IsValid());
            EXPECT_EQ(destroyedCount, 1);

            EXPECT_FALSE(storage.Register(
                "", std::make_unique<TrackedAsset>(&destroyedCount)).IsValid());
            EXPECT_EQ(destroyedCount, 2);

            EXPECT_FALSE(storage.Register("Null", nullptr).IsValid());
            EXPECT_EQ(destroyedCount, 2);
            EXPECT_NE(storage.Get(accepted), nullptr);
        }

        EXPECT_EQ(destroyedCount, 3);
    }

    TEST(AssetSystem, AllowsOneInactiveGraphicsAndRetainsMeshAfterUploadFailure)
    {
        Hestia::GraphicsSystem graphics;
        Hestia::AssetSystem system;
        ASSERT_TRUE(system.Initialize(&graphics, TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT));

        EXPECT_FALSE(Hestia::AssetSystem::Register<Hestia::Mesh>(
            "Shaders/MatShaders/Unlit.matsh", new Hestia::Mesh(MakeValidMesh())).IsValid());
        EXPECT_FALSE(Hestia::AssetSystem::Register<Hestia::Texture>(
            "ManualTexture", new Hestia::Texture()).IsValid());
        EXPECT_FALSE(Hestia::AssetSystem::Register<Hestia::Mesh>(
            "InvalidThenValid", new Hestia::Mesh()).IsValid());
        EXPECT_TRUE(Hestia::AssetSystem::Register<Hestia::Mesh>(
            "InvalidThenValid", new Hestia::Mesh(MakeValidMesh())).IsValid());

        Hestia::AssetHandle<Hestia::Mesh> handle =
            Hestia::AssetSystem::Register<Hestia::Mesh>("StaticMesh", new Hestia::Mesh(MakeValidMesh()));
        ASSERT_TRUE(handle.IsValid());
        ASSERT_NE(Hestia::AssetSystem::Get<Hestia::Mesh>(handle), nullptr);

        const auto cached = Hestia::AssetSystem::Load<Hestia::Mesh>("sTaTiCmEsH");
        EXPECT_EQ(cached.m_index, handle.m_index);
        EXPECT_EQ(cached.m_generation, handle.m_generation);

        auto invalidIndex = handle;
        invalidIndex.m_index = UINT32_MAX;
        EXPECT_EQ(Hestia::AssetSystem::Get<Hestia::Mesh>(invalidIndex), nullptr);
        EXPECT_EQ(Hestia::AssetSystem::Get<Hestia::Mesh>({ 1024, 1 }), nullptr);

        auto stale = handle;
        ++stale.m_generation;
        EXPECT_EQ(Hestia::AssetSystem::Get<Hestia::Mesh>(stale), nullptr);

        system.Finalize();
        EXPECT_EQ(Hestia::AssetSystem::Get<Hestia::Mesh>(handle), nullptr);
    }

    TEST(AssetSystem, GeneratesAndCachesBuiltinMeshesOnFirstLoad)
    {
        Hestia::GraphicsSystem graphics;
        Hestia::AssetSystem system;
        ASSERT_TRUE(system.Initialize(&graphics, TEST_ASSETS_ROOT));

        EXPECT_FALSE(Hestia::AssetSystem::Register<Hestia::Mesh>(
            "cUbE", new Hestia::Mesh(MakeValidMesh())).IsValid());

        const auto cube = Hestia::AssetSystem::Load<Hestia::Mesh>("cUbE");
        ASSERT_TRUE(cube.IsValid());
        EXPECT_EQ(Hestia::AssetSystem::Load<Hestia::Mesh>("Cube").m_index, cube.m_index);
        const auto* cubeMesh = Hestia::AssetSystem::Get(cube);
        ASSERT_NE(cubeMesh, nullptr);
        EXPECT_EQ(cubeMesh->m_positions.size(), 24u);
        EXPECT_EQ(cubeMesh->m_indices.size(), 36u);

        const auto plane = Hestia::AssetSystem::Load<Hestia::Mesh>("Plane");
        const auto* planeMesh = Hestia::AssetSystem::Get(plane);
        ASSERT_NE(planeMesh, nullptr);
        EXPECT_EQ(planeMesh->m_positions.size(), 121u);
        EXPECT_EQ(planeMesh->m_indices.size(), 600u);
        EXPECT_FLOAT_EQ(planeMesh->m_positions[1].m_position[0] -
            planeMesh->m_positions[0].m_position[0], 1.0f);

        const auto quad = Hestia::AssetSystem::Load<Hestia::Mesh>("Quad");
        const auto* quadMesh = Hestia::AssetSystem::Get(quad);
        ASSERT_NE(quadMesh, nullptr);
        EXPECT_EQ(quadMesh->m_positions.size(), 4u);
        EXPECT_EQ(quadMesh->m_indices.size(), 6u);

        const auto sphere = Hestia::AssetSystem::Load<Hestia::Mesh>("Sphere");
        const auto* sphereMesh = Hestia::AssetSystem::Get(sphere);
        ASSERT_NE(sphereMesh, nullptr);
        EXPECT_EQ(sphereMesh->m_positions.size(), 153u);
        EXPECT_EQ(sphereMesh->m_indices.size(), 768u);
        for (const auto& vertex : sphereMesh->m_positions)
        {
            const auto& position = vertex.m_position;
            const float radius = std::sqrt(
                position[0] * position[0] + position[1] * position[1] + position[2] * position[2]);
            EXPECT_NEAR(radius, 1.0f, 0.00001f);
        }

        // 名前と永続参照で同じHandleを引き、組み込み間でGUIDが重複しないことを確認する
        std::vector<Hestia::AssetGuid> guids;
        for (const auto handle : { cube, plane, quad, sphere })
        {
            const auto ref = Hestia::AssetSystem::GetReference(handle);
            ASSERT_TRUE(ref);
            EXPECT_EQ(std::ranges::find(guids, ref), guids.end());
            guids.push_back(ref);
            const auto reloaded = Hestia::AssetSystem::Load<Hestia::Mesh>(ref);
            EXPECT_EQ(reloaded.m_index, handle.m_index);
            EXPECT_EQ(reloaded.m_generation, handle.m_generation);
        }
    }

    TEST(AssetSystem, RejectsNullGraphicsAndSecondActiveInstance)
    {
        Hestia::AssetSystem first;
        EXPECT_FALSE(first.Initialize(nullptr, TEST_ASSETS_ROOT));

        Hestia::GraphicsSystem graphics;
        ASSERT_TRUE(first.Initialize(&graphics, TEST_ASSETS_ROOT));

        Hestia::AssetSystem second;
        EXPECT_FALSE(second.Initialize(&graphics, TEST_ASSETS_ROOT));

        first.Finalize();
        EXPECT_TRUE(second.Initialize(&graphics, TEST_ASSETS_ROOT));
        second.Finalize();
    }

    class MaterialShaderLoaderTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            // GPU を起動せず、ロード時の診断を同期的に確認
            ASSERT_TRUE(m_logStorage.Initialize(16));
            m_logStorage.Open();
            ASSERT_TRUE(m_logger.Initialize(&m_logStorage));
            ASSERT_TRUE(m_assets.Initialize(&m_graphics, TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT));
        }

        void TearDown() override
        {
            m_assets.Finalize();
            m_logger.Finalize();
            m_logStorage.Close();
            m_logStorage.Finalize();

            if (!m_tempDirectory.empty())
            {
                std::filesystem::remove(m_tempDirectory / "Shader.matsh");
                std::filesystem::remove(m_tempDirectory);
            }
        }

        void WriteShaderSource(std::string_view source, std::string& sourcePath)
        {
            const auto directory = std::filesystem::temp_directory_path()
                / ("HestiaMaterialShaderTests-" + std::to_string(GetCurrentProcessId()));
            ASSERT_TRUE(std::filesystem::create_directory(directory));
            m_tempDirectory = directory;
            const auto path = m_tempDirectory / "Shader.matsh";
            std::ofstream file(path, std::ios::binary);
            file << source;
            file.close();
            ASSERT_TRUE(file.good());

            const auto utf8Path = path.u8string();
            sourcePath.assign(utf8Path.begin(), utf8Path.end());
        }

        void ExpectRejectedSource(std::string_view source, std::string_view diagnostic)
        {
            std::string sourcePath;
            ASSERT_NO_FATAL_FAILURE(WriteShaderSource(source, sourcePath));

            // ディスクに用意したShaderをLoaderへ直接渡す
            EXPECT_FALSE(Hestia::AssetLoader<Hestia::MaterialShader>{}.Load(
                Hestia::AssetMetadata::ParseGuid("18f898be-8721-4ee2-a30e-7386a2bb9c2b"), sourcePath).IsValid());

            // 意図した失敗経路を確認してから、通常のAssetパスから正常なファイルをロード
            std::vector<Hestia::LogEntry> entries;
            m_logStorage.TransferPending(16);
            m_logStorage.Drain(entries, 16);
            EXPECT_TRUE(std::any_of(entries.begin(), entries.end(), [diagnostic](const auto& entry)
            {
                return entry.m_level == Hestia::LogLevel::Error
                    && entry.m_message.find(diagnostic) != std::string::npos;
            })) << diagnostic;

            const auto valid = Hestia::AssetSystem::Load<Hestia::MaterialShader>("Shaders/MatShaders/Unlit.matsh");
            const auto* shader = Hestia::AssetSystem::Get(valid);
            ASSERT_NE(shader, nullptr);
            EXPECT_EQ(shader->GetName(), "Hestia/Unlit");
        }

        Hestia::GraphicsSystem m_graphics;
        Hestia::AssetSystem m_assets;
        Hestia::LogStorage m_logStorage;
        Hestia::Logger m_logger;
        std::filesystem::path m_tempDirectory;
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
        ASSERT_EQ(parsed.m_instanceFields.size(), 3u);
        EXPECT_EQ(parsed.m_instanceFields[0].m_name, "enabled");
        EXPECT_TRUE(std::get<bool>(parsed.m_instanceFields[0].m_defaultValue));
        EXPECT_EQ(std::get<Vector3>(parsed.m_instanceFields[1].m_defaultValue), Vector3::Zero());
        EXPECT_EQ(std::get<int32_t>(parsed.m_instanceFields[2].m_defaultValue), -2);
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
        EXPECT_TRUE(compiled.m_usesInstances);
        const auto& layout = compiled.m_instanceLayout;
        ASSERT_EQ(layout.m_stride, 120u); // 64 + 4 + 12 + 36 + 4
        ASSERT_EQ(layout.m_fields.size(), 4u);
        EXPECT_EQ(layout.m_fields[1].m_offset, 68u);
        EXPECT_EQ(layout.m_fields[2].m_offset, 80u);
        EXPECT_EQ(layout.m_fields[2].m_size, 36u);
        EXPECT_EQ(layout.m_fields[3].m_offset, 116u);
        ASSERT_EQ(layout.m_defaultTemplate.size(), 120u);
        const auto readFloat = [&](std::size_t offset)
        {
            float value = 0;
            std::memcpy(&value, layout.m_defaultTemplate.data() + offset, sizeof(value));
            return value;
        };
        uint32_t enabled = 0;
        std::memcpy(&enabled, layout.m_defaultTemplate.data() + 64, sizeof(enabled));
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
        ASSERT_EQ(compiled.m_passes.size(), 2u);
        for (std::size_t index = 0; index < compiled.m_passes.size(); ++index)
        {
            const auto& pipeline = compiled.m_passes[index].m_pipeline;
            checkSignature(pipeline.m_vertexShader, true, index == 0);
            checkSignature(pipeline.m_pixelShader, false, index == 0);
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
            EXPECT_EQ(shader->GetInstanceLayout().m_stride, name == "Unlit_Inst" ? 80u : 64u);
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
        EXPECT_EQ(shader->GetHandle().m_index, handle.m_index);
        EXPECT_EQ(shader->GetHandle().m_generation, handle.m_generation);

        const auto cached = Hestia::AssetSystem::Load<Hestia::MaterialShader>("shaders/matshaders/uNLIT.matsh");
        EXPECT_EQ(cached.m_index, handle.m_index);
        EXPECT_EQ(cached.m_generation, handle.m_generation);
        EXPECT_EQ(Hestia::AssetSystem::Get(cached), shader);

        // Forward の両 Stage の出力と頂点入力を確認
        const auto passes = shader->GetPasses();
        ASSERT_FALSE(passes.empty());
        const auto& pass = passes.front();
        EXPECT_EQ(pass.m_info.m_name, "Unlit");
        EXPECT_EQ(pass.m_info.m_renderType, Hestia::RenderType::Forward);
        EXPECT_FALSE(pass.m_pipeline.m_vertexShader.empty());
        EXPECT_FALSE(pass.m_pipeline.m_pixelShader.empty());

        const auto& streams = pass.m_pipeline.m_requiredVertexStreams;
        EXPECT_EQ(streams.size(), 2u);
        EXPECT_EQ(std::ranges::count(streams, Hestia::VertexStream::Position), 1);
        EXPECT_EQ(std::ranges::count(streams, Hestia::VertexStream::PrimaryTexCoord), 1);

        // PS と VS で使う値の配置、未使用の値、SRV インデックスの配置を一つのスキーマから取得
        const auto* tint = shader->FindProperty("_Tint");
        ASSERT_NE(tint, nullptr);
        const auto* color = std::get_if<Color>(&tint->m_defaultValue);
        ASSERT_NE(color, nullptr);
        EXPECT_FLOAT_EQ(color->r, 1.0f);
        EXPECT_FLOAT_EQ(color->g, 1.0f);
        EXPECT_FLOAT_EQ(color->b, 1.0f);
        EXPECT_FLOAT_EQ(color->a, 1.0f);
        EXPECT_EQ(tint->m_offset, 0u);
        EXPECT_EQ(tint->m_size, 16u);

        const auto* scale = shader->FindProperty("_Scale");
        ASSERT_NE(scale, nullptr);
        const auto* scaleDefault = std::get_if<float>(&scale->m_defaultValue);
        ASSERT_NE(scaleDefault, nullptr);
        EXPECT_FLOAT_EQ(*scaleDefault, 1.0f);
        EXPECT_EQ(scale->m_offset, 16u);
        EXPECT_EQ(scale->m_size, 4u);
        EXPECT_GE(shader->GetConstantBufferSize(), 20u);

        const auto* unused = shader->FindProperty("_Unused");
        ASSERT_NE(unused, nullptr);
        const auto* unusedDefault = std::get_if<float>(&unused->m_defaultValue);
        ASSERT_NE(unusedDefault, nullptr);
        EXPECT_FLOAT_EQ(*unusedDefault, 2.0f);
        EXPECT_EQ(unused->m_offset, UINT32_MAX);

        const auto* baseMap = shader->FindProperty("_BaseMap");
        ASSERT_NE(baseMap, nullptr);
        EXPECT_TRUE(std::holds_alternative<Hestia::AssetHandle<Hestia::Texture>>(baseMap->m_defaultValue));
        EXPECT_EQ(baseMap->m_offset, 24u);
        EXPECT_EQ(baseMap->m_size, 4u);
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

        std::string sourcePath;
        ASSERT_NO_FATAL_FAILURE(WriteShaderSource(source, sourcePath));
        const auto handle = Hestia::AssetLoader<Hestia::MaterialShader>{}.Load(
            Hestia::AssetMetadata::ParseGuid("18f898be-8721-4ee2-a30e-7386a2bb9c2b"), sourcePath);
        ASSERT_TRUE(handle.IsValid());
        const auto* shader = Hestia::AssetSystem::Get(handle);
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
            EXPECT_TRUE(std::holds_alternative<Hestia::AssetHandle<Hestia::Texture>>(property->m_defaultValue));
            EXPECT_EQ(property->m_offset, 4u * index);
            EXPECT_EQ(property->m_size, 4u);
        }
    }

    TEST_F(MaterialShaderLoaderTest, RequiresOneNormalTangentStreamForEitherOrBothInputs)
    {
        // 同じ Stream を共有する入力を、片方ずつと両方で宣言する
        std::string sourcePath;
        ASSERT_NO_FATAL_FAILURE(WriteShaderSource(R"(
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
)", sourcePath));

        // どの Pass もバッファの要求は NormalTangent 1件
        const auto handle = Hestia::AssetLoader<Hestia::MaterialShader>{}.Load(
            Hestia::AssetMetadata::ParseGuid("18f898be-8721-4ee2-a30e-7386a2bb9c2b"), sourcePath);
        ASSERT_TRUE(handle.IsValid());
        const auto* shader = Hestia::AssetSystem::Get(handle);
        ASSERT_NE(shader, nullptr);
        ASSERT_EQ(shader->GetPasses().size(), 3u);
        for (const auto& pass : shader->GetPasses())
        {
            SCOPED_TRACE(pass.m_info.m_name);
            EXPECT_EQ(pass.m_pipeline.m_requiredVertexStreams,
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

    TEST(AssetAPI, UnboundGameFacadeFailsSafely)
    {
        EXPECT_FALSE(HestiaGame::Assets::Load<HestiaGame::Mesh>("AnyMesh").IsValid());
        EXPECT_FALSE(HestiaGame::Assets::Load<HestiaGame::Texture>(Hestia::AssetGuid{}).IsValid());
        EXPECT_FALSE(HestiaGame::Material{}.SetFloat("Roughness", 1.0f));
    }
}
