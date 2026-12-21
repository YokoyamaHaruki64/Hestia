/*=============================================================================

 File   : GameRuntimeTests.cpp
 Desc   : GameRuntime、Script、World の公開契約を検証する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/AssetAPI.h"
#include "Engine/Include/API/LogAPI.h"
#include "Engine/Include/ECSProcess/Transform/TransformProcess.h"
#include "Engine/Include/Editor/Command/EditorCommandHistory.h"
#include "Engine/Include/Editor/Command/EntityHierarchyCommands.h"
#include "Engine/Include/Editor/Command/AssetBrowserCommands.h"
#include "Engine/Include/Editor/Command/EntityEditCommands.h"
#include "Engine/Include/Editor/Command/SetComponentPropertyCmd.h"
#include "Engine/Include/API/SceneAPI.h"
#include "Engine/Include/Asset/AssetMetadata.h"
#include "Engine/Include/Asset/AssetSystem.h"
#include "Engine/Include/ECS/Component.h"
#include "Engine/Include/ECS/ECSSystem.h"
#include "Engine/Include/Editor/EditorState.h"
#include "GameCore/Include/ECSFacade/MeshRenderer.h"
#include "GameCore/Include/ECSFacade/Transform.h"
#include "Engine/Include/Graphics/GraphicsSystem.h"
#include "Engine/Include/Job/JobSystem.h"
#include "Engine/Include/ECSComponents/Rendering/MeshRenderer.h"
#include "Engine/Include/ECSProcess/Rendering/MeshRendererProcess.h"
#include "Engine/Include/Input/InputSystem.h"
#include "Engine/Include/API/TimeAPI.h"
#include "Engine/Include/Time/TimeSystem.h"
#include "Engine/Include/Scene/SceneSystem.h"
#include "Engine/Include/Serialize/EntitySnapshot.h"
#include "Engine/Include/Serialize/EntityYamlReader.h"
#include "Engine/Include/ECSComponents/Transform/TransformData.h"
#include "GameCore/Include/Facade/GameInput.h"
#include "GameCore/Include/Facade/GameScene.h"
#include "GameCore/Include/Facade/GameTime.h"
#include "GameCore/Include/Runtime/World.h"

namespace
{
    using Hestia::ECSSystem;
    using Hestia::EntityHandle;
    using Hestia::InputSystem;
    using Hestia::SceneSystem;
    using HestiaGame::Input;
    using HestiaGame::Key;
    using HestiaGame::Time;
    using HestiaGame::World;

    // 破棄予約後も EndFrame までは実体が残る。全 Entity が持つ Name を読めるかで実体の有無を確かめる
    bool IsEntityAllocated(EntityHandle entity)
    {
        return ECSSystem::GetComponent<Hestia::Name>(entity) != nullptr;
    }

    struct LifecycleScript
    {
        std::vector<std::string_view>* events;

        void OnEnable(EntityHandle) { events->push_back("enable"); }
        void OnDisable(EntityHandle) { events->push_back("disable"); }
        void OnStart(EntityHandle) { events->push_back("start"); }
        void FixedUpdate(EntityHandle) { events->push_back("fixed"); }
        void Update(EntityHandle) { events->push_back("update"); }
        void LateUpdate(EntityHandle) { events->push_back("late"); }
        void OnDestroy(EntityHandle) { events->push_back("destroy"); }
    };

    struct SpawnScript
    {
        EntityHandle target;
        EntityHandle victim;
        std::vector<std::string_view>* events;

        void FixedUpdate(EntityHandle self)
        {
            EXPECT_TRUE(World::AddScript<LifecycleScript>(target, events));
            EXPECT_TRUE(World::RemoveScript<LifecycleScript>(victim));
            EXPECT_TRUE(World::RemoveScript<SpawnScript>(self));
            events->push_back("spawned");
        }
    };

    struct ValueScript
    {
        int value;
        int valueAtStart = -1;
        int updates = 0;
        int* destroyCount = nullptr;

        void OnStart(EntityHandle) { valueAtStart = value; }
        void Update(EntityHandle) { ++updates; }
        void OnDestroy(EntityHandle)
        {
            if (destroyCount)
                ++*destroyCount;
        }

        Hestia::ScriptFieldValue ReadValue() const
        {
            return { "m_value", Hestia::InspectorFieldKind::Default, { Hestia::InspectorMode::Hide },
                Hestia::SerializedValue{ static_cast<int64_t>(value) } };
        }
    };

    struct UnregisteredScript
    {
    };

    struct RelocationScript
    {
        RelocationScript(int value, int& constructions) noexcept
            : value(value), constructions(&constructions)
        {
        }

        RelocationScript(RelocationScript&& other) noexcept
            : value(other.value), constructions(other.constructions)
        {
            ++*constructions;
        }

        RelocationScript& operator=(RelocationScript&&) noexcept = default;

        int value;
        int* constructions;
    };

    struct ReactivateScript
    {
        std::vector<std::string_view>* events;

        void OnDisable(EntityHandle self)
        {
            events->push_back("reactivating");
            EXPECT_TRUE(World::SetActive(self, true));
        }
        void OnEnable(EntityHandle) { events->push_back("reactivated"); }
    };

    struct DisableOnStartScript
    {
        int starts = 0;
        int updates = 0;

        void OnStart(EntityHandle self)
        {
            ++starts;
            EXPECT_TRUE(World::SetScriptEnabled<DisableOnStartScript>(self, false));
        }
        void Update(EntityHandle) { ++updates; }
    };

    struct DestroyScript
    {
        EntityHandle next;
        std::vector<EntityHandle>* destroyed;

        void Update(EntityHandle) { ADD_FAILURE() << "Destroy-reserved script was updated"; }

        void OnDestroy(EntityHandle self)
        {
            EXPECT_TRUE(IsEntityAllocated(self));
            destroyed->push_back(self);
            if (next.IsValid())
                World::DestroyEntity(next);
        }
    };

    class GameRuntimeTests : public testing::Test
    {
    protected:
        void SetUp() override
        {
            m_timeSystem.Initialize();
            m_time = Hestia::CreateTimeAPI(m_timeSystem);
            m_ecs.Initialize({ 1024 });

            // Engine が Runtime に渡すものと同じ API で、描画環境なしに境界を検証する
            m_entityAPI = ECSSystem::CreateEntityAPI();
            m_logAPI = Hestia::CreateLogAPI();
            m_assetAPI = Hestia::CreateAssetAPI();
            m_sceneAPI = Hestia::CreateSceneAPI();
            m_inputAPI = Hestia::CreateInputAPI();
            m_engineAPI = Hestia::GameEngineAPI{ .time = &m_time, .entity = &m_entityAPI,
                .ecsProcess = &m_ecs.GetProcessAPI(), .log = &m_logAPI, .asset = &m_assetAPI,
                .scene = &m_sceneAPI, .input = &m_inputAPI };
            m_runtimeAPI = GetGameRuntimeAPI();
            ASSERT_NE(m_runtimeAPI, nullptr);
            m_runtime = HestiaGame::Detail::GameRuntime::Create(&m_engineAPI, []
            {
                return World::RegisterScript<ReactivateScript>({ { 1, 0 } }) &&
                    World::RegisterScript<SpawnScript>({ { 2, 0 } }) &&
                    World::RegisterScript<LifecycleScript>({ { 3, 0 } }) &&
                    World::RegisterScript<DisableOnStartScript>({ { 4, 0 } }) &&
                    World::RegisterScript<ValueScript>({ { 5, 0 } }, "ValueScript",
                        [](const void* instance, std::string_view name) -> std::optional<Hestia::ScriptFieldValue>
                        {
                            return name == "m_value" ?
                                std::optional{ static_cast<const ValueScript*>(instance)->ReadValue() } : std::nullopt;
                        },
                        [](const void* instance)
                        {
                            return std::vector{ static_cast<const ValueScript*>(instance)->ReadValue() };
                        },
                        [](void* instance, std::string_view name, const Hestia::SerializedValue& value)
                        {
                            const auto* number = std::get_if<int64_t>(&value.value);
                            if (name != "m_value" || !number)
                                return false;
                            static_cast<ValueScript*>(instance)->value = static_cast<int>(*number);
                            return true;
                        }) &&
                    World::RegisterScript<RelocationScript>({ { 6, 0 } }) &&
                    World::RegisterScript<DestroyScript>({ { 7, 0 } });
            });
            ASSERT_NE(m_runtime, nullptr);

            // Engine と同じく、Runtime の生存中だけ保存と複製に使う Script の照会を接続する
            Hestia::EntitySnapshot::BindScriptAttachmentQuery(m_runtime, m_runtimeAPI->QueryAttachedScripts);
        }

        void TearDown() override
        {
            // 照会を外してから Runtime を破棄し、Runtime が借用する System を後から終了する
            Hestia::EntitySnapshot::BindScriptAttachmentQuery(nullptr, nullptr);
            if (m_runtime != nullptr)
                m_runtimeAPI->Destroy(m_runtime);
            SceneSystem::Finalize();
            InputSystem::Reset();
            m_ecs.Finalize();
            m_timeSystem.Finalize();
        }

        void EndFrame()
        {
            m_runtimeAPI->EndFrame(m_runtime);
            ECSSystem::EndFrame();
        }

        ECSSystem m_ecs;
        Hestia::TimeSystem m_timeSystem;
        Hestia::TimeAPI m_time;
        Hestia::EntityAPI m_entityAPI;
        Hestia::LogAPI m_logAPI;
        Hestia::AssetAPI m_assetAPI;
        Hestia::SceneAPI m_sceneAPI;
        Hestia::InputAPI m_inputAPI;
        Hestia::GameEngineAPI m_engineAPI;
        const Hestia::GameRuntimeAPI* m_runtimeAPI = nullptr;
        void* m_runtime = nullptr;
        std::vector<std::string_view> m_events;
        std::vector<EntityHandle> m_destroyed;
    };

    /// @brief 空の一時フォルダを Asset ルートにして、Scene の保存と切り替えを検証する
    /// @note GPU へ転送する Asset は読まないため、Graphics は起動しない
    class GameRuntimeSceneTests : public GameRuntimeTests
    {
    protected:
        void SetUp() override
        {
            GameRuntimeTests::SetUp();
            if (HasFatalFailure())
                return;

            // 前回の失敗で残ったフォルダを消してから、空の Asset ルートを作る
            std::error_code ignored;
            std::filesystem::remove_all(m_directory, ignored);
            ASSERT_TRUE(std::filesystem::create_directories(m_directory));
            m_assets.Initialize(m_directory);
        }

        void TearDown() override
        {
            // Runtime と ECS を終了してから Asset を解放し、一時フォルダを消す
            GameRuntimeTests::TearDown();
            m_assets.Finalize();
            std::error_code ignored;
            std::filesystem::remove_all(m_directory, ignored);
        }

        const std::filesystem::path m_directory = std::filesystem::temp_directory_path() /
            ("HestiaGameRuntimeScene-" + std::to_string(GetCurrentProcessId()));
        Hestia::AssetSystem m_assets;
    };

    TEST(GameRuntimeAPI, RejectsMissingRequiredEngineAPIs)
    {
        const auto* api = GetGameRuntimeAPI();
        ASSERT_NE(api, nullptr);
        Hestia::GameEngineAPI incomplete{};
        EXPECT_EQ(api->Create(nullptr), nullptr);
        EXPECT_EQ(api->Create(&incomplete), nullptr);
    }

    TEST_F(GameRuntimeSceneTests, OpenSceneSavesToItsLatestAssetPath)
    {
        using namespace Hestia;
        auto& database = m_assets.GetDatabase();

        // 復元済み Scene の上書き保存を予約した後で改名する
        ASSERT_TRUE(SceneSystem::SaveScene("Original.scene"));
        ASSERT_TRUE(SceneSystem::SerializeScene());
        ASSERT_TRUE(SceneSystem::LoadScene("Original.scene"));
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        const auto guid = SceneSystem::GetLastSavedSceneGuid();
        const auto entity = World::CreateEntity();
        ASSERT_TRUE(World::SetName(entity, "Survives rename"));
        EndFrame();
        ASSERT_TRUE(SceneSystem::SaveScene());

        MoveAssetItemCmd rename(database, guid, "Original.scene", "Moved.scene");
        ASSERT_EQ(rename.Execute(), EditorCommandResult::Applied);
        EXPECT_EQ(SceneSystem::GetCurrentScenePath(), "Moved.scene");
        EXPECT_EQ(SceneSystem::GetCurrentSceneName(), "Moved");
        EXPECT_TRUE(ECSSystem::IsLive(entity));
        ASSERT_TRUE(SceneSystem::SerializeScene());
        EXPECT_FALSE(std::filesystem::exists(m_directory / "Original.scene"));

        ASSERT_TRUE(SceneSystem::LoadScene("Moved.scene"));
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_TRUE(World::FindFirstEntityByName("Survives rename").IsValid());
        EXPECT_EQ(SceneSystem::GetLastSavedSceneGuid(), guid);
    }

    TEST_F(GameRuntimeSceneTests, SceneSaveCanReloadImmediatelyAndReplacesTheWorld)
    {
        const auto& database = m_assets.GetDatabase();

        const auto original = World::CreateEntity();
        ASSERT_TRUE(World::SetName(original, "Saved spinner"));
        ASSERT_TRUE(World::SetTag(original, "Spinner"));
        ASSERT_TRUE(World::AddScript<ValueScript>(original, 42));
        EndFrame();
        ASSERT_TRUE(SceneSystem::SaveScene());
        ASSERT_TRUE(SceneSystem::SaveScene());
        ASSERT_TRUE(SceneSystem::SerializeScene());
        EXPECT_EQ(SceneSystem::GetLastSavedScenePath(), "NewScene.scene");
        ASSERT_NE(database.FindByPath("NewScene.scene"), nullptr);
        ASSERT_TRUE(World::SetName(original, "Unsaved change"));
        ASSERT_TRUE(World::SetTag(original, "UnsavedTag"));
        ASSERT_TRUE(SceneSystem::SerializeScene());

        // 保存後に追加したScriptも、旧Entityの実体がある間に終了する
        ASSERT_TRUE(World::AddScript<DestroyScript>(original, EntityHandle{}, &m_destroyed));
        EndFrame();
        ASSERT_TRUE(SceneSystem::LoadScene("Missing.scene"));
        ASSERT_TRUE(SceneSystem::LoadScene("NewScene.scene"));
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_EQ(SceneSystem::GetCurrentScenePath(), "NewScene.scene");
        EXPECT_EQ(m_destroyed, (std::vector<EntityHandle>{ original }));
        EXPECT_FALSE(IsEntityAllocated(original));
        const auto restored = World::FindFirstEntityByName("Saved spinner");
        ASSERT_TRUE(restored.IsValid());
        EXPECT_EQ(World::FindEntitiesByTag("Spinner"), (std::vector<EntityHandle>{ restored }));
        EXPECT_TRUE(World::FindEntitiesByTag("UnsavedTag").empty());
        ASSERT_TRUE(World::GetScript<ValueScript>(restored));
        EXPECT_EQ(World::GetScript<ValueScript>(restored)->value, 42);
        EXPECT_EQ(World::GetScript<ValueScript>(restored)->valueAtStart, 42);

        // ファイルを読み直し、未登録の型と未知フィールドを次回保存まで保持する
        // Script は値を含めず型の参照だけで書き出し、読み直した Script を型の既定値で始める
        const auto attachments = Hestia::EntitySnapshot::QueryScriptAttachments(std::span{ &restored, 1 });
        ASSERT_TRUE(attachments);
        auto current = Hestia::EntitySnapshot::Capture(restored, *attachments);
        ASSERT_TRUE(current);
        ASSERT_EQ(current->scripts.size(), 1u);
        current->active = false;
        const Hestia::AssetGuid missingGuid{ { 90, 1 } };
        current->scripts.front().fields.emplace("m_unknown", Hestia::SerializedValue{ 3.5 });
        current->scripts.push_back({ missingGuid, { { "m_removed", Hestia::SerializedValue{ true } } } });
        ASSERT_TRUE(Hestia::AssetSystem::Save(std::span<const Hestia::SerializedEntity>{ &*current, 1 }, "NewScene.scene"));
        ASSERT_TRUE(SceneSystem::LoadScene("NewScene.scene"));
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_FALSE(IsEntityAllocated(restored));
        const auto reopened = World::FindFirstEntityByName("Saved spinner");
        ASSERT_TRUE(reopened.IsValid());
        EXPECT_FALSE(World::IsActive(reopened));
        EXPECT_EQ(SceneSystem::GetMissingScriptGuids(reopened), (std::vector<Hestia::AssetGuid>{ missingGuid }));
        const auto script = World::GetScript<ValueScript>(reopened);
        ASSERT_TRUE(script);
        EXPECT_EQ(script->valueAtStart, 0);
        ASSERT_TRUE(SceneSystem::SaveScene());
        ASSERT_TRUE(SceneSystem::SerializeScene());
        const auto saved = Hestia::EntityYamlReader::LoadSceneSnapshot(m_directory / "NewScene.scene");
        ASSERT_TRUE(saved);
        ASSERT_EQ(saved->roots.size(), 1u);
        const auto& scripts = saved->roots.front().scripts;
        ASSERT_EQ(scripts.size(), 2u);
        EXPECT_FALSE(scripts[0].fields.contains("m_value"));
        EXPECT_EQ(scripts[0].fields.at("m_unknown"), (Hestia::SerializedValue{ 3.5 }));
        EXPECT_EQ(scripts[1].guid, missingGuid);
        EXPECT_EQ(scripts[1].fields.at("m_removed"), (Hestia::SerializedValue{ true }));

        // 切り替えに失敗した場合は、今の Scene と Entity を残す
        EXPECT_FALSE(SceneSystem::LoadScene("../Saved.scene"));
        ASSERT_TRUE(SceneSystem::LoadScene("Missing.scene"));
        EXPECT_FALSE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_EQ(SceneSystem::GetCurrentScenePath(), "NewScene.scene");
        EXPECT_TRUE(ECSSystem::IsLive(reopened));
    }

    TEST_F(GameRuntimeSceneTests, ExposesCurrentSceneAfterDeferredSwitch)
    {
        using HestiaGame::Scene;
        const auto& database = m_assets.GetDatabase();
        const std::span<const Hestia::SerializedEntity> roots;
        ASSERT_TRUE(Hestia::AssetSystem::Save(roots, "Maps/Hub.scene"));
        ASSERT_TRUE(Hestia::AssetSystem::Save(roots, "Maps/Final.Level.scene"));

        // 初回の復元が完了してから名前とパスを取得できる
        EXPECT_TRUE(Scene::GetCurrentSceneName().empty());
        EXPECT_TRUE(Scene::GetCurrentScenePath().empty());
        ASSERT_TRUE(Scene::LoadScene("Maps/./Hub.scene"));
        EXPECT_TRUE(Scene::GetCurrentSceneName().empty());
        EXPECT_TRUE(Scene::GetCurrentScenePath().empty());
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_EQ(Scene::GetCurrentSceneName(), "Hub");
        EXPECT_EQ(Scene::GetCurrentScenePath(), "Maps/Hub.scene");

        // 無効な要求を拒否し、有効な要求の処理までは現在の Scene を返す
        ASSERT_TRUE(Scene::LoadScene("Maps/Final.Level.scene"));
        EXPECT_FALSE(Scene::LoadScene("../Outside.scene"));
        EXPECT_FALSE(Scene::LoadScene("Maps/Final.Level.prefab"));
        EXPECT_EQ(Scene::GetCurrentSceneName(), "Hub");
        EXPECT_EQ(Scene::GetCurrentScenePath(), "Maps/Hub.scene");
        ASSERT_TRUE(SceneSystem::CheckScene(database, *m_runtimeAPI, m_runtime));
        EXPECT_EQ(Scene::GetCurrentSceneName(), "Final.Level");
        EXPECT_EQ(Scene::GetCurrentScenePath(), "Maps/Final.Level.scene");
    }

    TEST_F(GameRuntimeTests, InputKeepsBothTransitionsForAShortTap)
    {
        // 更新前に押して離したキーも、両方の遷移を Game 側から取得できる
        InputSystem::KeyboardHook(WM_KEYDOWN, 'W', 0);
        InputSystem::KeyboardHook(WM_KEYUP, 'W', 0);
        EXPECT_FALSE(Input::KeyHold(Key::W));
        EXPECT_TRUE(Input::KeyDown(Key::W));
        EXPECT_TRUE(Input::KeyRelease(Key::W));
        InputSystem::EndFrame();
        EXPECT_FALSE(Input::KeyDown(Key::W));
        EXPECT_FALSE(Input::KeyRelease(Key::W));

        // フレームをまたいだ押下とオートリピートは遷移扱いにしない
        InputSystem::KeyboardHook(WM_KEYDOWN, 'W', 0);
        InputSystem::EndFrame();
        InputSystem::KeyboardHook(WM_KEYDOWN, 'W', 0x40000001);
        EXPECT_TRUE(Input::KeyHold(Key::W));
        EXPECT_FALSE(Input::KeyDown(Key::W));
        EXPECT_FALSE(Input::KeyRelease(Key::W));

        // フォーカス喪失前の入力を次の操作に引き継がない
        InputSystem::KeyboardHook(WM_KEYDOWN, 'A', 0);
        InputSystem::KeyboardHook(WM_KILLFOCUS, 0, 0);
        EXPECT_FALSE(Input::KeyHold(Key::W));
        EXPECT_FALSE(Input::KeyHold(Key::A));
        EXPECT_FALSE(Input::KeyDown(Key::A));
        EXPECT_FALSE(Input::KeyRelease(Key::W));
    }

    TEST_F(GameRuntimeTests, InputKeepsCombinedModifierHeldUntilBothSidesAreReleased)
    {
        // Win32 の共通コードとスキャンコードから左右の Shift に分ける
        constexpr LPARAM leftShift = 0x002A0001;
        constexpr LPARAM rightShift = 0x00360001;
        InputSystem::KeyboardHook(WM_KEYDOWN, VK_SHIFT, leftShift);
        EXPECT_TRUE(Input::KeyDown(Key::LeftShift));
        EXPECT_TRUE(Input::KeyDown(Key::Shift));
        EXPECT_FALSE(Input::KeyHold(Key::RightShift));
        InputSystem::EndFrame();

        InputSystem::KeyboardHook(WM_KEYDOWN, VK_SHIFT, rightShift);
        EXPECT_TRUE(Input::KeyDown(Key::RightShift));
        EXPECT_FALSE(Input::KeyDown(Key::Shift));
        InputSystem::KeyboardHook(WM_KEYUP, VK_SHIFT, leftShift);
        EXPECT_TRUE(Input::KeyRelease(Key::LeftShift));
        EXPECT_TRUE(Input::KeyHold(Key::RightShift));
        EXPECT_TRUE(Input::KeyHold(Key::Shift));
        EXPECT_FALSE(Input::KeyRelease(Key::Shift));

        InputSystem::KeyboardHook(WM_KEYUP, VK_SHIFT, rightShift);
        EXPECT_TRUE(Input::KeyRelease(Key::RightShift));
        EXPECT_TRUE(Input::KeyRelease(Key::Shift));
        EXPECT_FALSE(Input::KeyHold(Key::Shift));

        // 拡張キーフラグとシステムキー通知で右 Ctrl・Alt を区別する
        InputSystem::KeyboardHook(WM_KEYDOWN, VK_CONTROL, 0x011D0001);
        InputSystem::KeyboardHook(WM_SYSKEYDOWN, VK_MENU, 0x01380001);
        EXPECT_TRUE(Input::KeyHold(Key::RightCtrl));
        EXPECT_TRUE(Input::KeyHold(Key::RightAlt));
        EXPECT_FALSE(Input::KeyHold(Key::LeftCtrl));
        EXPECT_FALSE(Input::KeyHold(Key::LeftAlt));
        InputSystem::KeyboardHook(WM_SYSKEYUP, VK_MENU, 0x01380001);
        EXPECT_TRUE(Input::KeyRelease(Key::RightAlt));
    }

    TEST_F(GameRuntimeTests, QueriesOnlyRequestedAttachmentsAfterFlush)
    {
        const auto selected = World::CreateEntity();
        const auto omitted = World::CreateEntity();
        ASSERT_TRUE(World::AddScript<LifecycleScript>(selected, &m_events));
        ASSERT_TRUE(World::AddScript<LifecycleScript>(omitted, &m_events));

        std::vector<Hestia::AssetGuid> results;
        const auto collect = [](void* output, EntityHandle, Hestia::AssetGuid guid,
            std::string_view, const Hestia::ScriptFieldValue*, std::size_t count)
        {
            EXPECT_EQ(count, 0u);
            static_cast<std::vector<Hestia::AssetGuid>*>(output)->push_back(guid);
        };
        const auto mode = Hestia::ScriptQueryMode::AttachmentsOnly;
        ASSERT_TRUE(m_runtimeAPI->QueryAttachedScripts(m_runtime, &selected, 1, mode, &results, collect));
        EXPECT_TRUE(results.empty());
        EndFrame();

        ASSERT_TRUE(m_runtimeAPI->QueryAttachedScripts(m_runtime, &selected, 1, mode, &results, collect));
        EXPECT_EQ(results, (std::vector<Hestia::AssetGuid>{ { { 3, 0 } } }));
        results.clear();
        ASSERT_TRUE(World::RemoveScript<LifecycleScript>(selected));
        EndFrame();
        ASSERT_TRUE(m_runtimeAPI->QueryAttachedScripts(m_runtime, &selected, 1, mode, &results, collect));
        EXPECT_TRUE(results.empty());
    }

    TEST_F(GameRuntimeTests, EditSceneScriptsHaveValuesWithoutLifecycleCallbacks)
    {
        using namespace Hestia;
        const AssetGuid guid{ { 5, 0 } };
        const auto editEntity = World::CreateEntity();
        ASSERT_EQ(m_runtimeAPI->AttachSceneScript(m_runtime, editEntity, guid), SceneScriptResult::Attached);
        ASSERT_TRUE(m_runtimeAPI->WriteScriptField(m_runtime, editEntity, guid, "m_value", SerializedValue{ int64_t{ 27 } }));
        ASSERT_TRUE(m_runtimeAPI->FlushScripts(m_runtime, false));

        const auto editScript = World::GetScript<ValueScript>(editEntity);
        ASSERT_TRUE(editScript);
        int destroyed = 0;
        editScript->destroyCount = &destroyed;
        m_runtimeAPI->Update(m_runtime);
        EndFrame();
        EXPECT_EQ(editScript->value, 27);
        EXPECT_EQ(editScript->valueAtStart, -1);
        EXPECT_EQ(editScript->updates, 0);
        m_runtimeAPI->ClearSceneScripts(m_runtime);
        EXPECT_EQ(destroyed, 0);
        EXPECT_FALSE(editScript);

        // Play として復元した実体は、開始時に書き戻し済みの値を読む
        const auto playEntity = World::CreateEntity();
        ASSERT_EQ(m_runtimeAPI->AttachSceneScript(m_runtime, playEntity, guid), SceneScriptResult::Attached);
        ASSERT_TRUE(m_runtimeAPI->WriteScriptField(m_runtime, playEntity, guid, "m_value", SerializedValue{ int64_t{ 27 } }));
        ASSERT_TRUE(m_runtimeAPI->FlushScripts(m_runtime, true));
        const auto playScript = World::GetScript<ValueScript>(playEntity);
        ASSERT_TRUE(playScript);
        playScript->destroyCount = &destroyed;
        m_runtimeAPI->Update(m_runtime);
        EXPECT_EQ(playScript->valueAtStart, 27);
        EXPECT_EQ(playScript->updates, 1);
        m_runtimeAPI->ClearSceneScripts(m_runtime);
        EXPECT_EQ(destroyed, 1);
    }

    TEST_F(GameRuntimeTests, DuplicateHierarchyRestoresSelectedDescendantOnlyOnceWithScriptValues)
    {
        using namespace Hestia;
        RecordProperty("target", "DuplicateEntitiesCmd / SceneSystem hierarchy capture and restore");

        const auto parent = World::CreateEntity();
        const auto root = World::CreateEntity();
        const auto child = World::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(root, parent, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(child, root, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetActive(child, false));
        ECSSystem::GetComponent<Name>(root)->value = "Original root";

        const AssetGuid guid{ { 5, 0 } };
        ASSERT_EQ(m_runtimeAPI->AttachSceneScript(m_runtime, child, guid), SceneScriptResult::Attached);
        ASSERT_TRUE(m_runtimeAPI->WriteScriptField(m_runtime, child, guid, "m_value", SerializedValue{ int64_t{ 27 } }));
        ASSERT_TRUE(m_runtimeAPI->FlushScripts(m_runtime, false));

        // 子もルートとして指定しても、親の下の複製に一度だけ含まれる
        EditorCommandHistory history;
        history.EnqueueSceneEdit(std::make_unique<DuplicateEntitiesCmd>(std::vector{ child, root, root },
            history, *m_runtimeAPI, m_runtime));
        history.ApplyPending();
        ASSERT_TRUE(history.CanUndo());
        const auto& siblings = ECSSystem::GetComponent<TransformHierarchy>(parent)->children;
        ASSERT_EQ(siblings.size(), 2u);
        const auto duplicate = siblings.back();
        EXPECT_NE(duplicate, root);
        EXPECT_EQ(ECSSystem::GetComponent<Name>(duplicate)->value, "Original root");
        const auto& children = ECSSystem::GetComponent<TransformHierarchy>(duplicate)->children;
        ASSERT_EQ(children.size(), 1u);
        EXPECT_FALSE(ECSSystem::IsActive(children.front()));
        const auto copiedScript = World::GetScript<ValueScript>(children.front());
        ASSERT_TRUE(copiedScript);
        EXPECT_EQ(copiedScript->value, 27);
        EXPECT_EQ(copiedScript->valueAtStart, -1);
    }

    TEST_F(GameRuntimeTests, UndoRenameResolvesEntityRestoredByUndoDelete)
    {
        using namespace Hestia;
        RecordProperty("target", "DeleteEntitiesCmd / EditorCommandHistory Undo and Redo remapping");
        const auto parent = World::CreateEntity();
        const auto child = World::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, parent, ParentMode::KeepLocal));
        ECSSystem::GetComponent<Name>(child)->value = "Before";
        EditorCommandHistory history;
        history.EnqueueSceneEdit(MakeComponentPropertyEdit<&Name::value>(child, "After"), "Rename Entity");
        history.EnqueueSceneEdit(std::make_unique<DeleteEntitiesCmd>(std::vector{ child }, history,
            *m_runtimeAPI, m_runtime));
        history.ApplyPending();
        EndFrame();
        EXPECT_EQ(ECSSystem::GetLiveEntitySlot(child), nullptr);

        history.RequestUndo();
        history.ApplyPending();
        const auto& children = ECSSystem::GetComponent<TransformHierarchy>(parent)->children;
        ASSERT_EQ(children.size(), 1u);
        const auto restored = children.front();
        ASSERT_NE(restored, child);
        EXPECT_EQ(ECSSystem::GetComponent<Name>(restored)->value, "After");

        // 削除前の Rename の履歴が、復元時に割り当てた Handle へ届く
        history.RequestUndo();
        history.ApplyPending();
        EXPECT_EQ(ECSSystem::GetComponent<Name>(restored)->value, "Before");
        history.RequestRedo();
        history.ApplyPending();
        EXPECT_EQ(ECSSystem::GetComponent<Name>(restored)->value, "After");
        history.RequestRedo();
        history.ApplyPending();
        EndFrame();
        EXPECT_TRUE(ECSSystem::GetComponent<TransformHierarchy>(parent)->children.empty());
    }

    TEST_F(GameRuntimeTests, PasteRedoUsesTheDataCapturedBeforeClipboardWasReplaced)
    {
        using namespace Hestia;
        RecordProperty("target", "PasteEntitiesCmd / Clipboard snapshot lifetime");
        const auto parent = World::CreateEntity();
        const auto first = World::CreateEntity();
        const auto second = World::CreateEntity();
        ECSSystem::GetComponent<Name>(first)->value = "First Copy";
        ECSSystem::GetComponent<Name>(second)->value = "Second Copy";
        auto clipboard = SceneSystem::CaptureEntityHierarchies(std::span{ &first, 1 });
        ASSERT_TRUE(clipboard);

        EditorCommandHistory history;
        history.EnqueueSceneEdit(std::make_unique<PasteEntitiesCmd>(*clipboard, parent, history,
            *m_runtimeAPI, m_runtime));
        clipboard = SceneSystem::CaptureEntityHierarchies(std::span{ &second, 1 });
        ASSERT_TRUE(clipboard);
        history.ApplyPending();
        const auto& children = ECSSystem::GetComponent<TransformHierarchy>(parent)->children;
        ASSERT_EQ(children.size(), 1u);
        EXPECT_EQ(ECSSystem::GetComponent<Name>(children.front())->value, "First Copy");

        history.RequestUndo();
        history.ApplyPending();
        EndFrame();
        ASSERT_TRUE(ECSSystem::GetComponent<TransformHierarchy>(parent)->children.empty());
        history.RequestRedo();
        history.ApplyPending();
        const auto& restored = ECSSystem::GetComponent<TransformHierarchy>(parent)->children;
        ASSERT_EQ(restored.size(), 1u);
        EXPECT_EQ(ECSSystem::GetComponent<Name>(restored.front())->value, "First Copy");
    }

    TEST(EditorFrameStep, PermitsOnePausedAppFrameIncludingItsFixedUpdates)
    {
        using namespace Hestia;
        EditorFrameStep step;
        EXPECT_FALSE(step.ShouldUpdate(EditorState::Edit));
        EXPECT_TRUE(step.ShouldUpdate(EditorState::Play));
        EXPECT_FALSE(step.ShouldUpdate(EditorState::Pause));

        step.Request();
        EXPECT_FALSE(step.ShouldUpdate(EditorState::Edit));
        // 同一 App フレームの固定更新二回と通常更新一回で予約を共有する
        EXPECT_TRUE(step.ShouldUpdate(EditorState::Pause));
        EXPECT_TRUE(step.ShouldUpdate(EditorState::Pause));
        EXPECT_TRUE(step.ShouldUpdate(EditorState::Pause));
        step.FinishFrame();
        EXPECT_FALSE(step.ShouldUpdate(EditorState::Pause));
        EXPECT_TRUE(step.ShouldUpdate(EditorState::Play));
    }

    TEST_F(GameRuntimeTests, TimeReadsEngineClockAndChangesScaleThroughCallback)
    {
        Time::SetTimeScale(2.0f);
        m_timeSystem.Update(0.25f);
        m_timeSystem.UpdateFixed(0.125f);

        EXPECT_FLOAT_EQ(Time::DeltaTime(), 0.5f);
        EXPECT_FLOAT_EQ(Time::FixedDeltaTime(), 0.25f);
        EXPECT_FLOAT_EQ(Time::TimeScale(), 2.0f);
    }

    TEST_F(GameRuntimeTests, ActiveAndEnabledAreIndependentAndStartRunsOnce)
    {
        const auto entity = World::CreateEntity();
        ASSERT_TRUE(entity.IsValid());
        EXPECT_FALSE(World::RegisterScript<UnregisteredScript>({ { 8, 0 } }));
        auto script = World::AddScript<LifecycleScript>(entity, &m_events);
        ASSERT_TRUE(script);
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "enable", "start" }));
        EndFrame();

        ASSERT_TRUE(World::SetActive(entity, false));
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "enable", "start", "disable" }));
        ASSERT_TRUE(World::SetActive(entity, true));
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "enable", "start", "disable", "enable" }));

        ASSERT_TRUE(World::SetActive(entity, false));
        ASSERT_TRUE(World::SetScriptEnabled<LifecycleScript>(entity, false));
        ASSERT_TRUE(World::SetScriptEnabled<LifecycleScript>(entity, true));
        ASSERT_TRUE(World::SetScriptEnabled<LifecycleScript>(entity, false));
        m_runtimeAPI->Update(m_runtime);
        ASSERT_TRUE(World::SetActive(entity, true));
        m_runtimeAPI->Update(m_runtime);
        ASSERT_TRUE(World::SetScriptEnabled<LifecycleScript>(entity, true));
        m_runtimeAPI->FixedUpdate(m_runtime);
        m_runtimeAPI->Update(m_runtime);
        m_runtimeAPI->LateUpdate(m_runtime);

        ASSERT_TRUE(World::RemoveScript<LifecycleScript>(entity));
        EXPECT_FALSE(script);
        EndFrame();
        const std::vector<std::string_view> expected{
            "enable", "start", "disable", "enable", "disable", "enable", "fixed", "update", "late", "destroy"
        };
        EXPECT_EQ(m_events, expected);

        m_events.clear();
        ASSERT_TRUE(World::SetActive(entity, false));
        ASSERT_TRUE(World::AddScript<LifecycleScript>(entity, &m_events));
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "start" }));
        ASSERT_TRUE(World::SetActive(entity, true));
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "start", "enable" }));
    }

    TEST_F(GameRuntimeTests, ChangesDuringFixedUpdateOnlyAddUpdatesNextFrame)
    {
        const auto spawner = World::CreateEntity();
        const auto target = World::CreateEntity();
        const auto victim = World::CreateEntity();
        ASSERT_TRUE(World::AddScript<SpawnScript>(spawner, target, victim, &m_events));
        auto removed = World::AddScript<LifecycleScript>(victim, &m_events);
        ASSERT_TRUE(removed);
        EndFrame();
        m_events.clear();

        // 固定更新が複数回あっても、追加した Script は同じフレームで実行しない
        m_runtimeAPI->FixedUpdate(m_runtime);
        EXPECT_FALSE(removed);
        EXPECT_TRUE(World::GetScript<LifecycleScript>(target));
        m_runtimeAPI->FixedUpdate(m_runtime);
        m_runtimeAPI->Update(m_runtime);
        m_runtimeAPI->LateUpdate(m_runtime);
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "enable", "start", "destroy", "spawned" }));

        EndFrame();
        m_runtimeAPI->FixedUpdate(m_runtime);
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "enable", "start", "destroy", "spawned", "fixed" }));
    }

    TEST_F(GameRuntimeTests, NestedActiveChangesAreDeliveredToEveryScriptInOrder)
    {
        const auto entity = World::CreateEntity();
        ASSERT_TRUE(World::AddScript<ReactivateScript>(entity, &m_events));
        ASSERT_TRUE(World::AddScript<LifecycleScript>(entity, &m_events));
        m_events.clear();

        ASSERT_TRUE(World::SetActive(entity, false));
        EXPECT_TRUE(World::IsActive(entity));
        EXPECT_EQ(m_events, (std::vector<std::string_view>{ "reactivating", "disable", "reactivated", "enable" }));
    }

    TEST_F(GameRuntimeTests, OnStartCanDisableTheFirstUpdateWithoutRunningAgain)
    {
        const auto entity = World::CreateEntity();
        auto script = World::AddScript<DisableOnStartScript>(entity);
        ASSERT_TRUE(script);
        EXPECT_EQ(script->starts, 1);
        EndFrame();

        m_runtimeAPI->Update(m_runtime);
        EXPECT_EQ(script->starts, 1);
        EXPECT_EQ(script->updates, 0);
        ASSERT_TRUE(World::SetScriptEnabled<DisableOnStartScript>(entity, true));
        m_runtimeAPI->Update(m_runtime);
        EXPECT_EQ(script->starts, 1);
        EXPECT_EQ(script->updates, 1);
    }

    TEST_F(GameRuntimeTests, ScriptRefFollowsMovesAndDoesNotReviveOnReattach)
    {
        const auto first = World::CreateEntity();
        auto removed = World::AddScript<ValueScript>(first, -1);
        ASSERT_TRUE(removed);

        // 先頭を消すと末尾が移動する。既存の参照を再取得せずに利用する
        const auto last = World::CreateEntity();
        auto moved = World::AddScript<ValueScript>(last, 7);
        ASSERT_TRUE(moved);
        auto copied = moved;
        EndFrame();
        ASSERT_TRUE(World::RemoveScript<ValueScript>(first));
        EndFrame();
        ASSERT_TRUE(moved);
        EXPECT_EQ(moved->value, 7);

        // 追加でページが増えても、コピーした参照が同じ実体を指す
        for (int index = 0; index < 128; ++index)
            ASSERT_TRUE(World::AddScript<ValueScript>(World::CreateEntity(), index));
        EndFrame();
        ASSERT_TRUE(copied);
        moved->value = 8;
        EXPECT_EQ(copied->value, 8);

        auto replacement = World::AddScript<ValueScript>(first, 42);
        ASSERT_TRUE(replacement);
        EXPECT_EQ(replacement->value, 42);
        EXPECT_FALSE(removed);
    }

    TEST_F(GameRuntimeTests, PageGrowthKeepsExistingScriptsAndCrossPageRemovalUpdatesTheirReferences)
    {
        int constructions = 0;
        const auto first = World::CreateEntity();
        auto firstScript = World::AddScript<RelocationScript>(first, 0, constructions);
        ASSERT_TRUE(firstScript);
        for (int value = 1; value < 128; ++value)
            ASSERT_TRUE(World::AddScript<RelocationScript>(World::CreateEntity(), value, constructions));
        EndFrame();

        const auto* firstAddress = firstScript.operator->();
        constructions = 0;
        const auto last = World::CreateEntity();
        auto lastScript = World::AddScript<RelocationScript>(last, 128, constructions);
        ASSERT_TRUE(lastScript);
        EndFrame();

        // 新規 Script の保留領域からの移動だけが発生する
        EXPECT_EQ(constructions, 1);
        EXPECT_EQ(firstScript.operator->(), firstAddress);

        // ページをまたいで末尾を移し、保持済みの参照と Handle の解決先を揃える
        const auto* lastAddress = lastScript.operator->();
        ASSERT_TRUE(World::RemoveScript<RelocationScript>(first));
        EXPECT_FALSE(firstScript);
        EXPECT_EQ(lastScript.operator->(), lastAddress);
        EndFrame();
        ASSERT_TRUE(lastScript);
        EXPECT_EQ(lastScript->value, 128);
        EXPECT_EQ(lastScript.operator->(), firstAddress);
        auto found = World::GetScript<RelocationScript>(last);
        ASSERT_TRUE(found);
        EXPECT_EQ(found.operator->(), lastScript.operator->());

        // 空になった末尾ページを再利用しても、先頭ページの実体は動かない
        constructions = 0;
        ASSERT_TRUE(World::AddScript<RelocationScript>(World::CreateEntity(), 129, constructions));
        EndFrame();
        EXPECT_EQ(constructions, 1);
        EXPECT_EQ(lastScript.operator->(), firstAddress);
    }

    TEST_F(GameRuntimeTests, EndFrameDestroysScriptsBeforeEntitiesAndDrainsNewReservations)
    {
        const auto parent = World::CreateEntity();
        const auto child = World::CreateEntity();
        const auto another = World::CreateEntity();
        ASSERT_TRUE(World::GetProcess<HestiaGame::Transform>(child).SetParent(
            World::GetProcess<HestiaGame::Transform>(parent), Hestia::ParentMode::KeepLocal));
        auto parentScript = World::AddScript<DestroyScript>(parent, another, &m_destroyed);
        auto childScript = World::AddScript<DestroyScript>(child, EntityHandle{}, &m_destroyed);
        auto anotherScript = World::AddScript<DestroyScript>(another, EntityHandle{}, &m_destroyed);
        ASSERT_TRUE(parentScript && childScript && anotherScript);
        EndFrame();

        World::DestroyEntity(parent);
        EXPECT_FALSE(World::IsActive(parent));
        EXPECT_FALSE(World::IsActive(child));
        // まだ予約されていない別 Entity の Script は、このフレームの更新対象から外す
        ASSERT_TRUE(World::SetScriptEnabled<DestroyScript>(another, false));
        m_runtimeAPI->Update(m_runtime);
        EndFrame();

        EXPECT_EQ(m_destroyed, (std::vector<EntityHandle>{ parent, child, another }));
        EXPECT_FALSE(parentScript || childScript || anotherScript);
        EXPECT_FALSE(IsEntityAllocated(parent));
        EXPECT_FALSE(IsEntityAllocated(child));
        EXPECT_FALSE(IsEntityAllocated(another));
    }

    TEST_F(GameRuntimeTests, WorldQueriesHandleCurrentEntitiesAndTransformSurvivesArchetypeMoves)
    {
        const auto entity = World::CreateEntity();
        const auto reserved = World::CreateEntity();
        ASSERT_TRUE(World::SetName(entity, "Player"));
        ASSERT_TRUE(World::SetTag(entity, std::string_view("Player.extra", 6)));
        ASSERT_TRUE(World::SetTag(reserved, "Player"));
        ASSERT_TRUE(World::SetActive(entity, false));
        World::DestroyEntity(reserved);

        EXPECT_EQ(World::FindFirstEntityByName("Player"), entity);
        EXPECT_FALSE(World::FindFirstEntityByName("Missing").IsValid());
        const auto tagged = World::FindEntitiesByTag("Player");
        EXPECT_EQ(tagged, (std::vector<EntityHandle>{ entity }));
        EXPECT_TRUE(World::FindEntitiesByTag("player").empty());
        ASSERT_TRUE(World::SetTag(entity, {}));
        EXPECT_TRUE(World::FindEntitiesByTag("Player").empty());
        EXPECT_TRUE(World::FindEntitiesByTag({}).empty());
        ASSERT_TRUE(World::AddScript<ValueScript>(entity, 1));
        EXPECT_EQ(World::FindEntitiesWithScript<ValueScript>(), (std::vector<EntityHandle>{ entity }));
        ASSERT_TRUE(World::AddProcess<HestiaGame::Transform>(entity));
        EXPECT_EQ(World::FindEntitiesWithProcess<HestiaGame::Transform>(), (std::vector<EntityHandle>{ entity }));
        EXPECT_EQ(tagged, (std::vector<EntityHandle>{ entity }));

        auto transform = World::GetProcess<HestiaGame::Transform>(entity);
        ASSERT_TRUE(transform.IsValid());
        ASSERT_TRUE(transform.SetLocalPosition({ 1.0f, 2.0f, 3.0f }));
        ECSSystem::AddProcess<&Hestia::MeshRendererProcess::Run>(entity);
        EXPECT_EQ(transform.GetLocalPosition(), (Vector3{ 1.0f, 2.0f, 3.0f }));

        World::DestroyEntity(entity);
        EXPECT_FALSE(transform.IsValid());
        EXPECT_TRUE(World::FindEntitiesWithScript<ValueScript>().empty());
        EndFrame();
    }

    const std::filesystem::path SDK_ROOT = HESTIA_SDK_ROOT;
    const auto TEST_ASSETS_ROOT = SDK_ROOT / "Test" / "Hestia_Tests" / "Assets";
    const auto BUILTIN_ASSETS_ROOT = SDK_ROOT / "BuiltinAssets";
    constexpr std::string_view SPRITE_MATERIAL_PATH = "Materials/GraphicsTestSprite.material";

    // Color は比較演算子を持たないため、成分ごとに比べる
    void ExpectColorEq(const Color& actual, const Color& expected)
    {
        EXPECT_FLOAT_EQ(actual.r, expected.r);
        EXPECT_FLOAT_EQ(actual.g, expected.g);
        EXPECT_FLOAT_EQ(actual.b, expected.b);
        EXPECT_FLOAT_EQ(actual.a, expected.a);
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

    /// @brief Engine と同じく Graphics と Asset を起動し、GPU へ転送する Asset を Facade から使う
    class GameRuntimeGraphicsTests : public GameRuntimeTests
    {
    protected:
        void SetUp() override
        {
            ASSERT_NE(m_window.Get(), nullptr);
            GameRuntimeTests::SetUp();
            if (HasFatalFailure())
                return;

            // Engine::Initialize と同じく、描画のパスが使う JobSystem を先に起動し、
            // レンダースレッドを起動してから Asset の索引を作る
            m_jobs.Initialize(Hestia::JobSystemConfig{ .workerCount = 2 });
            m_graphics.Initialize(m_window.Get(), 640, 360);
            m_graphics.StartRenderThread();
            m_assets.Initialize(TEST_ASSETS_ROOT, BUILTIN_ASSETS_ROOT);
        }

        void TearDown() override
        {
            // Engine::Finalize と同じく、描画を静止させて Runtime と ECS を終了してから Graphics、Asset の順に解放する
            m_graphics.Flush(true);
            GameRuntimeTests::TearDown();
            m_graphics.StopRenderThread();
            m_graphics.Finalize();
            m_assets.Finalize();
            m_jobs.Finalize();
        }

        Hestia::JobSystem m_jobs;
        HiddenWindow m_window{ L"HestiaGameRuntimeTestWindow", 640, 360 };
        Hestia::GraphicsSystem m_graphics;
        Hestia::AssetSystem m_assets;
    };

    TEST_F(GameRuntimeGraphicsTests, MeshRendererFacadeUsesAssetsAndMaterialSlotsUntilDestroyReserved)
    {
        // 組み込み Mesh とテスト用の Material を、Script と同じ型付き Facade から読み込む
        const auto meshFacade = HestiaGame::Assets::Load<HestiaGame::Mesh>("Cube");
        ASSERT_TRUE(meshFacade.IsValid());
        const auto materialFacade = HestiaGame::Assets::Load<HestiaGame::Material>(SPRITE_MATERIAL_PATH);
        ASSERT_TRUE(materialFacade.IsValid());
        const auto* engineMesh = Hestia::AssetSystem::Get(Hestia::AssetSystem::Load<Hestia::Mesh>("Cube"));
        const auto* engineMaterial = Hestia::AssetSystem::Get(
            Hestia::AssetSystem::Load<Hestia::Material>(SPRITE_MATERIAL_PATH));
        ASSERT_NE(engineMesh, nullptr);
        ASSERT_NE(engineMaterial, nullptr);

        // Material の Facade で読んだ既定値と書いた値が、Engine の Material と一致する
        const Color tint{ 0.25f, 0.5f, 0.75f, 1.0f };
        ExpectColorEq(materialFacade.GetColor("_Tint"), Color{ 1.0f, 1.0f, 1.0f, 1.0f });
        EXPECT_TRUE(materialFacade.SetColor("_Tint", tint));
        ExpectColorEq(materialFacade.GetColor("_Tint"), tint);
        ExpectColorEq(engineMaterial->GetPropertyOr<Color>(Hestia::Material::MakePropertyID("_Tint")), tint);

        // 同じ Facade で追加前後の Entity を解決し、検索結果も確認する
        const auto entity = World::CreateEntity();
        ASSERT_TRUE(entity.IsValid());
        auto renderer = World::GetProcess<HestiaGame::MeshRenderer>(entity);
        EXPECT_FALSE(renderer.IsValid());
        ASSERT_TRUE(World::AddProcess<HestiaGame::MeshRenderer>(entity));
        ASSERT_TRUE(renderer.IsValid());
        EXPECT_EQ(World::FindEntitiesWithProcess<HestiaGame::MeshRenderer>(), (std::vector<EntityHandle>{ entity }));

        EXPECT_TRUE(renderer.IsActive());
        ASSERT_TRUE(renderer.SetActive(false));
        EXPECT_FALSE(renderer.IsActive());
        EXPECT_TRUE(World::IsActive(entity));
        ASSERT_TRUE(renderer.SetMesh(meshFacade));
        EXPECT_TRUE(renderer.GetMesh().IsValid());
        EXPECT_EQ(ECSSystem::GetComponent<Hestia::MeshRenderer>(entity)->mesh, engineMesh);

        // 型別の上書き値を、名前から作った ID で Engine の InstancePropertyBlock に渡す
        const Color color{ 0.25f, 0.5f, 0.75f, 1.0f };
        ASSERT_TRUE(renderer.SetInstanceColor("color", color));
        const auto* engineRenderer = ECSSystem::GetComponent<Hestia::MeshRenderer>(entity);
        const auto overrides = engineRenderer->instanceProperties.GetOverrides();
        ASSERT_EQ(overrides.size(), 1u);
        EXPECT_EQ(overrides[0].id, Hestia::Material::MakePropertyID("color"));
        ExpectColorEq(std::get<Color>(overrides[0].value), color);
        EXPECT_TRUE(renderer.RemoveInstanceProperty("color"));
        EXPECT_TRUE(engineRenderer->instanceProperties.IsEmpty());
        ASSERT_TRUE(renderer.SetInstanceFloat("dissolve", 0.25f));
        EXPECT_TRUE(renderer.ClearInstanceProperties());
        EXPECT_TRUE(engineRenderer->instanceProperties.IsEmpty());

        // Slot 2 に設定しても他の Slot は空のまま残り、空の Facade で解除できる
        ASSERT_TRUE(renderer.SetMaterial(2, materialFacade));
        EXPECT_EQ(renderer.GetMaterialCount(), 3u);
        EXPECT_FALSE(renderer.GetMaterial(1).IsValid());
        EXPECT_FALSE(renderer.GetMaterial(3).IsValid());
        EXPECT_TRUE(renderer.GetMaterial(2).IsValid());
        EXPECT_EQ(ECSSystem::GetComponent<Hestia::MeshRenderer>(entity)->materials[2], engineMaterial);
        ASSERT_TRUE(renderer.SetMaterial(2, {}));
        EXPECT_FALSE(renderer.GetMaterial(2).IsValid());
        EXPECT_EQ(renderer.GetMaterialCount(), 3u);

        // 破棄予約時点で保持済みの Facade と検索結果の両方から外れる
        World::DestroyEntity(entity);
        EXPECT_FALSE(renderer.IsValid());
        EXPECT_FALSE(renderer.SetMaterial(0, materialFacade));
        EXPECT_FALSE(renderer.SetInstanceColor("color", color));
        EXPECT_FALSE(renderer.GetMesh().IsValid());
        EXPECT_TRUE(World::FindEntitiesWithProcess<HestiaGame::MeshRenderer>().empty());
        EndFrame();
    }
}
