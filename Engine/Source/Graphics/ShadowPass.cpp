/*=============================================================================

 File   : ShadowPass.cpp
 Desc   : カメラの影範囲を求め、ShadowCaster の深度を記録する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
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

#include "Log/Logger.h"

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
        constexpr float casterPadding = 50.0f;
        const auto& frustum = camera.m_frustum;

        if (!std::isfinite(nearZ) || !std::isfinite(farZ) || farZ <= nearZ)
            return false;

        // カメラローカルのNear・Far面のサイズを算出
        float nearHalfHeight;
        float farHalfHeight;
        if (frustum.m_type == CameraProjection::Type::Perspective)
        {
            // h = d * tan(fov/2)
            const float tanHalfFov = Math::Tan(frustum.m_fovY * 0.5f);
            nearHalfHeight = nearZ * tanHalfFov;
            farHalfHeight = farZ * tanHalfFov;
        }
        else
        {
            nearHalfHeight = frustum.m_orthographicHeight * 0.5f;
            farHalfHeight = nearHalfHeight;
        }

        const float nearHalfWidth = nearHalfHeight * frustum.m_aspect;
        const float farHalfWidth = farHalfHeight * frustum.m_aspect;

        std::array<Vector3_SIMD, 8> corners{{
            { -nearHalfWidth, -nearHalfHeight, nearZ }, { nearHalfWidth, -nearHalfHeight, nearZ },
            { -nearHalfWidth, nearHalfHeight, nearZ }, { nearHalfWidth, nearHalfHeight, nearZ },
            { -farHalfWidth, -farHalfHeight, farZ }, { farHalfWidth, -farHalfHeight, farZ },
            { -farHalfWidth, farHalfHeight, farZ }, { farHalfWidth, farHalfHeight, farZ }
        }};

        // 原点から光の進行方向を向く View と、拡縮を含まないカメラ姿勢で8頂点を変換する
        const auto& direction = light.m_direction;
        const auto up = std::abs(direction.y) < 0.99f ? Vector3_SIMD::Up() : Vector3_SIMD(0.0f, 0.0f, 1.0f);
        const auto lightView = Matrix4x4_SIMD::LookToLH({}, Vector3_SIMD::Load(direction), up);

        // カメラ→ワールド→ライトの変換
        auto cameraToLight = Quaternion_SIMD::Load(camera.m_rotation).ToMatrix();
        cameraToLight.Translate(camera.m_position.x, camera.m_position.y, camera.m_position.z);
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
        for (int i = 1; i < corners.size(); ++i)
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
        constexpr std::size_t maxInstancesPerDraw = 1024;

        // 描画順に意味がないため、Pass・Material・Mesh・SubMesh の順で状態をまとめる
        std::ranges::sort(commands, [&items](const DrawCommand& left, const DrawCommand& right)
        {
            if (left.m_shaderPass != right.m_shaderPass)
                return std::less<>{}(left.m_shaderPass, right.m_shaderPass);

            const auto& leftItem = items[left.m_renderItemIndex];
            const auto& rightItem = items[right.m_renderItemIndex];
            if (leftItem.m_material != rightItem.m_material)
                return std::less<>{}(leftItem.m_material, rightItem.m_material);
            if (leftItem.m_mesh != rightItem.m_mesh)
                return std::less<>{}(leftItem.m_mesh, rightItem.m_mesh);
            if (leftItem.m_subMeshIndex != rightItem.m_subMeshIndex)
                return leftItem.m_subMeshIndex < rightItem.m_subMeshIndex;
            return left.m_renderItemIndex < right.m_renderItemIndex;
        });

        // 同じ描画状態を使うインスタンスだけを1 Drawにまとめる
        m_batches.clear();
        for (std::size_t next = 0; next < commands.size();)
        {
            const auto first = next++;
            const auto& draw = commands[first];
            const auto& item = items[draw.m_renderItemIndex];
            if (item.m_shader->IsInstancing())
            {
                while (next < commands.size() && next - first < maxInstancesPerDraw)
                {
                    const auto& candidate = commands[next];
                    const auto& candidateItem = items[candidate.m_renderItemIndex];
                    if (candidate.m_shaderPass != draw.m_shaderPass ||
                        candidateItem.m_material != item.m_material || candidateItem.m_mesh != item.m_mesh ||
                        candidateItem.m_subMeshIndex != item.m_subMeshIndex)
                        break;
                    ++next;
                }
            }
            m_batches.push_back({ first, next - first });
        }
    }

    void ShadowPass::Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context)
    {
        auto start = std::chrono::high_resolution_clock::now();

        if (!context.m_shadowMap)
            return;

        // ビューの深度配列を DSV に切り替え、カラーなしで記録する
        auto& frames = context.m_frames;
        auto* commandList = frames.GetCommandList();
        const auto& map = *context.m_shadowMap;
        auto* texture = map.m_texture.m_resource.Get();
        const auto write = CD3DX12_RESOURCE_BARRIER::Transition(texture,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        commandList->ResourceBarrier(1, &write);
        const CD3DX12_VIEWPORT viewport(0.0f, 0.0f, DX12_SHADOW_MAP_SIZE, DX12_SHADOW_MAP_SIZE);
        const CD3DX12_RECT scissor(0, 0, DX12_SHADOW_MAP_SIZE, DX12_SHADOW_MAP_SIZE);
        commandList->RSSetViewports(1, &viewport);
        commandList->RSSetScissorRects(1, &scissor);

        // 同じバッチを各カスケードの DSV と Light 定数で記録する
        for (std::size_t cascade = 0; cascade < context.m_camera.m_cascadeCount; ++cascade)
        {
            const auto dsv = context.m_descriptors.GetDSVHandle(map.m_dsv[cascade]);
            commandList->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
            commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
            frames.BindLight(context.m_shadowLightAddresses[cascade]);

            for (std::size_t index = 0; index < m_batches.size(); ++index)
            {
                const auto& batch = m_batches[index];
                const auto& draw = commands[batch.m_first];
                const auto& item = context.m_renderItems[draw.m_renderItemIndex];
                const auto& pass = *draw.m_shaderPass;
                auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
                if (!pipeline || !frames.BindMaterial(context.m_device, context.m_resources, context.m_descriptors, *item.m_material))
                    continue;

                // InstancedStruct を使う Shader にはバッチ分の Object データを渡す
                if (item.m_shader->IsInstancing())
                {
                    m_instances.clear();
                    m_instances.reserve(batch.m_count);
                    for (const auto& command : commands.subspan(batch.m_first, batch.m_count))
                    {
                        const auto objectIndex = context.m_renderItems[command.m_renderItemIndex].m_objectIndex;
                        const auto& object = context.m_renderObjects[objectIndex];
                        m_instances.push_back({ object.m_worldMatrix, object.m_instanceColor });
                    }

                    const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(m_instances)));
                    if (address == 0)
                        continue;
                    commandList->SetGraphicsRootShaderResourceView(
                        static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);
                }
                else
                {
                    const auto& object = context.m_renderObjects[item.m_objectIndex];
                    const PerObjectConstants constants{ object.m_worldMatrix };
                    const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&constants, 1)));
                    if (address == 0)
                        continue;
                    commandList->SetGraphicsRootConstantBufferView(
                        static_cast<UINT>(DX12RootParameterIndex::PerObjectCBV), address);
                }
                commandList->SetPipelineState(pipeline);
                const auto& subMesh = item.m_mesh->m_subMeshes[item.m_subMeshIndex];
                frames.DrawMesh(context.m_resources, *item.m_mesh, subMesh, pass.m_pipeline.m_topology,
                    pass.m_pipeline.m_requiredVertexStreams, static_cast<UINT>(batch.m_count));
            }
        }

        // 同じビューの Forward が読み、次フレームもこの状態から書き込みを始める
        commandList->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        const auto read = CD3DX12_RESOURCE_BARRIER::Transition(texture,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commandList->ResourceBarrier(1, &read);

        auto end = std::chrono::high_resolution_clock::now();
        const auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
        Logger::Log("ShadowPass::Record took " + std::to_string(duration) + " microseconds");
    }
}
