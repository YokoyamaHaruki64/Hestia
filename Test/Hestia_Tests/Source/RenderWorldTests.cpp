/*=============================================================================

 File   : RenderWorldTests.cpp
 Desc   : GPU を使わず視錐台判定と Static 差分、描画列の展開を検証する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "ECS/ECSSystem.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "Graphics/RenderCommand.h"
#include "Graphics/RenderWorld.h"

namespace
{
    using namespace Hestia;

    TEST(RenderWorldTests, LocalBoundsIncludeAllPositionsAndResetForEmptyMesh)
    {
        Mesh mesh;
        mesh.positions = { {{ 2, -8, 3 }}, {{ 6, -4, 3 }}, {{ 4, -10, 7 }} };
        mesh.ComputeBounds();
        EXPECT_EQ(mesh.boundsCenter, (Vector3{ 4, -7, 5 }));
        EXPECT_EQ(mesh.boundsExtents, (Vector3{ 2, 3, 2 }));

        mesh.positions.clear();
        mesh.ComputeBounds();
        EXPECT_EQ(mesh.boundsCenter, Vector3::Zero());
        EXPECT_EQ(mesh.boundsExtents, Vector3::Zero());
    }

    TEST(RenderWorldTests, ArvoIncludesTranslationReflectionAndShear)
    {
        // x' = -2y + z + 10, y' = 3x - 5, z' = -4z + 1
        const Matrix4x4_SIMD matrix(
            0, 3, 0, 0, -2, 0, 0, 0, 1, 0, -4, 0, 10, -5, 1, 1);
        Vector3 center, extents;
        BoundsSoA::TransformBounds({ 2, 3, 4 }, { 1, 2, 3 }, matrix, center, extents);
        EXPECT_EQ(center, (Vector3{ 8, 1, -15 }));
        EXPECT_EQ(extents, (Vector3{ 7, 3, 12 }));
    }

    TEST(RenderWorldTests, OrthographicPlanesUseZeroToOneDepthAndAcceptTouchingBoxes)
    {
        const auto planes = FrustumPlanes::FromViewProjection(
            Matrix4x4_SIMD::OrthographicOffCenterLH(-2, 6, -4, 4, -3, 5));
        const std::array<float, 6> distances{ 2, 6, 4, 4, 3, 5 };
        EXPECT_EQ(planes.d, distances);

        // 6 面それぞれで接触と完全な離脱を対にする
        BoundsSoA bounds;
        for (auto point : { Vector3{ -3, 0, 0 }, Vector3{ 7, 0, 0 }, Vector3{ 0, -5, 0 },
            Vector3{ 0, 5, 0 }, Vector3{ 0, 0, -4 }, Vector3{ 0, 0, 6 } })
        {
            bounds.PushBack(point, Vector3::One());
            bounds.PushBack(point, Vector3::Zero());
        }
        std::vector<uint32_t> visible;
        bounds.CullFrustum(planes, visible);
        EXPECT_EQ(visible, (std::vector<uint32_t>{ 0, 2, 4, 6, 8, 10 }));
    }

    TEST(RenderWorldTests, TranslatedPerspectiveNormalizesAllPlanes)
    {
        auto matrix = Matrix4x4_SIMD::Translation(-10, 0, 0);
        matrix *= Matrix4x4_SIMD::PerspectiveFovLH(std::numbers::pi_v<float> * 0.5f, 1, 1, 9);
        const auto planes = FrustumPlanes::FromViewProjection(matrix);
        for (std::size_t i = 0; i < 6; ++i)
            EXPECT_NEAR(std::hypot(planes.nx[i], planes.ny[i], planes.nz[i]), 1.0f, 1e-5f);

        BoundsSoA bounds;
        bounds.PushBack({ 10, 0, 0.5f }, {});
        bounds.PushBack({ 10, 0, 1 }, {});
        bounds.PushBack({ 7, 0, 2 }, {});
        bounds.PushBack({ 7, 0, 4 }, {});
        bounds.PushBack({ 10, 0, 10 }, {});
        bounds.PushBack({ 10, 0, 10 }, { 0, 0, 1 });
        std::vector<uint32_t> visible;
        bounds.CullFrustum(planes, visible);
        EXPECT_EQ(visible, (std::vector<uint32_t>{ 1, 3, 5 }));
    }

    TEST(RenderWorldTests, LastBlockMasksUnusedLanesAfterShrinkAndReuse)
    {
        BoundsSoA bounds;
        bounds.Reserve(7);
        for (int i = 0; i < 8; ++i)
            bounds.PushBack({}, {});

        std::vector<uint32_t> visible;
        const auto frustum = FrustumPlanes::FromViewProjection(Matrix4x4_SIMD::Identity());
        while (bounds.Size() > 0)
        {
            bounds.CullFrustum(frustum, visible);
            ASSERT_EQ(visible.size(), bounds.Size());
            EXPECT_EQ(visible.back(), bounds.Size() - 1);
            bounds.SwapAndPop(0);
        }
        bounds.CullFrustum(frustum, visible);
        EXPECT_TRUE(visible.empty());
        bounds.PushBack({ 3, 0, 0 }, {});
        bounds.CullFrustum(frustum, visible);
        EXPECT_TRUE(visible.empty());
    }

    TEST(RenderWorldTests, StaticRowsTrackBoundsGenerationAndMovedEntity)
    {
        MaterialShaderPass pass;
        pass.info.renderType = RenderType::Forward;
        auto shader = MaterialShader::Create("Static", {}, 0, { pass });
        ASSERT_NE(shader, nullptr);
        DXMaterial material{ shader.get() };
        DXMesh mesh;
        mesh.subMeshes.resize(1);
        mesh.boundsExtents = { 0.5f, 0.5f, 0 };
        RenderWorld world;
        std::vector<Matrix4x4_SIMD> objects;
        std::vector<RenderItem> items;
        std::vector<DrawCommand> commands;
        const auto collect = [&]
        {
            world.CollectVisible(FrustumPlanes::FromViewProjection(Matrix4x4_SIMD::Identity()),
                RenderType::Forward, objects, items, commands);
        };

        // 同じ Handle の移動で可視性と色が変わり、件数は増えない
        const EntityHandle a{ 45, 1 }, b{ 3, 1 }, next{ 3, 2 };
        world.UpsertStatic(a, &mesh, { &material }, Matrix4x4_SIMD::Translation(5, 0, 0), {});
        collect();
        EXPECT_TRUE(commands.empty());
        world.UpsertStatic(a, &mesh, { &material }, Matrix4x4_SIMD::Translation(1.5f, 0, 0), {});
        ASSERT_EQ(world.StaticCount(), 1u);
        collect();
        ASSERT_EQ(objects.size(), 1u);
        EXPECT_EQ(objects.front()[3][0], 1.5f);

        // 末尾を先頭へ移した後も旧世代の削除が新世代へ波及しない
        world.UpsertStatic(b, &mesh, { &material }, Matrix4x4_SIMD::Translation(0, 0.5f, 0), {});
        world.RemoveStatic(a);
        collect();
        ASSERT_EQ(objects.size(), 1u);
        EXPECT_EQ(objects.front()[3][1], 0.5f);
        world.UpsertStatic(next, &mesh, { &material }, Matrix4x4_SIMD::Identity(), {});
        world.RemoveStatic(b);
        EXPECT_EQ(world.StaticCount(), 1u);
        world.RemoveStatic(next);
        EXPECT_EQ(world.StaticCount(), 0u);
        world.UpsertStatic(a, &mesh, { &material }, Matrix4x4_SIMD::Identity(), {});
        world.ClearStatic();
        collect();
        EXPECT_TRUE(objects.empty());
        EXPECT_TRUE(items.empty());
        EXPECT_TRUE(commands.empty());
    }

    TEST(RenderWorldTests, CollectsOnlyMatchingPassesAndReusesDynamicSlotsPerFrame)
    {
        MaterialShaderPass forward, shadow;
        forward.info.renderType = RenderType::Forward;
        shadow.info.renderType = RenderType::ShadowCaster;
        auto first = MaterialShader::Create("Forward", {}, 0, { forward, forward });
        auto second = MaterialShader::Create("Shadow", {}, 0, { shadow });
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        DXMaterial material{ first.get() };
        DXMaterial caster{ second.get() };
        DXMesh mesh;
        mesh.subMeshes.resize(2);
        RenderWorld world;
        const auto identity = Matrix4x4_SIMD::Identity();
        world.UpsertStatic({ 1, 1 }, &mesh, { nullptr, &material }, identity, {});

        world.BeginDynamicFrame(2, 4);
        const std::array<const DXMaterial*, 2> slots{ &caster, &material };
        world.PushDynamic(&mesh, slots, Matrix4x4_SIMD::Translation(5, 0, 0), {});
        world.PushDynamic(&mesh, slots, identity, {});

        std::vector<Matrix4x4_SIMD> objects;
        std::vector<RenderItem> items;
        std::vector<DrawCommand> commands;
        const auto collect = [&](RenderType type, const Matrix4x4_SIMD& view)
        {
            world.CollectVisible(FrustumPlanes::FromViewProjection(view), type, objects, items, commands);
        };

        // 同じ SubMesh の複数 Pass と、異なるビューの可視範囲を区別する
        collect(RenderType::Forward, identity);
        ASSERT_EQ(objects.size(), 2u);
        ASSERT_EQ(items.size(), 2u);
        EXPECT_EQ(items[0].subMeshIndex, 1u);
        EXPECT_EQ(items[1].objectIndex, 1u);
        ASSERT_EQ(commands.size(), 4u);
        EXPECT_EQ(commands[0].renderItemIndex, commands[1].renderItemIndex);
        collect(RenderType::ShadowCaster, Matrix4x4_SIMD::Translation(-5, 0, 0));
        ASSERT_EQ(objects.size(), 1u);
        EXPECT_EQ(objects[0][3][0], 5);
        ASSERT_EQ(items.size(), 1u);
        EXPECT_EQ(items[0].material, &caster);

        // Dynamic を更新しても Static は残り、再登録なしで新 Shader を参照する
        world.BeginDynamicFrame(0, 0);
        EXPECT_EQ(world.DynamicCount(), 0u);
        material.shader = second.get();
        collect(RenderType::Forward, identity);
        EXPECT_TRUE(objects.empty());
        collect(RenderType::ShadowCaster, identity);
        ASSERT_EQ(commands.size(), 1u);
        EXPECT_EQ(commands[0].shaderPass, &second->GetPasses()[0]);
        world.Clear();
        EXPECT_EQ(world.StaticCount(), 0u);
    }

    TEST(RenderWorldTests, StaticNotificationsFollowStructuralChangesWorldUpdatesAndReset)
    {
        std::vector<EntityHandle> changes;
        ECSSystem ecs;
        ecs.Initialize();
        ECSSystem::SetStaticEntityChangedCallback(&changes, [](void* context, EntityHandle entity)
        {
            static_cast<std::vector<EntityHandle>*>(context)->push_back(entity);
        });
        const auto entity = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformProcess::SetLocalPosition(entity, { 3, 4, 5 }));
        ECSSystem::Run(ECSProcessPhase::PreRender);
        EXPECT_TRUE(changes.empty());

        // 構造変更中も Static の付け外しと Component の着脱を欠落させない
        ASSERT_TRUE(TransformProcess::SetStatic(entity, true).has_value());
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(entity);
        ECSSystem::RemoveProcess<&MeshRendererProcess::Run>(entity);
        ASSERT_TRUE(ECSSystem::SetActive(entity, false));
        EXPECT_EQ(changes, (std::vector<EntityHandle>(4, entity)));
        changes.clear();

        // 非 Active でも実際の再計算だけが通知を発生させる
        ASSERT_TRUE(TransformProcess::SetLocalPosition(entity, { 1, 0, 0 }));
        ECSSystem::Run(ECSProcessPhase::PreRender);
        ECSSystem::Run(ECSProcessPhase::PreRender);
        EXPECT_EQ(changes, (std::vector<EntityHandle>{ entity }));
        changes.clear();
        ASSERT_TRUE(TransformProcess::SetStatic(entity, false).has_value());
        ASSERT_TRUE(ECSSystem::SetActive(entity, true));
        EXPECT_EQ(changes, (std::vector<EntityHandle>{ entity }));

        // 破棄予約は対象世代を、一括クリアは空 Handle を通知する
        ASSERT_TRUE(TransformProcess::SetStatic(entity, true).has_value());
        changes.clear();
        ECSSystem::DestroyEntity(entity);
        ASSERT_TRUE(ECSSystem::ClearSceneEntities(nullptr, nullptr));
        EXPECT_EQ(changes, (std::vector<EntityHandle>{ entity, {} }));
        ecs.Finalize();
    }

    TEST(InstancePropertyBlockTests, StoresTypedValuesByIdAndSupportsRemovalAndClear)
    {
        InstancePropertyBlock properties;
        EXPECT_TRUE(properties.IsEmpty());

        // 同じ ID への再設定は件数を増やさず値を置き換え、Texture は受け付けない
        const auto dissolveId = Material::MakePropertyID("dissolve");
        EXPECT_TRUE(properties.SetProperty(dissolveId, 0.25f));
        EXPECT_TRUE(properties.SetProperty(dissolveId, 0.75f));
        EXPECT_TRUE(properties.SetProperty(Material::MakePropertyID("color"), Color::Red()));
        ASSERT_EQ(properties.GetOverrides().size(), 2u);
        EXPECT_EQ(std::get<float>(properties.GetOverrides()[0].value), 0.75f);
        EXPECT_FALSE(properties.SetProperty(Material::MakePropertyID("texture"), AssetHandle<Texture>{}));

        // 解除は登録済みの ID だけが成功し、残りの値は保たれる
        EXPECT_TRUE(properties.Remove(dissolveId));
        EXPECT_FALSE(properties.Remove(dissolveId));
        ASSERT_EQ(properties.GetOverrides().size(), 1u);
        const Color color = std::get<Color>(properties.GetOverrides()[0].value);
        EXPECT_EQ(color.r, 1.0f);
        EXPECT_EQ(color.g, 0.0f);
        properties.Clear();
        EXPECT_TRUE(properties.IsEmpty());
    }

    TEST(RenderWorldTests, PacksOverridesOnlyForMatchingLayoutsAndRefreshesChangedStaticShader)
    {
        MaterialShaderPass pass;
        pass.info.renderType = RenderType::Forward;
        const auto colorId = Material::MakePropertyID("color");
        const auto makeShader = [&](std::string name, bool custom, bool padded)
        {
            InstanceLayout layout;
            if (custom)
            {
                // 差し替え先では color の位置が変わる
                const uint32_t offset = padded ? 68 : 64;
                layout.stride = offset + sizeof(Vector4);
                if (padded)
                    layout.fields.push_back({ Material::MakePropertyID("weight"), "weight", 2.0f, 64, 4 });
                layout.fields.push_back({ colorId, "color", Vector4::One(), offset, sizeof(Vector4) });
                layout.defaultTemplate.resize(layout.stride);
                for (const auto& field : layout.fields)
                    WriteInstanceField(layout.defaultTemplate.data() + field.offset, field.defaultValue);
            }
            return MaterialShader::Create(std::move(name), {}, 0, { pass }, std::move(layout), true);
        };

        auto plain = makeShader("Plain", false, false);
        auto custom = makeShader("Custom", true, false);
        auto swapped = makeShader("ChangedLayout", true, true);
        ASSERT_TRUE(plain && custom && swapped);
        DXMaterial material{ custom.get() };
        DXMaterial plainMaterial{ plain.get() };
        DXMesh mesh;
        mesh.subMeshes.resize(2);
        RenderWorld world;
        InstancePropertyBlock properties;
        ASSERT_TRUE(properties.SetProperty(colorId, Color{ 0.25f, 0.5f, 0.75f, 1 }));
        const auto staticMatrix = Matrix4x4_SIMD::Translation(0.5f, 0, 0);
        const auto dynamicMatrix = Matrix4x4_SIMD::Translation(0, 0.5f, 0);

        world.UpsertStatic({ 1, 1 }, &mesh, { &material, &plainMaterial }, staticMatrix, properties.GetOverrides());
        world.UpsertStatic({ 2, 1 }, &mesh, { &material, &plainMaterial }, Matrix4x4_SIMD::Identity());
        world.BeginDynamicFrame(2, 4);
        const std::array<const DXMaterial*, 2> slots{ &plainMaterial, &material };
        world.PushDynamic(&mesh, slots, dynamicMatrix, properties.GetOverrides());

        std::vector<Matrix4x4_SIMD> matrices;
        std::vector<RenderItem> items;
        std::vector<DrawCommand> commands;
        const auto collect = [&]
        {
            world.CollectVisible(FrustumPlanes::FromViewProjection(Matrix4x4_SIMD::Identity()), RenderType::Forward,
                matrices, items, commands);
        };
        const auto readFloat = [](const std::byte* bytes, std::size_t offset)
        {
            float value = 0.0f;
            std::memcpy(&value, bytes + offset, sizeof(value));
            return value;
        };

        collect();
        ASSERT_EQ(items.size(), 6u);
        ASSERT_NE(items[0].packedInstance, nullptr);
        EXPECT_TRUE(items[0].overrides.empty());
        EXPECT_EQ(readFloat(items[0].packedInstance, 48), 0.5f);
        EXPECT_EQ(readFloat(items[0].packedInstance, 64), 0.25f);
        for (std::size_t index = 1; index < 4; ++index)
        {
            EXPECT_EQ(items[index].packedInstance, nullptr);
            EXPECT_TRUE(items[index].overrides.empty());
        }
        EXPECT_EQ(items[4].packedInstance, nullptr);
        EXPECT_TRUE(items[4].overrides.empty());
        EXPECT_EQ(items[5].packedInstance, nullptr);
        ASSERT_FALSE(items[5].overrides.empty());
        std::vector<std::byte> dynamicPacked(custom->GetInstanceLayout().stride);
        RenderWorld::PackInstance(dynamicPacked.data(), custom->GetInstanceLayout(),
            matrices[items[5].objectIndex], items[5].overrides);
        EXPECT_EQ(readFloat(dynamicPacked.data(), 52), 0.5f);
        EXPECT_EQ(readFloat(dynamicPacked.data(), 64), 0.25f);

        // 同じ Material ポインタのまま Shader を交換すると Static 側が再パックされる
        world.ClearDynamic();
        material.shader = swapped.get();
        collect();
        ASSERT_EQ(items.size(), 4u);
        ASSERT_NE(items[0].packedInstance, nullptr);
        EXPECT_EQ(readFloat(items[0].packedInstance, 64), 2.0f);
        EXPECT_EQ(readFloat(items[0].packedInstance, 68), 0.25f);
        EXPECT_EQ(items[2].packedInstance, nullptr);
    }

    TEST(RenderCommandOrderTests, SyncsStaticBetweenMaterialAndPresentation)
    {
        // レンダースレッドと同じ並べ替えで、Static の同期が Material の確定後かつ出力設定の前になる
        SyncMaterialCommand material(MaterialSyncData{});
        SyncStaticRenderablesCommand sync(StaticRenderableChanges{ .clear = true });
        SetPresentTargetCommand present(nullptr);
        std::array<IRenderCommand*, 3> commands{ &present, &sync, &material };
        std::ranges::stable_sort(commands, {}, &IRenderCommand::GetOrder);
        const std::array<IRenderCommand*, 3> expected{ &material, &sync, &present };
        EXPECT_EQ(commands, expected);
    }
}
