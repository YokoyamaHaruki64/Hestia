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
#include "D3DX12/d3dx12.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Presentation.h"
#include "Utility/Include/Math/H_SIMDMath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace Hestia
{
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

    void ShadowPass::Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items)
    {
        constexpr std::size_t maxInstancesPerDraw = 1024; // ForwardRenderPass と同じ 1 Draw あたりの上限

        // 描画順に意味がないため、Pass・Material・Mesh・SubMesh の順で状態をまとめる
        std::ranges::sort(commands, [&items](const DrawCommand& left, const DrawCommand& right)
        {
            if (left.shaderPass != right.shaderPass)
                return std::less<>{}(left.shaderPass, right.shaderPass);

            const auto& leftItem = items[left.renderItemIndex];
            const auto& rightItem = items[right.renderItemIndex];
            if (leftItem.material != rightItem.material)
                return std::less<>{}(leftItem.material, rightItem.material);
            if (leftItem.mesh != rightItem.mesh)
                return std::less<>{}(leftItem.mesh, rightItem.mesh);
            if (leftItem.subMeshIndex != rightItem.subMeshIndex)
                return leftItem.subMeshIndex < rightItem.subMeshIndex;
            return left.renderItemIndex < right.renderItemIndex;
        });

        // 同じ描画状態を使うインスタンスだけを1 Drawにまとめる
        m_batches.clear();
        for (std::size_t next = 0; next < commands.size();)
        {
            const auto first = next++;
            const auto& draw = commands[first];
            const auto& item = items[draw.renderItemIndex];
            const auto batchLimit = std::min(maxInstancesPerDraw,
                DX12Frames::DRAW_DATA_PAGE_SIZE / item.shader->GetInstanceLayout().stride);
            while (next < commands.size() && next - first < batchLimit)
            {
                const auto& candidate = commands[next];
                const auto& candidateItem = items[candidate.renderItemIndex];
                if (candidate.shaderPass != draw.shaderPass ||
                    candidateItem.material != item.material || candidateItem.mesh != item.mesh ||
                    candidateItem.subMeshIndex != item.subMeshIndex)
                    break;
                ++next;
            }
            m_batches.push_back({ first, next - first });
        }
    }

    LightConstants ShadowPass::BuildLightConstants(const CameraConstants& camera, const DirectionalLightData& light)
    {
        // 光源の値を写し、カメラの影範囲を Near から影の距離までに収める
        LightConstants constants{
            .direction = light.direction,
            .intensity = light.intensity,
            .color = light.color,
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
    bool ShadowPass::BeginView(const RenderPassRecordContext& context)
    {
        auto* shadowMap = context.targets.shadowMap;
        if (!shadowMap || shadowMap->dsvs.size() < context.camera.cascadeCount)
            return false;

        // ビューの深度配列を DSV に切り替え、カラーなしで記録する
        auto& frames = context.frames;
        auto* commandList = frames.GetCommandList();
        shadowMap->TransitionDepth(commandList, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const CD3DX12_VIEWPORT viewport(0.0f, 0.0f, DX12_SHADOW_MAP_SIZE, DX12_SHADOW_MAP_SIZE);
        const CD3DX12_RECT scissor(0, 0, DX12_SHADOW_MAP_SIZE, DX12_SHADOW_MAP_SIZE);
        commandList->RSSetViewports(1, &viewport);
        commandList->RSSetScissorRects(1, &scissor);

        return true;
    }

    void ShadowPass::RecordCascade(std::size_t cascade, std::span<const DrawCommand> commands,
        const RenderPassRecordContext& context)
    {
        // 前フレームの深度を持ち越さず、対象スライスと Light 定数を揃える
        auto* shadowMap = context.targets.shadowMap;
        auto& frames = context.frames;
        auto* commandList = frames.GetCommandList();
        const auto dsv = context.descriptors.GetDSVHandle(shadowMap->dsvs[cascade]);
        commandList->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
        commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        frames.BindLight(context.shadowLightAddresses[cascade]);

        // 影の各バッチも Forward と同じストライドで転送して記録する
        RecordDrawBatches(commands, m_batches, context);
    }

    void ShadowPass::EndView(const RenderPassRecordContext& context)
    {
        auto* shadowMap = context.targets.shadowMap;
        auto* commandList = context.frames.GetCommandList();

        // 同じビューの Forward が読み、次フレームもこの状態から書き込みを始める
        commandList->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        shadowMap->TransitionDepth(commandList, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
}
