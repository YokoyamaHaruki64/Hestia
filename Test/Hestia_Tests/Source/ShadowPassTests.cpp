/*=============================================================================

 File   : ShadowPassTests.cpp
 Desc   : GPU を使わず、カスケード影の分割と光の正射影への当てはめを検証する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "Graphics/ShadowPass.h"
#include "Utility/Include/Math/H_SIMDMath.h"

namespace
{
    constexpr float TOLERANCE = 1.0e-3f;

    const Hestia::DirectionalLightData SUN{ { 0.3f, -0.8f, 0.52f }, { 1.0f, 0.9f, 0.8f }, 2.0f };

    // 原点の少し上から、斜め下の前方を見るカメラ
    Hestia::CameraConstants MakeCamera(float shadowDistance, std::uint32_t cascadeCount, const Vector4& splits)
    {
        const Vector3 position{ 10.0f, 20.0f, -30.0f };
        const Quaternion rotation = Quaternion::LookRotation(Vector3{ 0.2f, -0.3f, 1.0f });
        return Hestia::CameraConstants::FromPose(position, rotation, Hestia::CameraProjection{},
            shadowDistance, cascadeCount, splits);
    }

    // カメラから nearZ〜farZ の区間にある視錐台の8頂点を、ワールド座標で返す
    std::array<Vector3_SIMD, 8> FrustumSliceCorners(const Hestia::CameraConstants& camera, float nearZ, float farZ)
    {
        const auto& frustum = camera.frustum;
        const float tanHalfFov = std::tan(frustum.fovY * 0.5f);
        std::array<Vector3_SIMD, 8> corners;
        std::size_t index = 0;
        for (const float z : { nearZ, farZ })
        {
            const float halfHeight = z * tanHalfFov;
            const float halfWidth = halfHeight * frustum.aspect;
            for (const float y : { -halfHeight, halfHeight })
                for (const float x : { -halfWidth, halfWidth })
                    corners[index++] = Vector3_SIMD(x, y, z);
        }

        auto cameraToWorld = Quaternion_SIMD::Load(camera.rotation).ToMatrix();
        cameraToWorld.Translate(camera.position.x, camera.position.y, camera.position.z);
        for (auto& corner : corners)
            cameraToWorld.TransformPoint(corner, corner);
        return corners;
    }

    // 正射影の行列で変換した点が、深度 0〜1 のクリップ範囲に入っているかを確かめる
    void ExpectInsideClipVolume(const Matrix4x4_SIMD& viewProjection, const Vector3_SIMD& point)
    {
        Vector3_SIMD clip;
        viewProjection.TransformPoint(point, clip);
        EXPECT_LE(std::abs(clip.x()), 1.0f + TOLERANCE);
        EXPECT_LE(std::abs(clip.y()), 1.0f + TOLERANCE);
        EXPECT_GE(clip.z(), -TOLERANCE);
        EXPECT_LE(clip.z(), 1.0f + TOLERANCE);
    }

    TEST(ShadowPassTests, SplitsTheShadowRangeByCumulativeWeightsAndBlendsTheLastTenPercent)
    {
        RecordProperty("target", "ShadowPass::BuildLightConstants");

        // 影の距離 100 を重み 1:2:3:4 で4つに分ける。Near は CameraProjection の既定値
        const auto camera = MakeCamera(100.0f, 4, Vector4{ 0.1f, 0.2f, 0.3f, 0.4f });
        const auto constants = Hestia::ShadowPass::BuildLightConstants(camera, SUN);

        // 光源の値はそのまま写す
        EXPECT_EQ(constants.direction, SUN.direction);
        EXPECT_EQ(constants.color, Vector3(SUN.color.r, SUN.color.g, SUN.color.b));
        EXPECT_FLOAT_EQ(constants.intensity, SUN.intensity);

        // 終端は Near から影の距離までを累積比で分けた位置。最後は影の距離に一致する
        ASSERT_EQ(constants.cascadeCount, 4u);
        const float nearZ = camera.frustum.nearZ;
        const std::array expectedFar{
            nearZ + (100.0f - nearZ) * 0.1f, nearZ + (100.0f - nearZ) * 0.3f,
            nearZ + (100.0f - nearZ) * 0.6f, 100.0f };
        float cascadeNear = nearZ;
        for (std::size_t cascade = 0; cascade < 4; ++cascade)
        {
            EXPECT_NEAR(constants.cascadeFarDistances[cascade], expectedFar[cascade], TOLERANCE) << cascade;

            // 次のカスケードとは、各区間の末尾 10% で混ぜる
            const float length = expectedFar[cascade] - cascadeNear;
            EXPECT_NEAR(constants.cascadeBlendStarts[cascade], expectedFar[cascade] - length * 0.1f, TOLERANCE) << cascade;
            EXPECT_GT(constants.cascadeWorldTexelSizes[cascade], 0.0f) << cascade;
            cascadeNear = expectedFar[cascade];
        }

        // 遠いカスケードほど広い範囲を同じ解像度で覆うため、1テクセルの幅は広がる
        for (std::size_t cascade = 1; cascade < 4; ++cascade)
            EXPECT_GT(constants.cascadeWorldTexelSizes[cascade], constants.cascadeWorldTexelSizes[cascade - 1]) << cascade;
    }

    TEST(ShadowPassTests, EachCascadeContainsItsFrustumSliceAndCastersTowardTheLight)
    {
        RecordProperty("target", "ShadowPass::BuildLightConstants / ShadowPass::FitViewProjection");
        const auto camera = MakeCamera(80.0f, 3, Vector4{ 0.2f, 0.3f, 0.5f, 0.0f });
        const auto constants = Hestia::ShadowPass::BuildLightConstants(camera, SUN);
        ASSERT_EQ(constants.cascadeCount, 3u);

        // 光源へ向かって 40 戻った位置。視錐台の外から影を落とす遮蔽物の代わりに使う
        const auto towardLight = Vector3_SIMD::Load(SUN.direction.Normalized() * -40.0f);

        float cascadeNear = camera.frustum.nearZ;
        for (std::size_t cascade = 0; cascade < constants.cascadeCount; ++cascade)
        {
            // 担当する区間の視錐台は、光の正射影の範囲に収まる
            const float cascadeFar = constants.cascadeFarDistances[cascade];
            const auto& viewProjection = constants.shadowViewProjections[cascade];
            for (const auto& corner : FrustumSliceCorners(camera, cascadeNear, cascadeFar))
            {
                ExpectInsideClipVolume(viewProjection, corner);

                // 光源側にも余裕があり、視錐台の手前の遮蔽物も深度の範囲に入る
                Vector3_SIMD caster = corner;
                caster += towardLight;
                ExpectInsideClipVolume(viewProjection, caster);
            }
            cascadeNear = cascadeFar;
        }
    }

    TEST(ShadowPassTests, ShadowRangeStopsAtTheCameraFarPlane)
    {
        RecordProperty("target", "ShadowPass::BuildLightConstants");
        auto projection = Hestia::CameraProjection{};
        projection.farZ = 30.0f;
        const auto camera = Hestia::CameraConstants::FromPose({}, Quaternion::Identity(), projection, 100.0f);

        // 影の距離が描画範囲より長くても、Far より奥には影を作らない
        const auto constants = Hestia::ShadowPass::BuildLightConstants(camera, SUN);
        ASSERT_EQ(constants.cascadeCount, 1u);
        EXPECT_FLOAT_EQ(constants.cascadeFarDistances[0], 30.0f);
    }

    TEST(ShadowPassTests, VerticalLightUsesAnotherUpAxisAndStillCastsShadows)
    {
        RecordProperty("target", "ShadowPass::FitViewProjection");
        const auto camera = MakeCamera(50.0f, 2, Vector4{ 0.5f, 0.5f, 0.0f, 0.0f });
        Hestia::DirectionalLightData light = SUN;
        light.direction = { 0.0f, -1.0f, 0.0f };

        // 光が上方向と平行でも、カスケードの行列を作れて視錐台を収める
        const auto constants = Hestia::ShadowPass::BuildLightConstants(camera, light);
        ASSERT_EQ(constants.cascadeCount, 2u);
        for (const auto& corner : FrustumSliceCorners(camera, camera.frustum.nearZ, constants.cascadeFarDistances[0]))
            ExpectInsideClipVolume(constants.shadowViewProjections[0], corner);
    }

    TEST(ShadowPassTests, NoShadowWhenTheLightIsOffOrTheShadowDistanceIsZero)
    {
        RecordProperty("target", "ShadowPass::BuildLightConstants");

        // 光が届かない場合も、光源の値は Forward の照明のために写す
        Hestia::DirectionalLightData dark = SUN;
        dark.intensity = 0.0f;
        const auto withoutLight = Hestia::ShadowPass::BuildLightConstants(MakeCamera(100.0f, 2, Vector4{ 0.5f, 0.5f, 0.0f, 0.0f }), dark);
        EXPECT_EQ(withoutLight.cascadeCount, 0u);
        EXPECT_EQ(withoutLight.direction, dark.direction);

        // 影の距離が 0 のカメラは影を作らない
        const auto withoutDistance = Hestia::ShadowPass::BuildLightConstants(MakeCamera(0.0f, 2, Vector4{ 0.5f, 0.5f, 0.0f, 0.0f }), SUN);
        EXPECT_EQ(withoutDistance.cascadeCount, 0u);
        EXPECT_FLOAT_EQ(withoutDistance.intensity, SUN.intensity);
    }
}
