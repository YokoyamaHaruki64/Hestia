/*=============================================================================

 File   : ShadowPass.cpp
 Desc   : カメラの影範囲を求め、ShadowCaster の深度を記録する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/ShadowPass.h"

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Support.h"
#include "Graphics/RenderPassUtility.h"
#include "Graphics/RenderWorld.h"
#include "Utility/Include/Math/H_SIMDMath.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace Hestia
{
    namespace
    {
        // 描画統計と GPU 区間に出すカスケードの名前
        constexpr const char* CASCADE_NAMES[] = { "Cascade 0", "Cascade 1", "Cascade 2", "Cascade 3" };
    }

    ShadowPass::ShadowPass() : IRenderPass({ "Shadow", { { ViewTextureId::ShadowMap, TextureAccess::DepthWrite, true } },
        GpuBreakdownCategory::Shadow })
    {
    }

    bool ShadowPass::FitViewProjection(
        const CameraConstants& camera,
        const DirectionalLightData& light,
        float nearZ,
        float farZ,
        Matrix4x4_SIMD& viewProjection,
        float& worldTexelSize)
    {
        constexpr float casterPadding = 50.0f;  // カメラ範囲の外から影を落とす遮蔽物も収めるため、光源側へ伸ばす距離
        const auto& frustum = camera.frustum;

        if (!std::isfinite(nearZ) || !std::isfinite(farZ) || farZ <= nearZ)
            return false;

        // カメラローカルのNear・Far面のサイズを算出
        float nearHalfHeight;
        float farHalfHeight;
        if (frustum.type == CameraProjection::Type::Perspective)
        {
            // h = d * tan(fov/2)
            const float tanHalfFov = Math::Tan(frustum.fovY * 0.5f);
            nearHalfHeight = nearZ * tanHalfFov;
            farHalfHeight = farZ * tanHalfFov;
        }
        else
        {
            nearHalfHeight = frustum.orthographicHeight * 0.5f;
            farHalfHeight = nearHalfHeight;
        }

        const float nearHalfWidth = nearHalfHeight * frustum.aspect;
        const float farHalfWidth = farHalfHeight * frustum.aspect;

        std::array<Vector3_SIMD, 8> corners{{
            { -nearHalfWidth, -nearHalfHeight, nearZ }, { nearHalfWidth, -nearHalfHeight, nearZ },
            { -nearHalfWidth, nearHalfHeight, nearZ }, { nearHalfWidth, nearHalfHeight, nearZ },
            { -farHalfWidth, -farHalfHeight, farZ }, { farHalfWidth, -farHalfHeight, farZ },
            { -farHalfWidth, farHalfHeight, farZ }, { farHalfWidth, farHalfHeight, farZ }
        }};

        // 原点から光の進行方向を向く View と、拡縮を含まないカメラ姿勢で8頂点を変換する
        const auto& direction = light.direction;
        // 光がほぼ鉛直なときは、進行方向と平行にならない Z 軸を上方向にする
        const auto up = std::abs(direction.y) < 0.99f ? Vector3_SIMD::Up() : Vector3_SIMD(0.0f, 0.0f, 1.0f);
        const auto lightView = Matrix4x4_SIMD::LookToLH({}, Vector3_SIMD::Load(direction), up);

        // カメラ→ワールド→ライトの変換
        auto cameraToLight = Quaternion_SIMD::Load(camera.rotation).ToMatrix();
        cameraToLight.Translate(camera.position.x, camera.position.y, camera.position.z);
        cameraToLight *= lightView;

        for (auto& corner : corners)
        {
            cameraToLight.TransformPoint(corner, corner);
            if (!std::isfinite(corner.x()) || !std::isfinite(corner.y()) || !std::isfinite(corner.z()))
                return false;
        }

        // ライト空間で8頂点を囲む AABB を求める
        auto minimum = corners.front();
        auto maximum = corners.front();
        for (std::size_t i = 1; i < corners.size(); ++i)
        {
            Vector3_SIMD::ComponentMin(minimum, corners[i], minimum);
            Vector3_SIMD::ComponentMax(maximum, corners[i], maximum);
        }

        // 光源側に一定の余裕を足し、負の Near を含む AABB をそのまま正射影へ渡す
        const float shadowNear = minimum.z() - casterPadding;
        if (minimum.x() >= maximum.x() ||
            minimum.y() >= maximum.y() ||
            shadowNear >= maximum.z())
            return false;

        const auto lightProjection = Matrix4x4_SIMD::OrthographicOffCenterLH(
            minimum.x(), maximum.x(),
            minimum.y(), maximum.y(),
            shadowNear, maximum.z());
        Matrix4x4_SIMD::Multiply(lightView, lightProjection, viewProjection);

        // カスケードごとの解像度に合わせて法線方向のずらし量を決められるようにする
        worldTexelSize = std::max(maximum.x() - minimum.x(), maximum.y() - minimum.y()) / DX12_SHADOW_MAP_SIZE;
        return true;
    }

    void ShadowPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        // カスケードを並列に処理する。各カスケードは自分の作業データにだけ書く
        HE_PROFILE_SCOPE("Shadow");
        const auto& view = context.views[viewIndex];
        auto& cascades = m_views[viewIndex];
        const auto cascadeCount = view.light.cascadeCount;
        RunRanges(JobName("Shadow Cascade"), cascadeCount, [&](std::uint32_t index)
        {
            // カメラの行列だけを光源側の行列に替え、その視錐台で ShadowCaster を集める
            HE_PROFILE_SCOPE("Shadow Cascade");
            auto& [draws, result, render, culling] = cascades[index];
            result.Clear();
            auto camera = view.constants;
            camera.viewProjection = view.light.shadowViewProjections[index];
            culling = BuildDrawList(context.world,
                { FrustumPlanes::FromViewProjection(camera.viewProjection), RenderType::ShadowCaster }, draws, result);

            // 各リストが、自分のカスケードの深度と行列を設定して記録する
            const auto cameraAddress = context.frames.UploadDrawData(AsBytes(camera));
            const auto setup = [&](DX12CommandRecorder& recorder)
            {
                SetViewTarget(recorder, context, view, node, index);
                recorder.BindCamera(cameraAddress);
            };
            render = RecordBatchRanges(context, draws.visible.items, draws.visible.commands, draws.batches,
                { JobName("Shadow Record"), CASCADE_NAMES[index], GpuBreakdownCategory::Shadow, node.gpuScope }, setup, result);
        });

        // バリアとクリアのリストの後ろへ、カスケードの順にリスト・時間・件数を集める。時間は範囲ごとに測った分だけを足し、待ちを重ねない
        output.CloseRecorder();
        if (context.countStats)
            output.stats.push_back({ context.lightName, RenderStatsKind::LightShadow, 0, {}, {} });
        for (std::uint32_t index = 0; index < cascadeCount; ++index)
        {
            const auto& [draws, result, render, culling] = cascades[index];
            output.commandLists.insert(output.commandLists.end(), result.commandLists.begin(), result.commandLists.end());
            for (std::size_t stage = 0; stage < output.times.size(); ++stage)
                output.times[stage] += result.times[stage];
            if (context.countStats)
                output.stats.push_back({ CASCADE_NAMES[index], RenderStatsKind::Pass, 1, render, culling });
        }
    }

    LightConstants ShadowPass::BuildLightConstants(const CameraConstants& camera, const DirectionalLightData& light)
    {
        // 光源の値を写し、カメラの影範囲を Near から影の距離までに収める
        LightConstants constants{
            .direction = light.direction,
            .intensity = light.intensity,
            .color = { light.color.r, light.color.g, light.color.b },
            .cascadeCount = camera.cascadeCount
        };
        const float shadowNear = camera.frustum.nearZ;
        const float shadowFar = std::min(camera.frustum.farZ, camera.shadowDistance);

        // 区間の終端は重みの累積で決め、各区間を光の正射影へ当てはめる
        float cascadeNear = shadowNear;
        bool validCascades = light.intensity > 0.0f && camera.shadowDistance > 0.0f;
        for (std::size_t cascade = 0; validCascades && cascade < constants.cascadeCount; ++cascade)
        {
            const float cascadeFar = cascade + 1 == constants.cascadeCount ? shadowFar
                : shadowNear + (shadowFar - shadowNear) * camera.cascadeEndFractions[cascade];
            validCascades = FitViewProjection(camera, light, cascadeNear, cascadeFar,
                constants.shadowViewProjections[cascade], constants.cascadeWorldTexelSizes[cascade]);
            constants.cascadeFarDistances[cascade] = cascadeFar;
            // 各区間の末尾 10% で次のカスケードと混ぜる
            constants.cascadeBlendStarts[cascade] = cascadeFar - (cascadeFar - cascadeNear) * 0.1f;
            cascadeNear = cascadeFar;
        }

        // 影を描けない場合はカスケード数を 0 にし、Forward は影なしで描く
        if (!validCascades)
            constants.cascadeCount = 0;
        return constants;
    }
}
