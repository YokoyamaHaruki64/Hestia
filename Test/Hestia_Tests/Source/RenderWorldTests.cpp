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

#include "API/ECSProcess/TransformAPI.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "ECS/ECSSystem.h"
#include "Graphics/MeshRenderer.h"
#include "Graphics/RenderCommand.h"
#include "Graphics/RenderWorld.h"

namespace
{
    using namespace Hestia;

    TEST(RenderWorldTests, LocalBoundsIncludeAllPositionsAndResetForEmptyMesh)
    {
        Mesh mesh;
        mesh.m_positions = { {{ 2, -8, 3 }}, {{ 6, -4, 3 }}, {{ 4, -10, 7 }} };
        mesh.ComputeBounds();
        EXPECT_EQ(mesh.m_boundsCenter, (Vector3{ 4, -7, 5 }));
        EXPECT_EQ(mesh.m_boundsExtents, (Vector3{ 2, 3, 2 }));

        mesh.m_positions.clear();
        mesh.ComputeBounds();
        EXPECT_EQ(mesh.m_boundsCenter, Vector3::Zero());
        EXPECT_EQ(mesh.m_boundsExtents, Vector3::Zero());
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
        EXPECT_EQ(planes.m_d, distances);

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
            EXPECT_NEAR(std::hypot(planes.m_nx[i], planes.m_ny[i], planes.m_nz[i]), 1.0f, 1e-5f);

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
        pass.m_info.m_renderType = RenderType::Forward;
        auto shader = MaterialShader::Create("Static", {}, 0, { pass });
        ASSERT_NE(shader, nullptr);
        DXMaterial material{ shader.get() };
        DXMesh mesh;
        mesh.m_subMeshes.resize(1);
        mesh.m_boundsExtents = { 0.5f, 0.5f, 0 };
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
        forward.m_info.m_renderType = RenderType::Forward;
        shadow.m_info.m_renderType = RenderType::ShadowCaster;
        auto first = MaterialShader::Create("Forward", {}, 0, { forward, forward });
        auto second = MaterialShader::Create("Shadow", {}, 0, { shadow });
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        DXMaterial material{ first.get() };
        DXMaterial caster{ second.get() };
        DXMesh mesh;
        mesh.m_subMeshes.resize(2);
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
        EXPECT_EQ(items[0].m_subMeshIndex, 1u);
        EXPECT_EQ(items[1].m_objectIndex, 1u);
        ASSERT_EQ(commands.size(), 4u);
        EXPECT_EQ(commands[0].m_renderItemIndex, commands[1].m_renderItemIndex);
        collect(RenderType::ShadowCaster, Matrix4x4_SIMD::Translation(-5, 0, 0));
        ASSERT_EQ(objects.size(), 1u);
        EXPECT_EQ(objects[0][3][0], 5);
        ASSERT_EQ(items.size(), 1u);
        EXPECT_EQ(items[0].m_material, &caster);

        // Dynamic を更新しても Static は残り、再登録なしで新 Shader を参照する
        world.BeginDynamicFrame(0, 0);
        EXPECT_EQ(world.DynamicCount(), 0u);
        material.m_shader = second.get();
        collect(RenderType::Forward, identity);
        EXPECT_TRUE(objects.empty());
        collect(RenderType::ShadowCaster, identity);
        ASSERT_EQ(commands.size(), 1u);
        EXPECT_EQ(commands[0].m_shaderPass, &second->GetPasses()[0]);
        world.Clear();
        EXPECT_EQ(world.StaticCount(), 0u);
    }

    TEST(RenderWorldTests, StaticNotificationsFollowStructuralChangesWorldUpdatesAndReset)
    {
        std::vector<EntityHandle> changes;
        ECSSystem ecs;
        ASSERT_TRUE(ecs.Initialize());
        ECSSystem::SetStaticEntityChangedCallback(&changes, [](void* context, EntityHandle entity)
        {
            static_cast<std::vector<EntityHandle>*>(context)->push_back(entity);
        });
        const auto entity = ECSSystem::CreateEntity();
        ASSERT_TRUE(TransformAPIImpl::SetLocalPosition(entity, { 3, 4, 5 }));
        ECSSystem::Run(ECSProcessPhase::PreRender);
        EXPECT_TRUE(changes.empty());

        // 構造変更中も Static の付け外しと Component の着脱を欠落させない
        ASSERT_TRUE(ECSSystem::SetStatic(entity, true));
        ECSSystem::AddProcess<&MeshRendererProcess::Run>(entity);
        ECSSystem::RemoveProcess<&MeshRendererProcess::Run>(entity);
        ASSERT_TRUE(ECSSystem::SetActive(entity, false));
        EXPECT_EQ(changes, (std::vector<EntityHandle>(4, entity)));
        changes.clear();

        // 非 Active でも実際の再計算だけが通知を発生させる
        ASSERT_TRUE(TransformAPIImpl::SetLocalPosition(entity, { 1, 0, 0 }));
        ECSSystem::Run(ECSProcessPhase::PreRender);
        ECSSystem::Run(ECSProcessPhase::PreRender);
        EXPECT_EQ(changes, (std::vector<EntityHandle>{ entity }));
        changes.clear();
        ASSERT_TRUE(ECSSystem::SetStatic(entity, false));
        ASSERT_TRUE(ECSSystem::SetActive(entity, true));
        EXPECT_EQ(changes, (std::vector<EntityHandle>{ entity }));

        // 破棄予約は対象世代を、一括クリアは空 Handle を通知する
        ASSERT_TRUE(ECSSystem::SetStatic(entity, true));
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
        EXPECT_TRUE(properties.SetFloat("dissolve", 0.25f));
        EXPECT_TRUE(properties.SetFloat(Material::MakePropertyID("dissolve"), 0.75f));
        EXPECT_TRUE(properties.SetColor("color", Color::Red()));
        ASSERT_EQ(properties.GetOverrides().size(), 2u);
        EXPECT_EQ(std::get<float>(properties.GetOverrides()[0].m_value), 0.75f);
        EXPECT_FALSE(properties.SetProperty(Material::MakePropertyID("texture"), AssetHandle<Texture>{}));
        EXPECT_TRUE(properties.Remove("dissolve"));
        EXPECT_FALSE(properties.Remove("dissolve"));
        ASSERT_EQ(properties.GetOverrides().size(), 1u);
        const Color color = std::get<Color>(properties.GetOverrides()[0].m_value);
        EXPECT_EQ(color.r, 1.0f);
        EXPECT_EQ(color.g, 0.0f);
        properties.Clear();
        EXPECT_TRUE(properties.IsEmpty());
    }

    TEST(RenderWorldTests, PacksOverridesOnlyForMatchingLayoutsAndRefreshesChangedStaticShader)
    {
        MaterialShaderPass pass;
        pass.m_info.m_renderType = RenderType::Forward;
        const auto colorId = Material::MakePropertyID("color");
        const auto makeShader = [&](std::string name, bool custom, bool padded)
        {
            InstanceLayout layout;
            if (custom)
            {
                // 差し替え先では color の位置が変わる
                const uint32_t offset = padded ? 68 : 64;
                layout.m_stride = offset + sizeof(Vector4);
                if (padded)
                    layout.m_fields.push_back({ Material::MakePropertyID("weight"), "weight", 2.0f, 64, 4 });
                layout.m_fields.push_back({ colorId, "color", Vector4::One(), offset, sizeof(Vector4) });
                layout.m_defaultTemplate.resize(layout.m_stride);
                for (const auto& field : layout.m_fields)
                    WriteInstanceField(layout.m_defaultTemplate.data() + field.m_offset, field.m_defaultValue);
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
        mesh.m_subMeshes.resize(2);
        RenderWorld world;
        InstancePropertyBlock properties;
        ASSERT_TRUE(properties.SetColor("color", { 0.25f, 0.5f, 0.75f, 1 }));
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
        ASSERT_NE(items[0].m_packedInstance, nullptr);
        EXPECT_TRUE(items[0].m_overrides.empty());
        EXPECT_EQ(readFloat(items[0].m_packedInstance, 48), 0.5f);
        EXPECT_EQ(readFloat(items[0].m_packedInstance, 64), 0.25f);
        for (std::size_t index = 1; index < 4; ++index)
        {
            EXPECT_EQ(items[index].m_packedInstance, nullptr);
            EXPECT_TRUE(items[index].m_overrides.empty());
        }
        EXPECT_EQ(items[4].m_packedInstance, nullptr);
        EXPECT_TRUE(items[4].m_overrides.empty());
        EXPECT_EQ(items[5].m_packedInstance, nullptr);
        ASSERT_FALSE(items[5].m_overrides.empty());
        std::vector<std::byte> dynamicPacked(custom->GetInstanceLayout().m_stride);
        RenderWorld::PackInstance(dynamicPacked.data(), custom->GetInstanceLayout(),
            matrices[items[5].m_objectIndex], items[5].m_overrides);
        EXPECT_EQ(readFloat(dynamicPacked.data(), 52), 0.5f);
        EXPECT_EQ(readFloat(dynamicPacked.data(), 64), 0.25f);

        // 同じ Material ポインタのまま Shader を交換すると Static 側が再パックされる
        world.ClearDynamic();
        material.m_shader = swapped.get();
        collect();
        ASSERT_EQ(items.size(), 4u);
        ASSERT_NE(items[0].m_packedInstance, nullptr);
        EXPECT_EQ(readFloat(items[0].m_packedInstance, 64), 2.0f);
        EXPECT_EQ(readFloat(items[0].m_packedInstance, 68), 0.25f);
        EXPECT_EQ(items[2].m_packedInstance, nullptr);
    }

    TEST(RenderCommandOrderTests, KeepsClearUpsertRemoveBetweenMaterialAndPresentation)
    {
        const EntityHandle entity{ 4, 1 };
        ClearStaticRenderablesCommand clear;
        UpsertStaticRenderableCommand upsert({ .m_entity = entity });
        RemoveStaticRenderableCommand remove(entity);
        SetSkyTextureCommand sky({});
        SetPresentTargetCommand present(nullptr);
        std::array<IRenderCommand*, 5> commands{ &present, &clear, &upsert, &sky, &remove };
        std::ranges::stable_sort(commands, {}, &IRenderCommand::GetOrder);
        const std::array<IRenderCommand*, 5> expected{ &sky, &clear, &upsert, &remove, &present };
        EXPECT_EQ(commands, expected);
    }
}
