/*=============================================================================

 File   : TransformTests.cpp
 Desc   : Transformの公開操作、階層更新、特異な親とECS寿命の契約を検証する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <crtdbg.h>
#include <limits>
#include <vector>

#include "ECS/ECSSystem.h"
#include "ECS/Component.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Command/EntityHierarchyCommands.h"
#include "Editor/Command/SetComponentPropertyCmd.h"
#include "Graphics/MeshRenderer.h"
#include "Transform/EntityHierarchy.h"
#include "Engine/Include/API/ECSProcess/TransformAPI.h"
#include "Engine/Include/API/GameEngineAPI.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/TimeAPI.h"
#include "GameCore/Include/ECSFacade/Transform.h"
#include "GameCore/Include/Runtime/World.h"
#include "Engine/Include/Time/TimeSystem.h"
#include "Transform/TransformProcess.h"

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

    void ExpectMatrix(const Matrix4x4_SIMD& actual, const Matrix4x4_SIMD& expected)
    {
        for (size_t index = 0; index < 16; ++index)
            EXPECT_NEAR(actual.At(index), expected.At(index), TOLERANCE) << index;
    }

    void ExpectRotation(const Quaternion& actual, const Quaternion& expected)
    {
        ExpectMatrix(Quaternion_SIMD::Load(actual).ToMatrix(), Quaternion_SIMD::Load(expected).ToMatrix());
    }

    void ExpectFinite(const Matrix4x4_SIMD& matrix)
    {
        for (size_t index = 0; index < 16; ++index)
            EXPECT_TRUE(std::isfinite(matrix.At(index))) << index;
    }

    Matrix4x4_SIMD Compose(const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        Matrix4x4_SIMD result = Matrix4x4_SIMD::Scaling(scale.x, scale.y, scale.z);
        result *= Quaternion_SIMD::Load(rotation).ToMatrix();
        result.Translate(position.x, position.y, position.z);
        return result;
    }

    std::vector<float> g_renderPositions;

    void CollectWorldMatrices(size_t count, const Hestia::Entity*, Hestia::Read<Hestia::TransformCache> caches)
    {
        for (size_t index = 0; index < count; ++index)
            g_renderPositions.push_back(caches[index].m_worldMatrix[3][0]);
    }

    class TransformTests : public testing::Test
    {
    protected:
        void SetUp() override
        {
            m_timeSystem.Initialize();
            m_time.Initialize(&m_timeSystem);
            ASSERT_TRUE(m_system.Initialize({ 1024 }));
            m_ecsInitialized = true;
            m_entityAPI = ECSSystem::CreateEntityAPI();
            m_engineAPI = { &m_time, &m_entityAPI, &m_system.GetProcessAPI() };
            m_runtimeAPI = GetGameRuntimeAPI();
            ASSERT_NE(m_runtimeAPI, nullptr);
            m_runtime = m_runtimeAPI->Create(&m_engineAPI);
            ASSERT_NE(m_runtime, nullptr);
        }

        void TearDown() override
        {
            if (m_runtime != nullptr)
                m_runtimeAPI->Destroy(m_runtime);
            if (m_ecsInitialized)
                m_system.Finalize();
            m_time.Finalize();
            m_timeSystem.Finalize();
        }

        Transform Create()
        {
            return World::GetProcess<Transform>(ECSSystem::CreateEntity());
        }

        Hestia::ECSSystem m_system;
        Hestia::TimeSystem m_timeSystem;
        Hestia::TimeAPI m_time;
        Hestia::EntityAPI m_entityAPI;
        Hestia::GameEngineAPI m_engineAPI;
        const Hestia::GameRuntimeAPI* m_runtimeAPI = nullptr;
        void* m_runtime = nullptr;
        bool m_ecsInitialized = false;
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
        ExpectMatrix(transform.GetWorldMatrix(), Matrix4x4_SIMD::Identity());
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

    TEST_F(TransformTests, PreRenderPublishesAContiguousMatrixOnlyColumnIncludingInactive)
    {
        RecordProperty("target", "TransformProcess::Run / TransformCache column");
        static_assert(sizeof(Hestia::TransformCache) == sizeof(Matrix4x4_SIMD));
        const auto parentHandle = ECSSystem::CreateEntity();
        const auto childHandle = ECSSystem::CreateEntity();
        Transform parent = World::GetProcess<Transform>(parentHandle);
        Transform child = World::GetProcess<Transform>(childHandle);
        ASSERT_TRUE(parent.SetLocalPosition({ 4, 0, 0 }));
        ASSERT_TRUE(child.SetLocalPosition({ 3, 0, 0 }));
        ASSERT_TRUE(child.SetParent(parent, ParentMode::KeepLocal));
        ECSSystem::GetEntity(parentHandle)->SetActive(false);
        ECSSystem::Run(Hestia::ECSProcessPhase::PreRender);

        const auto* first = ECSSystem::GetComponent<Hestia::TransformCache>(parentHandle);
        const auto* second = ECSSystem::GetComponent<Hestia::TransformCache>(childHandle);
        ASSERT_EQ(reinterpret_cast<uintptr_t>(second) - reinterpret_cast<uintptr_t>(first),
            sizeof(Hestia::TransformCache));
        g_renderPositions.clear();
        CollectWorldMatrices(2, nullptr, Hestia::Read<Hestia::TransformCache>(first));
        ASSERT_EQ(g_renderPositions.size(), 2u);
        EXPECT_FLOAT_EQ(g_renderPositions[0], 4.0f);
        EXPECT_FLOAT_EQ(g_renderPositions[1], 7.0f);
        ExpectVector(child.GetWorldPosition(), { 7, 0, 0 });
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

        using Position = Hestia::InspectorDetail::MemberBinding<&Hestia::Transform::m_localPosition>;
        const Hestia::InspectorDetail::PropertyAccess<Vector3> access{
            .m_resolveMember = &Position::Resolve,
            .m_setter = &Hestia::TransformAPIImpl::SetLocalPosition
        };
        Hestia::EditorCommandHistory history;
        history.EnqueueSceneEdit(
            std::make_unique<Hestia::SetComponentPropertyCmd<Vector3>>(handle, access, Vector3{ 16, 0, 0 }));
        history.ApplyPending();
        ExpectVector(child.GetWorldPosition(), { 26, 0, 0 });
        const auto saved = ECSSystem::SaveEntity(handle);
        ASSERT_TRUE(saved);
        const auto entry = std::ranges::find(saved->m_components, info.name, &Hestia::SerializedComponent::m_typeName);
        ASSERT_NE(entry, saved->m_components.end());
        ASSERT_TRUE(entry->m_fields.contains("position"));
        EXPECT_EQ(entry->m_fields.at("position"), Hestia::SerializeDetail::ToSerializedValue(Vector3{ 16, 0, 0 }));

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
        ASSERT_TRUE(field->write(component, handle, entry->m_fields.at("position")));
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
        const Matrix4x4_SIMD before = child.GetWorldMatrix();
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
        const Matrix4x4_SIMD before = child.GetWorldMatrix();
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
        const Matrix4x4_SIMD desired = Compose({ 1, 2, 3 },
            Quaternion::FromAxisAngle(Vector3::Up(), 0.5f), { 2, 3, -4 });
        ASSERT_TRUE(transform.SetWorldMatrix(desired));
        ExpectMatrix(transform.GetWorldMatrix(), desired);

        Matrix4x4_SIMD sheared = Matrix4x4_SIMD::Identity();
        sheared[0][1] = 0.6f;
        ASSERT_TRUE(transform.SetWorldMatrix(sheared));
        const Matrix4x4_SIMD canonical = transform.GetWorldMatrix();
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
        Matrix4x4_SIMD collapsed;
        collapsed[3][0] = 10;
        collapsed[3][3] = 1;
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
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        projection[0][3] = 1;
        EXPECT_FALSE(child.SetWorldMatrix(projection));
        ExpectVector(child.GetLocalPosition(), { 1, 2, 3 });
        ExpectVector(child.GetLocalScale(), Vector3::One());
        ExpectRotation(child.GetLocalRotation(), Quaternion::Identity());
    }

    TEST_F(TransformTests, GetAllHierarchyReturnsLiveEntitiesInBreadthFirstOrder)
    {
        RecordProperty("target", "TransformProcess::GetAllHierarchy");
        const auto root = ECSSystem::CreateEntity();
        const auto first = ECSSystem::CreateEntity();
        const auto second = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(first, root, ParentMode::KeepLocal));
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(leaf, first, ParentMode::KeepLocal));
        ASSERT_TRUE(Hestia::TransformProcess::SetParent(second, root, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetActive(second, false));

        EXPECT_EQ(Hestia::TransformProcess::GetAllHierarchy(root), (std::vector{ root, first, second, leaf }));

        // 予約済みの枝は、親の子リンクから外れる前でも列挙から除く
        ECSSystem::DestroyEntity(first);
        EXPECT_EQ(Hestia::TransformProcess::GetAllHierarchy(root), (std::vector{ root, second }));
        EXPECT_TRUE(Hestia::TransformProcess::GetAllHierarchy(first).empty());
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
        ECSSystem::GetEntity(childHandle)->SetActive(false);
        ECSSystem::DestroyEntity(rootHandle);
        EXPECT_FALSE(root.IsValid());
        EXPECT_FALSE(child.IsValid());
        EXPECT_FALSE(leaf.IsValid());
        EXPECT_TRUE(anchor.IsValid());
        EXPECT_TRUE(ECSSystem::GetEntity(leafHandle)->IsDestroy());
        EXPECT_FALSE(child.SetLocalPosition({ 1, 0, 0 }));
        EXPECT_FALSE(anchor.SetParent(root));

        ECSSystem::EndFrame();
        EXPECT_EQ(ECSSystem::GetEntity(rootHandle), nullptr);
        EXPECT_EQ(ECSSystem::GetEntity(childHandle), nullptr);
        EXPECT_EQ(ECSSystem::GetEntity(leafHandle), nullptr);
        EXPECT_TRUE(ECSSystem::GetComponent<Hestia::TransformHierarchy>(anchorHandle)->m_children.empty());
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
        ASSERT_TRUE(Hestia::TransformProcess::SetLocalTRS(
            *ECSSystem::GetComponent<Hestia::Transform>(handle),
            *ECSSystem::GetComponent<Hestia::TransformHierarchy>(handle),
            { 9, 8, 7 }, Quaternion::Identity(), Vector3::One()));
        ExpectVector(child.GetWorldPosition(), { 9, 8, 7 });
    }

    TEST_F(TransformTests, InvalidGetHasADebugAssertion)
    {
        RecordProperty("target", "Transform invalid getter assertion");
#ifndef NDEBUG
        EXPECT_DEATH({
            _set_error_mode(_OUT_TO_STDERR);
            _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
            _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
            _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
            Transform{}.GetWorldMatrix();
        }, "Transform Get requires a live Entity");
#endif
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
        Hestia::ECSWorld world(registry, 1024);
        const std::array required{
            *registry.GetId<Hestia::Name>(), *registry.GetId<Hestia::Tag>(), *registry.GetId<Hestia::Layer>(),
            *registry.GetId<Hestia::Transform>(), *registry.GetId<Hestia::TransformCache>(),
            *registry.GetId<Hestia::TransformHierarchy>()
        };
        ASSERT_TRUE(world.Initialize(required));
        ASSERT_TRUE(world.RegisterProcess<&CollectWorldMatrices>(Hestia::ECSProcessPhase::PreRender));
        for (int index = 0; index < 12; ++index)
        {
            const auto handle = world.CreateEntity();
            const float position = static_cast<float>(index);
            auto& transform = *world.GetComponent<Hestia::Transform>(handle);
            transform.m_localPosition.x = position;
            transform.m_localMatrix.Translate(position, 0, 0);
            world.GetComponent<Hestia::TransformCache>(handle)->m_worldMatrix.Translate(position, 0, 0);
        }
        g_renderPositions.clear();
        world.Run(Hestia::ECSProcessPhase::PreRender);
        ASSERT_EQ(g_renderPositions.size(), 12u);
        std::sort(g_renderPositions.begin(), g_renderPositions.end());
        for (size_t index = 0; index < g_renderPositions.size(); ++index)
            EXPECT_FLOAT_EQ(g_renderPositions[index], static_cast<float>(index));
    }

    TEST_F(TransformTests, StaticFollowsBothDirectionsOfTheHierarchyWithoutChangingSiblings)
    {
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

        ASSERT_TRUE(ECSSystem::SetStatic(child, true));
        for (const auto entity : { root, parent, child, grandchild })
            EXPECT_TRUE(ECSSystem::IsStatic(entity));
        EXPECT_FALSE(ECSSystem::IsStatic(sibling));

        ASSERT_TRUE(ECSSystem::SetStatic(child, false));
        EXPECT_TRUE(ECSSystem::IsStatic(root));
        EXPECT_TRUE(ECSSystem::IsStatic(parent));
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(grandchild));
        EXPECT_FALSE(ECSSystem::IsStatic(sibling));

        ASSERT_TRUE(ECSSystem::AddTag<Hestia::StaticTag>(child));
        EXPECT_TRUE(ECSSystem::IsStatic(grandchild));
        ASSERT_TRUE(ECSSystem::RemoveTag<Hestia::StaticTag>(parent));
        EXPECT_TRUE(ECSSystem::IsStatic(root));
        EXPECT_FALSE(ECSSystem::IsStatic(parent));
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(grandchild));
    }

    TEST_F(TransformTests, ReparentToDynamicClearsStaticOnlyAfterKeepWorldSucceeds)
    {
        using namespace Hestia;
        const auto from = ECSSystem::CreateEntity();
        const auto child = ECSSystem::CreateEntity();
        const auto leaf = ECSSystem::CreateEntity();
        const auto to = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetParent(child, from, ParentMode::KeepLocal));
        ASSERT_TRUE(TransformProcess::SetParent(leaf, child, ParentMode::KeepLocal));
        ASSERT_TRUE(ECSSystem::SetStatic(child, true));

        auto target = World::GetProcess<HestiaGame::Transform>(to);
        ASSERT_TRUE(target.SetLocalScale(Vector3::Zero()));
        EXPECT_FALSE(TransformProcess::SetParent(child, to, ParentMode::KeepWorld));
        EXPECT_EQ(EntityHierarchy::GetParent(child), from);
        EXPECT_TRUE(ECSSystem::IsStatic(child));
        EXPECT_TRUE(ECSSystem::IsStatic(leaf));

        ASSERT_TRUE(target.SetLocalScale(Vector3::One()));
        ASSERT_TRUE(target.SetLocalPosition({ 5.0f, 0.0f, 0.0f }));
        auto childTransform = World::GetProcess<HestiaGame::Transform>(child);
        const auto before = childTransform.GetWorldMatrix();
        ASSERT_TRUE(TransformProcess::SetParent(child, to, ParentMode::KeepWorld));
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_EQ(EntityHierarchy::GetParent(leaf), child);
        ExpectMatrix(childTransform.GetWorldMatrix(), before);
        EXPECT_TRUE(ECSSystem::IsStatic(from));
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(leaf));
    }

    TEST_F(TransformTests, StaticEntityCanAddAndFindMeshRendererByProcessMembership)
    {
        using namespace Hestia;
        const auto entity = ECSSystem::CreateEntity();
        ASSERT_TRUE(ECSSystem::SetStatic(entity, true));
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(entity);
        ASSERT_NE(ECSSystem::GetComponent<MeshRenderer>(entity), nullptr);
        EXPECT_TRUE(ECSSystem::IsStatic(entity));

        const auto* registry = ECSSystem::GetRegistry();
        const auto process = ECSProcess::Create<&MeshRendererProcess::Run, MeshRendererProcess::Components>(
            *registry, ECSProcessPhase::PreRender);
        ASSERT_TRUE(process);
        ASSERT_TRUE(process->IsIncludedIn(*ECSSystem::GetLiveEntitySlot(entity)->m_archetype));

        const auto processes = ECSSystem::GetEditorProcesses();
        const auto meshRenderer = std::ranges::find(processes, "Mesh Renderer", &EditorProcess::m_name);
        ASSERT_NE(meshRenderer, processes.end());
        const auto found = m_entityAPI.FindEntitiesWithProcess(meshRenderer->m_handle);
        ASSERT_EQ(found.size, 1u);
        EXPECT_EQ(found.data[0], entity);
    }

    TEST_F(TransformTests, SetEntityStaticHistoryRestoresOnlyChangedEntitiesAndMarksSceneDirty)
    {
        using namespace Hestia;
        const auto root = ECSSystem::CreateEntity();
        ASSERT_TRUE(ECSSystem::SetStatic(root, true));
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
        EXPECT_TRUE(ECSSystem::IsStatic(child));
        EXPECT_TRUE(ECSSystem::IsStatic(leaf));

        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(child, true));
        history.ApplyPending(changed);
        EXPECT_EQ(changes, 1u);

        history.RequestUndo();
        history.ApplyPending(changed);
        EXPECT_TRUE(ECSSystem::IsStatic(root));
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(leaf));

        history.RequestRedo();
        history.ApplyPending(changed);
        EXPECT_TRUE(ECSSystem::IsStatic(root));
        EXPECT_TRUE(ECSSystem::IsStatic(child));
        EXPECT_TRUE(ECSSystem::IsStatic(leaf));

        history.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(child, false));
        history.ApplyPending(changed);
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(leaf));

        history.RequestUndo();
        history.ApplyPending(changed);
        EXPECT_TRUE(ECSSystem::IsStatic(child));
        EXPECT_TRUE(ECSSystem::IsStatic(leaf));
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
        EXPECT_TRUE(ECSSystem::IsStatic(restoredRoot));
        EXPECT_TRUE(ECSSystem::IsStatic(restoredLeaf));

        history.RequestUndo();
        history.ApplyPending();
        EXPECT_FALSE(ECSSystem::IsStatic(restoredRoot));
        EXPECT_FALSE(ECSSystem::IsStatic(restoredLeaf));

        history.RequestRedo();
        history.ApplyPending();
        EXPECT_TRUE(ECSSystem::IsStatic(restoredRoot));
        EXPECT_TRUE(ECSSystem::IsStatic(restoredLeaf));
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
        ASSERT_TRUE(ECSSystem::SetStatic(child, true));

        EditorCommandHistory history;
        history.EnqueueSceneEdit(std::make_unique<ReparentEntityCmd>(child, to));
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(leaf));

        history.RequestUndo();
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), from);
        EXPECT_TRUE(ECSSystem::IsStatic(child));
        EXPECT_TRUE(ECSSystem::IsStatic(leaf));

        history.RequestRedo();
        history.ApplyPending();
        EXPECT_EQ(EntityHierarchy::GetParent(child), to);
        EXPECT_FALSE(ECSSystem::IsStatic(child));
        EXPECT_FALSE(ECSSystem::IsStatic(leaf));
    }

    TEST_F(TransformTests, FacadeDoesNotOwnItsEntity)
    {
        RecordProperty("target", "World::GetProcess facade lifetime / Entity ownership");
        const auto entity = ECSSystem::CreateEntity();
        {
            Transform facade = World::GetProcess<Transform>(entity);
            ASSERT_TRUE(facade.IsValid());
        }

        EXPECT_NE(ECSSystem::GetEntity(entity), nullptr);
    }
}
