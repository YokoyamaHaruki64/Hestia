/*=============================================================================

 File   : TransformTests.cpp
 Desc   : Transformの公開操作、階層更新、特異な親、Staticの波及とECS寿命の契約を検証する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "API/AssetAPI.h"
#include "API/InputAPI.h"
#include "API/LogAPI.h"
#include "API/SceneAPI.h"
#include "ECS/ECSSystem.h"
#include "ECS/Component.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Command/EntityHierarchyCommands.h"
#include "Editor/Command/SetComponentPropertyCmd.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "Engine/Include/API/ECSProcess/TransformAPI.h"
#include "Engine/Include/API/GameEngineAPI.h"
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/TimeAPI.h"
#include "GameCore/Include/ECSFacade/Transform.h"
#include "GameCore/Include/Runtime/World.h"
#include "Engine/Include/Time/TimeSystem.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "Serialize/EntitySnapshot.h"

namespace
{
    using Hestia::ECSSystem;
    using Hestia::ParentMode;
    using HestiaGame::Transform;
    using HestiaGame::World;

    constexpr float TOLERANCE = 2.0e-4f;

    void ExpectVector(const Vector3& actual, const Vector3& expected)
    {
        EXPECT_NEAR(actual.x, expected.x, TOLERANCE);
        EXPECT_NEAR(actual.y, expected.y, TOLERANCE);
        EXPECT_NEAR(actual.z, expected.z, TOLERANCE);
    }

    void ExpectMatrix(const Matrix4x4& actual, const Matrix4x4& expected)
    {
        for (size_t row = 0; row < 4; ++row)
        {
            for (size_t column = 0; column < 4; ++column)
                EXPECT_NEAR(actual.m[row][column], expected.m[row][column], TOLERANCE) << row << ", " << column;
        }
    }

    void ExpectRotation(const Quaternion& actual, const Quaternion& expected)
    {
        ExpectMatrix(actual.ToMatrix(), expected.ToMatrix());
    }

    void ExpectFinite(const Matrix4x4& matrix)
    {
        for (size_t row = 0; row < 4; ++row)
        {
            for (size_t column = 0; column < 4; ++column)
                EXPECT_TRUE(std::isfinite(matrix.m[row][column])) << row << ", " << column;
        }
    }

    // Facade の World 行列と比べるため、SIMD 型で合成した TRS を通常の型で返す
    Matrix4x4 Compose(const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        Matrix4x4_SIMD result = Matrix4x4_SIMD::Scaling(scale.x, scale.y, scale.z);
        result *= Quaternion_SIMD::Load(rotation).ToMatrix();
        result.Translate(position.x, position.y, position.z);
        return result.Store();
    }

    // Static の判定は StaticTag の有無で行う
    bool IsStatic(Hestia::EntityHandle entity)
    {
        return ECSSystem::HasComponent<Hestia::StaticTag>(entity);
    }

    std::vector<float> g_renderPositions;

    void CollectWorldMatrices(size_t count, const Hestia::Entity*, Hestia::Read<Hestia::TransformCache> caches)
    {
        for (size_t index = 0; index < count; ++index)
            g_renderPositions.push_back(caches[index].worldMatrix[3][0]);
    }

    class TransformTests : public testing::Test
    {
    protected:
        void SetUp() override
        {
            // 小さい Chunk で、階層の Entity が複数の Chunk にまたがるようにする
            m_timeSystem.Initialize();
            m_system.Initialize({ .chunkByteSize = 1024 });

            // Facade は GameRuntime の生存中だけ使えるため、Engine と同じ API 一式を渡して Runtime を作る
            m_timeAPI = Hestia::CreateTimeAPI(m_timeSystem);
            m_logAPI = Hestia::CreateLogAPI();
            m_assetAPI = Hestia::CreateAssetAPI();
            m_entityAPI = ECSSystem::CreateEntityAPI();
            m_sceneAPI = Hestia::CreateSceneAPI();
            m_inputAPI = Hestia::CreateInputAPI();
            m_engineAPI = { &m_timeAPI, &m_entityAPI, &m_system.GetProcessAPI(), &m_logAPI, &m_assetAPI,
                &m_sceneAPI, &m_inputAPI };
            m_runtimeAPI = GetGameRuntimeAPI();
            m_runtime = m_runtimeAPI->Create(&m_engineAPI);
            ASSERT_NE(m_runtime, nullptr);
        }

        void TearDown() override
        {
            // Runtime が借用する ECS と時間を、Runtime の破棄の後で終了する
            if (m_runtime != nullptr)
                m_runtimeAPI->Destroy(m_runtime);
            m_system.Finalize();
            m_timeSystem.Finalize();
        }

        Transform Create()
        {
            return World::GetProcess<Transform>(ECSSystem::CreateEntity());
        }

        Hestia::TimeSystem m_timeSystem;
        Hestia::ECSSystem m_system;
        Hestia::TimeAPI m_timeAPI;
        Hestia::LogAPI m_logAPI;
        Hestia::AssetAPI m_assetAPI;
        Hestia::EntityAPI m_entityAPI;
        Hestia::SceneAPI m_sceneAPI;
        Hestia::InputAPI m_inputAPI;
        Hestia::GameEngineAPI m_engineAPI;
        const Hestia::GameRuntimeAPI* m_runtimeAPI = nullptr;
        void* m_runtime = nullptr;
    };

    TEST_F(TransformTests, EveryEntityStartsWithProtectedIdentityTransform)
    {
        RecordProperty("target", "ECSSystem::CreateEntity / RemoveProcess / Transform defaults");
        const auto handle = ECSSystem::CreateEntity();
        Transform transform = World::GetProcess<Transform>(handle);
        ASSERT_TRUE(transform.IsValid());
        ASSERT_NE(ECSSystem::GetComponent<Hestia::Transform>(handle), nullptr);
        ASSERT_NE(ECSSystem::GetComponent<Hestia::TransformCache>(handle), nullptr);
        ASSERT_NE(ECSSystem::GetComponent<Hestia::TransformHierarchy>(handle), nullptr);
        ExpectVector(transform.GetLocalPosition(), Vector3::Zero());
        ExpectRotation(transform.GetLocalRotation(), Quaternion::Identity());
        ExpectVector(transform.GetLocalScale(), Vector3::One());
        ExpectMatrix(transform.GetWorldMatrix(), Matrix4x4::Identity());
        EXPECT_FALSE(transform.GetParent().IsValid());

        ECSSystem::RemoveProcess<&Hestia::TransformProcess::Run>(handle);
        EXPECT_NE(ECSSystem::GetComponent<Hestia::Transform>(handle), nullptr);
        EXPECT_NE(ECSSystem::GetComponent<Hestia::TransformCache>(handle), nullptr);
        EXPECT_NE(ECSSystem::GetComponent<Hestia::TransformHierarchy>(handle), nullptr);
    }

    TEST_F(TransformTests, LazyGetUpdatesAncestorsAndRepeatedChangesReachDescendants)
    {
        RecordProperty("target", "Transform setters / GetWorldMatrix / dirty propagation");
        Transform root = Create();
        Transform child = Create();
        Transform leaf = Create();
        ASSERT_TRUE(root.SetLocalPosition({ 10, 0, 0 }));
        ASSERT_TRUE(child.SetLocalPosition({ 1, 0, 0 }));
        ASSERT_TRUE(leaf.SetLocalPosition({ 2, 0, 0 }));
        ASSERT_TRUE(child.SetParent(root, ParentMode::KeepLocal));
        ASSERT_TRUE(leaf.SetParent(child, ParentMode::KeepLocal));
        ExpectVector(leaf.GetWorldPosition(), { 13, 0, 0 });

        ASSERT_TRUE(root.SetLocalPosition({ 20, 0, 0 }));
        ASSERT_TRUE(root.SetLocalPosition({ 30, 0, 0 }));
        ExpectVector(root.GetWorldPosition(), { 30, 0, 0 });
        ASSERT_TRUE(root.SetLocalPosition({ 40, 0, 0 }));
        ExpectVector(leaf.GetWorldPosition(), { 43, 0, 0 });
        ASSERT_TRUE(child.SetLocalPosition({ 3, 0, 0 }));
        ExpectVector(leaf.GetWorldPosition(), { 45, 0, 0 });
    }

    TEST_F(TransformTests, PreRenderUpdatesMatrixOnlyCachesIncludingInactive)
    {
        RecordProperty("target", "TransformProcess::Run / TransformCache column");
        static_assert(sizeof(Hestia::TransformCache) == sizeof(Matrix4x4_SIMD));
        const auto parentHandle = ECSSystem::CreateEntity();
        const auto childHandle = ECSSystem::CreateEntity();
        Transform parent = World::GetProcess<Transform>(parentHandle);
        Transform child = World::GetProcess<Transform>(childHandle);
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));

        // 親子付けの後で Local を変えて Cache を古くし、親を非 Active にしてから PreRender を実行する
        ASSERT_TRUE(parent.SetLocalPosition({ 4, 0, 0 }));
        ASSERT_TRUE(child.SetLocalPosition({ 3, 0, 0 }));
        ASSERT_TRUE(ECSSystem::SetActive(parentHandle, false));
        ECSSystem::Run(Hestia::ECSProcessPhase::PreRender);

        // Getter の遅延更新を通さずに Cache を読み、非 Active の行も更新されたことを確かめる
        EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Hestia::TransformCache>(parentHandle)->worldMatrix[3][0], 4.0f);
        EXPECT_FLOAT_EQ(ECSSystem::GetComponent<Hestia::TransformCache>(childHandle)->worldMatrix[3][0], 7.0f);
    }

    TEST_F(TransformTests, HierarchiesCrossChunksAndKeepFacadeValidAfterSwapRemove)
    {
        RecordProperty("target", "Transform hierarchy across Chunk / EndFrame swap remove");
        Transform root = Create();
        const auto removed = ECSSystem::CreateEntity();
        std::vector<Transform> children;
        for (int index = 0; index < 40; ++index)
        {
            Transform child = Create();
            ASSERT_TRUE(child.SetLocalPosition({ static_cast<float>(index), 0, 0 }));
            ASSERT_TRUE(child.SetParent(root, ParentMode::KeepLocal));
            children.push_back(child);
        }
        ECSSystem::DestroyEntity(removed);
        ECSSystem::EndFrame();
        ASSERT_TRUE(root.SetLocalPosition({ 8, 0, 0 }));
        ECSSystem::Run(Hestia::ECSProcessPhase::PreRender);
        for (size_t index = 0; index < children.size(); ++index)
        {
            EXPECT_TRUE(children[index].IsValid());
            ExpectVector(children[index].GetWorldPosition(), { 8.0f + index, 0, 0 });
        }
    }

    TEST_F(TransformTests, WorldRotationComposesQuaternionsIndependentlyOfScale)
    {
        RecordProperty("target", "Transform::GetWorldRotation / SetWorldRotation");
        Transform parent = Create();
        Transform child = Create();
        const Quaternion parentRotation = Quaternion::FromAxisAngle(Vector3::Up(), 0.6f);
        const Quaternion localRotation = Quaternion::FromAxisAngle(Vector3::Right(), 0.4f);
        ASSERT_TRUE(parent.SetLocalRotation(parentRotation));
        ASSERT_TRUE(parent.SetLocalScale({ 2, 3, 4 }));
        ASSERT_TRUE(child.SetLocalRotation(localRotation));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        ExpectRotation(child.GetWorldRotation(), localRotation * parentRotation);

        const Quaternion desired = Quaternion::FromAxisAngle(Vector3::Forward(), 0.8f);
        ASSERT_TRUE(child.SetWorldRotation(desired));
        ExpectRotation(child.GetWorldRotation(), desired);
        ExpectRotation(child.GetLocalRotation(), desired * parentRotation.Inversed());
    }

    TEST_F(TransformTests, WorldScaleSetterHandlesRotatedNonUniformAndNegativeScale)
    {
        RecordProperty("target", "Transform::GetWorldScale / SetWorldScale");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalScale({ -2, 3, 4 }));
        ASSERT_TRUE(parent.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.2f)));
        ASSERT_TRUE(child.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Forward(), 0.5f)));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        const Quaternion rotation = child.GetWorldRotation();
        ASSERT_TRUE(child.SetWorldScale({ -5, 6, 7 }));
        ExpectVector(child.GetWorldScale(), { -5, 6, 7 });
        ExpectRotation(child.GetWorldRotation(), rotation);
        ExpectFinite(child.GetWorldMatrix());
    }

    TEST_F(TransformTests, ParentedPositionUsesLocalValuesForSerializationAndEditHistory)
    {
        Transform parent = Create();
        const auto handle = ECSSystem::CreateEntity();
        Transform child = World::GetProcess<Transform>(handle);
        ASSERT_TRUE(parent.SetLocalPosition({ 10, 0, 0 }));
        ASSERT_TRUE(child.SetLocalPosition({ 2, 0, 0 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));

        const auto& registry = *ECSSystem::GetRegistry();
        const auto type = registry.GetId<Hestia::Transform>();
        ASSERT_TRUE(type);
        const auto& info = *registry.GetInfo(*type);
        const auto field = std::ranges::find(info.serializeFields, "position", &Hestia::SerializeFieldDescriptor::name);
        ASSERT_NE(field, info.serializeFields.end());
        auto* component = ECSSystem::GetComponent<Hestia::Transform>(handle);
        ASSERT_NE(component, nullptr);
        const auto localBefore = field->read(component, handle);
        EXPECT_EQ(localBefore,
            Hestia::SerializeDetail::ToSerializedValue(Vector3{ 2, 0, 0 }));

        using Position = Hestia::InspectorDetail::MemberBinding<&Hestia::Transform::localPosition>;
        const Hestia::InspectorDetail::PropertyAccess<Vector3> access{
            .resolveMember = &Position::Resolve,
            .setter = &Hestia::TransformProcess::SetLocalPosition
        };
        Hestia::EditorCommandHistory history;
        history.EnqueueSceneEdit(
            std::make_unique<Hestia::SetComponentPropertyCmd<Vector3>>(handle, access, Vector3{ 16, 0, 0 }));
        history.ApplyPending();
        ExpectVector(child.GetWorldPosition(), { 26, 0, 0 });
        const auto saved = Hestia::EntitySnapshot::Capture(handle, {});
        ASSERT_TRUE(saved);
        const auto entry = std::ranges::find(saved->components, info.name, &Hestia::SerializedComponent::typeName);
        ASSERT_NE(entry, saved->components.end());
        ASSERT_TRUE(entry->fields.contains("position"));
        EXPECT_EQ(entry->fields.at("position"), Hestia::SerializeDetail::ToSerializedValue(Vector3{ 16, 0, 0 }));

        // 親が移動した後も、履歴の Local 値を現在の親基準で適用する
        ASSERT_TRUE(parent.SetLocalPosition({ 20, 0, 0 }));
        history.RequestUndo();
        history.ApplyPending();
        ExpectVector(child.GetWorldPosition(), { 22, 0, 0 });
        history.RequestRedo();
        history.ApplyPending();
        ExpectVector(child.GetWorldPosition(), { 36, 0, 0 });

        // 保存値を復元する場合も、Local Setter が World を無効化する
        ASSERT_TRUE(child.SetLocalPosition({ 0, 0, 0 }));
        ExpectVector(child.GetWorldPosition(), { 20, 0, 0 });
        ASSERT_TRUE(field->write(component, handle, entry->fields.at("position")));
        ExpectVector(child.GetWorldPosition(), { 36, 0, 0 });
    }

    TEST_F(TransformTests, WorldPositionSolvesAParentContainingShear)
    {
        RecordProperty("target", "Transform::SetWorldPosition / parent linear solve");
        Transform root = Create();
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(root.SetLocalScale({ 2, 3, 4 }));
        ASSERT_TRUE(root.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Forward(), 0.4f)));
        ASSERT_TRUE(parent.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.6f)));
        ASSERT_TRUE(parent.SetLocalScale({ 1, 4, 2 }));
        ASSERT_TRUE(parent.SetParent(root, ParentMode::KeepLocal));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        ASSERT_TRUE(child.SetWorldPosition({ 10, -2, 7 }));
        ExpectVector(child.GetWorldPosition(), { 10, -2, 7 });
        ExpectRotation(child.GetLocalRotation(), Quaternion::Identity());
        ExpectVector(child.GetLocalScale(), Vector3::One());
    }

    TEST_F(TransformTests, ZeroScaleRejectsWorldPositionAndKeepsLocalScaleFallback)
    {
        RecordProperty("target", "Transform World setters under zero scale");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalPosition({ 10, 2, 3 }));
        ASSERT_TRUE(parent.SetLocalScale({ 0, 2, 3 }));
        ASSERT_TRUE(child.SetLocalPosition({ 7, 8, 9 }));
        ASSERT_TRUE(child.SetLocalScale({ 4, 5, 6 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        EXPECT_FALSE(child.SetWorldPosition({ 123, 20, 30 }));
        ASSERT_TRUE(child.SetWorldScale({ 999, 8, 12 }));
        ExpectVector(child.GetLocalPosition(), { 7, 8, 9 });
        ExpectVector(child.GetLocalScale(), { 4, 4, 4 });
        ExpectVector(child.GetWorldPosition(), { 10, 18, 30 });
        ExpectVector(child.GetWorldScale(), { 0, 8, 12 });
        ExpectFinite(child.GetWorldMatrix());

        ASSERT_TRUE(parent.SetLocalScale({ 1, 2, 3 }));
        ExpectVector(child.GetWorldPosition(), { 17, 18, 30 });
        ExpectVector(child.GetWorldScale(), { 4, 8, 12 });
    }

    TEST_F(TransformTests, SingularRotatedParentRejectsWorldPositionAndTranslate)
    {
        RecordProperty("target", "Transform::SetWorldPosition and Translate / singular parent");
        Transform root = Create();
        Transform parent = Create();
        Transform child = Create();
        constexpr float ANGLE = 0.7f;
        ASSERT_TRUE(root.SetLocalScale({ 0, 2, 3 }));
        ASSERT_TRUE(parent.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Forward(), ANGLE)));
        ASSERT_TRUE(parent.SetParent(root, ParentMode::KeepLocal));
        ASSERT_TRUE(child.SetLocalPosition({ 4, 5, 6 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        const Vector3 before = child.GetWorldPosition();
        const Vector3 oldLocal = child.GetLocalPosition();
        EXPECT_FALSE(child.SetWorldPosition({ 99, before.y + 6, before.z + 9 }));
        EXPECT_EQ(child.GetLocalPosition(), oldLocal);
        ExpectVector(child.GetWorldPosition(), before);

        EXPECT_FALSE(child.Translate({ 0, 6, 9 }));
        EXPECT_EQ(child.GetLocalPosition(), oldLocal);
        ExpectVector(child.GetWorldPosition(), before);
        ExpectFinite(child.GetWorldMatrix());
    }

    TEST_F(TransformTests, KeepWorldAndUnparentPreserveAnOrdinaryWorldMatrix)
    {
        RecordProperty("target", "Transform::SetParent KeepWorld / root");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalPosition({ 10, 20, 30 }));
        ASSERT_TRUE(parent.SetLocalScale({ 2, 2, 2 }));
        ASSERT_TRUE(parent.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.6f)));
        ASSERT_TRUE(child.SetLocalPosition({ 1, 2, 3 }));
        ASSERT_TRUE(child.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Forward(), 0.2f)));
        ASSERT_TRUE(child.SetLocalScale({ 2, 3, 4 }));
        const Matrix4x4 before = child.GetWorldMatrix();
        ASSERT_TRUE(child.SetParent(parent));
        ExpectMatrix(child.GetWorldMatrix(), before);
        ASSERT_TRUE(child.SetParent(Transform{}));
        EXPECT_FALSE(child.GetParent().IsValid());
        ExpectMatrix(child.GetWorldMatrix(), before);
    }

    TEST_F(TransformTests, KeepWorldMaintainsItsTrsContractUnderNonUniformParents)
    {
        RecordProperty("target", "Transform::SetParent non-uniform KeepWorld");
        Transform first = Create();
        Transform second = Create();
        Transform child = Create();
        ASSERT_TRUE(first.SetLocalScale({ 2, 3, 4 }));
        ASSERT_TRUE(first.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.3f)));
        ASSERT_TRUE(second.SetLocalScale({ 4, 1, 2 }));
        ASSERT_TRUE(second.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Right(), 0.6f)));
        ASSERT_TRUE(child.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Forward(), 0.5f)));
        ASSERT_TRUE(child.SetLocalPosition({ 1, 2, 3 }));
        ASSERT_TRUE(child.SetParent(first, ParentMode::KeepLocal));
        const Vector3 position = child.GetWorldPosition();
        const Quaternion rotation = child.GetWorldRotation();
        const Vector3 scale = child.GetWorldScale();
        ASSERT_TRUE(child.SetParent(second));
        ExpectVector(child.GetWorldPosition(), position);
        ExpectRotation(child.GetWorldRotation(), rotation);
        ExpectVector(child.GetWorldScale(), scale);
        ExpectFinite(child.GetWorldMatrix());
    }

    TEST_F(TransformTests, KeepWorldRejectsAZeroScaleParentWithoutChangingParentOrLocal)
    {
        RecordProperty("target", "Transform::SetParent KeepWorld / reject singular new parent atomically");
        Transform oldParent = Create();
        Transform newParent = Create();
        Transform child = Create();
        ASSERT_TRUE(oldParent.SetLocalPosition({ 1, 2, 3 }));
        ASSERT_TRUE(newParent.SetLocalScale({ 0, 2, 3 }));
        ASSERT_TRUE(child.SetLocalPosition({ 7, 8, 9 }));
        ASSERT_TRUE(child.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.3f)));
        ASSERT_TRUE(child.SetLocalScale({ 4, 5, 6 }));
        ASSERT_TRUE(child.SetParent(oldParent, ParentMode::KeepLocal));
        const Matrix4x4 before = child.GetWorldMatrix();
        const Quaternion localRotation = child.GetLocalRotation();

        EXPECT_FALSE(child.SetParent(newParent));
        ASSERT_TRUE(child.GetParent().IsValid());
        ExpectVector(child.GetParent().GetWorldPosition(), oldParent.GetWorldPosition());
        ExpectVector(child.GetLocalPosition(), { 7, 8, 9 });
        ExpectRotation(child.GetLocalRotation(), localRotation);
        ExpectVector(child.GetLocalScale(), { 4, 5, 6 });
        ExpectMatrix(child.GetWorldMatrix(), before);
    }

    TEST_F(TransformTests, SetWorldMatrixPublishesCanonicalLocalTrsWithoutHiddenShear)
    {
        RecordProperty("target", "Transform::SetWorldMatrix / canonical TRS cache");
        Transform transform = Create();
        const Matrix4x4 desired = Compose({ 1, 2, 3 },
            Quaternion::FromAxisAngle(Vector3::Up(), 0.5f), { 2, 3, -4 });
        ASSERT_TRUE(transform.SetWorldMatrix(desired));
        ExpectMatrix(transform.GetWorldMatrix(), desired);

        Matrix4x4 sheared = Matrix4x4::Identity();
        sheared.m[0][1] = 0.6f;
        ASSERT_TRUE(transform.SetWorldMatrix(sheared));
        const Matrix4x4 canonical = transform.GetWorldMatrix();
        ExpectFinite(canonical);
        ExpectMatrix(canonical, Compose(transform.GetLocalPosition(), transform.GetLocalRotation(),
            transform.GetLocalScale()));
        ASSERT_TRUE(transform.SetLocalPosition(transform.GetLocalPosition()));
        ExpectMatrix(transform.GetWorldMatrix(), canonical);
    }

    TEST_F(TransformTests, WorldMatrixSetterConvertsItsTrsThroughANonUniformParent)
    {
        RecordProperty("target", "Transform::SetWorldMatrix under non-uniform parent");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalPosition({ 10, -3, 4 }));
        ASSERT_TRUE(parent.SetLocalRotation(Quaternion::FromAxisAngle(Vector3::Up(), 0.5f)));
        ASSERT_TRUE(parent.SetLocalScale({ 2, 3, 4 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        const Vector3 position(1, 2, 3);
        const Quaternion rotation = Quaternion::FromAxisAngle(Vector3::Forward(), 0.2f);
        const Vector3 scale(2, 3, 4);
        ASSERT_TRUE(child.SetWorldMatrix(Compose(position, rotation, scale)));
        ExpectVector(child.GetWorldPosition(), position);
        ExpectRotation(child.GetWorldRotation(), rotation);
        ExpectVector(child.GetWorldScale(), scale);
        ExpectFinite(child.GetWorldMatrix());
    }

    TEST_F(TransformTests, CollapsedWorldMatrixKeepsLocalThatCannotBeRecovered)
    {
        RecordProperty("target", "Transform::SetWorldMatrix rejects a singular parent and preserves local TRS");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalScale(Vector3::Zero()));
        ASSERT_TRUE(child.SetLocalPosition({ 3, 4, 5 }));
        const auto localRotation = Quaternion::FromAxisAngle(Vector3::Up(), 0.3f);
        ASSERT_TRUE(child.SetLocalRotation(localRotation));
        ASSERT_TRUE(child.SetLocalScale({ 6, 7, 8 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));

        // 親の拡縮がゼロなので World から Local を逆算できない
        Matrix4x4 collapsed;
        collapsed.m[3][0] = 10;
        collapsed.m[3][3] = 1;
        EXPECT_FALSE(child.SetWorldMatrix(collapsed));
        ExpectVector(child.GetLocalPosition(), { 3, 4, 5 });
        ExpectRotation(child.GetLocalRotation(), localRotation);
        ExpectVector(child.GetLocalScale(), { 6, 7, 8 });
        ExpectFinite(child.GetWorldMatrix());

        // 親の拡縮を戻すと、保持された Local TRS が World に反映される
        ASSERT_TRUE(parent.SetLocalScale(Vector3::One()));
        ExpectVector(child.GetWorldPosition(), { 3, 4, 5 });
        ExpectRotation(child.GetWorldRotation(), localRotation);
        ExpectVector(child.GetWorldScale(), { 6, 7, 8 });
    }

    TEST_F(TransformTests, InvalidInputsAndCyclesLeaveLocalAndParentUnchanged)
    {
        RecordProperty("target", "Transform setters input validation / cycles");
        Transform parent = Create();
        Transform child = Create();
        ASSERT_TRUE(child.SetLocalPosition({ 1, 2, 3 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        EXPECT_FALSE(parent.SetParent(child));
        EXPECT_FALSE(child.SetParent(child));
        EXPECT_FALSE(parent.GetParent().IsValid());
        EXPECT_TRUE(child.GetParent().IsValid());
        EXPECT_FALSE(child.SetParent(parent, static_cast<ParentMode>(99)));

        const float invalid = std::numeric_limits<float>::infinity();
        ASSERT_TRUE(parent.SetLocalScale(Vector3::Zero()));
        EXPECT_FALSE(child.SetLocalPosition({ invalid, 0, 0 }));
        EXPECT_FALSE(child.SetWorldPosition({ invalid, 0, 0 }));
        EXPECT_FALSE(child.SetLocalRotation({ 0, invalid, 0, 1 }));
        EXPECT_FALSE(child.SetWorldRotation({ 0, 0, invalid, 1 }));
        EXPECT_FALSE(child.SetLocalScale({ invalid, 1, 1 }));
        EXPECT_FALSE(child.SetWorldScale({ invalid, 1, 1 }));
        Matrix4x4 projection = Matrix4x4::Identity();
        projection.m[0][3] = 1;
        EXPECT_FALSE(child.SetWorldMatrix(projection));
        ExpectVector(child.GetLocalPosition(), { 1, 2, 3 });
        ExpectVector(child.GetLocalScale(), Vector3::One());
        ExpectRotation(child.GetLocalRotation(), Quaternion::Identity());
    }

    TEST_F(TransformTests, GetAllHierarchyReturnsLiveEntitiesInBreadthFirstOrder)
    {
        RecordProperty("target", "EntityHierarchy::GetAllHierarchy");
        using Hestia::EntityHierarchy;
        const auto root = ECSSystem::CreateEntity();
        const auto first = ECSSystem::CreateEntity();
        const auto second = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(first, root, ParentMode::KeepLocal));
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(leaf, first, ParentMode::KeepLocal));
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(second, root, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetActive(second, false));

        EXPECT_EQ(EntityHierarchy::GetAllHierarchy(root), (std::vector{ root, first, second, leaf }));

        // 予約済みの枝は、親の子リンクから外れる前でも列挙から除く
        ECSSystem::DestroyEntity(first);
        EXPECT_EQ(EntityHierarchy::GetAllHierarchy(root), (std::vector{ root, second }));
        EXPECT_TRUE(EntityHierarchy::GetAllHierarchy(first).empty());
    }

    TEST_F(TransformTests, DestroyReservesTheWholeSubtreeAndUnlinksSurvivingParent)
    {
        RecordProperty("target", "ECSSystem::DestroyEntity / Transform hierarchy unlink");
        const auto anchorHandle = ECSSystem::CreateEntity();
        const auto rootHandle = ECSSystem::CreateEntity();
        const auto childHandle = ECSSystem::CreateEntity();
        const auto leafHandle = ECSSystem::CreateEntity();
        Transform anchor = World::GetProcess<Transform>(anchorHandle);
        Transform root = World::GetProcess<Transform>(rootHandle);
        Transform child = World::GetProcess<Transform>(childHandle);
        Transform leaf = World::GetProcess<Transform>(leafHandle);
        ASSERT_TRUE(root.SetParent(anchor));
        ASSERT_TRUE(child.SetParent(root));
        ASSERT_TRUE(leaf.SetParent(child));
        ASSERT_TRUE(ECSSystem::SetActive(childHandle, false));
        ECSSystem::DestroyEntity(rootHandle);
        EXPECT_FALSE(root.IsValid());
        EXPECT_FALSE(child.IsValid());
        EXPECT_FALSE(leaf.IsValid());
        EXPECT_TRUE(anchor.IsValid());

        // 破棄予約の間は、非 Active の子孫も含めて実体が EndFrame まで残る
        EXPECT_NE(ECSSystem::GetComponent<Hestia::Transform>(leafHandle), nullptr);
        EXPECT_FALSE(child.SetLocalPosition({ 1, 0, 0 }));
        EXPECT_FALSE(anchor.SetParent(root));

        // EndFrame で部分木の実体を解放し、生き残った親の子リンクから外す
        ECSSystem::EndFrame();
        for (const auto handle : { rootHandle, childHandle, leafHandle })
            EXPECT_EQ(ECSSystem::GetComponent<Hestia::Transform>(handle), nullptr);
        EXPECT_TRUE(Hestia::EntityHierarchy::GetChildren(anchorHandle).empty());
        Transform replacement = Create();
        EXPECT_TRUE(replacement.IsValid());
        EXPECT_FALSE(root.IsValid());
    }

    TEST_F(TransformTests, DetachedChildSurvivesFormerParentDestruction)
    {
        RecordProperty("target", "Transform::SetParent root / destruction ownership");
        const auto parentHandle = ECSSystem::CreateEntity();
        Transform parent = World::GetProcess<Transform>(parentHandle);
        Transform child = Create();
        ASSERT_TRUE(parent.SetLocalPosition({ 2, 0, 0 }));
        ASSERT_TRUE(child.SetLocalPosition({ 3, 0, 0 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        ASSERT_TRUE(child.SetParent(Transform{}));
        ECSSystem::DestroyEntity(parentHandle);
        ECSSystem::EndFrame();
        EXPECT_TRUE(child.IsValid());
        ExpectVector(child.GetWorldPosition(), { 5, 0, 0 });
    }

    TEST_F(TransformTests, ProcessCanWriteBorrowedColumnsWithTheSameDirtyPropagation)
    {
        RecordProperty("target", "TransformProcess::SetLocalTRS column operation");
        const auto handle = ECSSystem::CreateEntity();
        Transform parent = World::GetProcess<Transform>(handle);
        Transform child = Create();
        ASSERT_TRUE(child.SetParent(parent));
        ASSERT_TRUE(Hestia::TransformProcess::SetLocalTRS(handle,
            *ECSSystem::GetComponent<Hestia::Transform>(handle),
            *ECSSystem::GetComponent<Hestia::TransformHierarchy>(handle),
            { 9, 8, 7 }, Quaternion::Identity(), Vector3::One()));
        ExpectVector(child.GetWorldPosition(), { 9, 8, 7 });
    }

    TEST(TransformCacheProcess, QueriesOnlyWorldMatricesAcrossChunks)
    {
        RecordProperty("target", "ECSWorld Cache-only Process registration / SoA column");
        Hestia::ComponentRegistry registry;
        ASSERT_TRUE(registry.Register<Hestia::Name>("Hestia::Name"));
        ASSERT_TRUE(registry.Register<Hestia::Tag>("Hestia::Tag"));
        ASSERT_TRUE(registry.Register<Hestia::Layer>("Hestia::Layer"));
        ASSERT_TRUE(registry.Register<Hestia::Transform>("Hestia::Transform"));
        ASSERT_TRUE(registry.Register<Hestia::TransformCache>("Hestia::TransformCache"));
        ASSERT_TRUE(registry.Register<Hestia::TransformHierarchy>("Hestia::TransformHierarchy"));
        Hestia::ECSWorld world(registry);
        const std::array required{
            *registry.GetId<Hestia::Name>(), *registry.GetId<Hestia::Tag>(), *registry.GetId<Hestia::Layer>(),
            *registry.GetId<Hestia::Transform>(), *registry.GetId<Hestia::TransformCache>(),
            *registry.GetId<Hestia::TransformHierarchy>()
        };
        world.Initialize(required);
        ASSERT_TRUE(world.RegisterProcess<&CollectWorldMatrices>(Hestia::ECSProcessPhase::PreRender));

        // Chunk 容量は変えられないため、既定の容量を超える数を作って複数の Chunk にまたがらせる
        constexpr size_t ENTITY_COUNT = 200;
        for (size_t index = 0; index < ENTITY_COUNT; ++index)
        {
            const auto handle = world.CreateEntity(required);
            world.GetComponent<Hestia::TransformCache>(handle)->worldMatrix.Translate(static_cast<float>(index), 0, 0);
        }
        const std::array cacheOnly{ *registry.GetId<Hestia::TransformCache>() };
        const auto archetypes = world.QueryArchetypes(cacheOnly);
        ASSERT_EQ(archetypes.size(), 1u);
        ASSERT_GT(archetypes.front()->GetChunkCount(), 1u);

        // Cache だけを読む Process が、全 Chunk の World 行列を受け取る
        g_renderPositions.clear();
        world.Run(Hestia::ECSProcessPhase::PreRender);
        ASSERT_EQ(g_renderPositions.size(), ENTITY_COUNT);
        std::sort(g_renderPositions.begin(), g_renderPositions.end());
        for (size_t index = 0; index < g_renderPositions.size(); ++index)
            EXPECT_FLOAT_EQ(g_renderPositions[index], static_cast<float>(index));
    }

    TEST_F(TransformTests, StaticFollowsBothDirectionsOfTheHierarchyWithoutChangingSiblings)
    {
        RecordProperty("target", "TransformProcess::SetStatic");
        using Hestia::TransformProcess;
        const auto root = ECSSystem::CreateEntity();
        const auto parent = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto grandchild = ECSSystem::CreateEntity();
        const auto sibling = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(parent, root, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(child, parent, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(grandchild, child, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(sibling, parent, ParentMode::KeepLocal));

        // ON は祖先と子孫へ広がり、兄弟には触れない。変更した Entity を返す
        const auto enabled = TransformProcess::SetStatic(child, true);
        ASSERT_TRUE(enabled);
        EXPECT_TRUE(std::ranges::is_permutation(*enabled, std::vector{ root, parent, child, grandchild }));
        for (const auto entity : { root, parent, child, grandchild })
            EXPECT_TRUE(IsStatic(entity));
        EXPECT_FALSE(IsStatic(sibling));

        // OFF は対象と子孫だけを Dynamic に戻し、祖先は Static のまま残す
        const auto disabled = TransformProcess::SetStatic(child, false);
        ASSERT_TRUE(disabled);
        EXPECT_TRUE(std::ranges::is_permutation(*disabled, std::vector{ child, grandchild }));
        EXPECT_TRUE(IsStatic(root));
        EXPECT_TRUE(IsStatic(parent));
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(grandchild));
        EXPECT_FALSE(IsStatic(sibling));

        // 途中の親を OFF にすると、その下の子孫まで Dynamic になる
        ASSERT_TRUE(TransformProcess::SetStatic(child, true));
        EXPECT_TRUE(IsStatic(grandchild));
        ASSERT_TRUE(TransformProcess::SetStatic(parent, false));
        EXPECT_TRUE(IsStatic(root));
        EXPECT_FALSE(IsStatic(parent));
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(grandchild));
    }

    TEST_F(TransformTests, ReparentToDynamicClearsStaticOnlyAfterKeepWorldSucceeds)
    {
        RecordProperty("target", "TransformProcess::SetParent KeepWorld / Static release");
        using namespace Hestia;
        const auto from = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        const auto to = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, from, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetStatic(child, true));

        // 逆算できない親への KeepWorld は失敗し、親も Static も変えない
        auto target = World::GetProcess<HestiaGame::Transform>(to);
        ASSERT_TRUE(target.SetLocalScale(Vector3::Zero()));
        EXPECT_FALSE(TransformProcess::SetParent(child, to, ParentMode::KeepWorld));
        EXPECT_EQ(EntityHierarchy::GetParent(child), from);
        EXPECT_TRUE(IsStatic(child));
        EXPECT_TRUE(IsStatic(leaf));

        // 成功した場合だけ、Dynamic の親の下へ移った部分木の Static を外す
        ASSERT_TRUE(target.SetLocalScale(Vector3::One()));
        ASSERT_TRUE(target.SetLocalPosition({ 5.0f, 0.0f, 0.0f }));
        auto childTransform = World::GetProcess<HestiaGame::Transform>(child);
        const auto before = childTransform.GetWorldMatrix();
        ASSERT_TRUE(TransformProcess::SetParent(child, to, ParentMode::KeepWorld));
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_EQ(EntityHierarchy::GetParent(leaf), child);
        ExpectMatrix(childTransform.GetWorldMatrix(), before);
        EXPECT_TRUE(IsStatic(from));
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(leaf));
    }

    TEST_F(TransformTests, StaticEntityCanAddAndFindMeshRendererByProcessMembership)
    {
        RecordProperty("target", "ECSSystem::AddProcess / EntityAPI::FindEntitiesWithProcess / StaticTag");
        using namespace Hestia;
        const auto entity = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetStatic(entity, true));
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(entity);
        ASSERT_NE(ECSSystem::GetComponent<MeshRenderer>(entity), nullptr);
        EXPECT_TRUE(IsStatic(entity));

        // Run は Static を除くが、Process への所属は Component の構成で決まる
        const auto processes = ECSSystem::GetProcesses();
        const auto meshRenderer = std::ranges::find(processes, "Mesh Renderer", &RegisteredProcess::name);
        ASSERT_NE(meshRenderer, processes.end());
        const auto found = m_entityAPI.FindEntitiesWithProcess(meshRenderer->handle);
        ASSERT_EQ(found.size, 1u);
        EXPECT_EQ(found.data[0], entity);
    }

    TEST_F(TransformTests, SetEntityStaticHistoryRestoresOnlyChangedEntitiesAndMarksSceneDirty)
    {
        using namespace Hestia;
        const auto root = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetStatic(root, true));
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, root, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));

        EditorCommandHistory history;
        size_t changes = 0;
        const auto changed = [&](AssetGuid target)
        {
            EXPECT_FALSE(target);
            ++changes;
        };

        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(child, true));
        history.ApplyPending(changed);
        ASSERT_TRUE(history.CanUndo());
        EXPECT_TRUE(IsStatic(child));
        EXPECT_TRUE(IsStatic(leaf));

        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(child, true));
        history.ApplyPending(changed);
        EXPECT_EQ(changes, 1u);

        history.RequestUndo();
        history.ApplyPending(changed);
        EXPECT_TRUE(IsStatic(root));
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(leaf));

        history.RequestRedo();
        history.ApplyPending(changed);
        EXPECT_TRUE(IsStatic(root));
        EXPECT_TRUE(IsStatic(child));
        EXPECT_TRUE(IsStatic(leaf));

        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(child, false));
        history.ApplyPending(changed);
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(leaf));

        history.RequestUndo();
        history.ApplyPending(changed);
        EXPECT_TRUE(IsStatic(child));
        EXPECT_TRUE(IsStatic(leaf));
        EXPECT_EQ(changes, 5u);
    }

    TEST_F(TransformTests, StaticHistoryResolvesDescendantsAfterDeleteIsUndone)
    {
        using namespace Hestia;
        const auto root = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(leaf, root, ParentMode::KeepLocal));

        EditorCommandHistory history;
        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(root, true));
        history.EnqueueSceneEdit(std::make_unique<DeleteEntitiesCmd>(
            std::vector{ root }, history, *m_runtimeAPI, m_runtime));
        history.ApplyPending();
        ECSSystem::EndFrame();

        history.RequestUndo();
        history.ApplyPending();
        auto restoredRoot = root;
        auto restoredLeaf = leaf;
        ASSERT_TRUE(history.ResolveEntity(restoredRoot));
        ASSERT_TRUE(history.ResolveEntity(restoredLeaf));
        EXPECT_NE(restoredRoot, root);
        EXPECT_NE(restoredLeaf, leaf);
        EXPECT_TRUE(IsStatic(restoredRoot));
        EXPECT_TRUE(IsStatic(restoredLeaf));

        history.RequestUndo();
        history.ApplyPending();
        EXPECT_FALSE(IsStatic(restoredRoot));
        EXPECT_FALSE(IsStatic(restoredLeaf));

        history.RequestRedo();
        history.ApplyPending();
        EXPECT_TRUE(IsStatic(restoredRoot));
        EXPECT_TRUE(IsStatic(restoredLeaf));
    }

    TEST_F(TransformTests, ReparentHistoryRestoresTheStaticTagsClearedByMoving)
    {
        using namespace Hestia;
        const auto from = ECSSystem::CreateEntity();
        const auto to = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, from, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetStatic(child, true));

        EditorCommandHistory history;
        history.EnqueueSceneEdit(std::make_unique<ReparentEntityCmd>(child, to));
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(leaf));

        history.RequestUndo();
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), from);
        EXPECT_TRUE(IsStatic(child));
        EXPECT_TRUE(IsStatic(leaf));

        history.RequestRedo();
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_FALSE(IsStatic(child));
        EXPECT_FALSE(IsStatic(leaf));
    }

    TEST_F(TransformTests, FacadeDoesNotOwnItsEntity)
    {
        RecordProperty("target", "World::GetProcess facade lifetime / Entity ownership");
        const auto entity = ECSSystem::CreateEntity();
        {
            Transform facade = World::GetProcess<Transform>(entity);
            ASSERT_TRUE(facade.IsValid());
        }

        EXPECT_TRUE(ECSSystem::IsLive(entity));
    }
}
