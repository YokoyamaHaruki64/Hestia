/*=============================================================================

 File   : DX12Object.h
 Desc   : DX12Backend で使用するオブジェクトを定義

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_OBJECT_H_
#define _DX12_OBJECT_H_

#include "Utility/Include/WindowsHeaders.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <vector>
#include <array>
#include <string>

#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"
#include <cstdint>
#include <cstddef>
#include <optional>
#include <span>

#include "API/EntityHandle.h"
#include "Asset/AssetData.h"
#include "Graphics/Camera.h"
#include "Graphics/InstancePropertyBlock.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

using Microsoft::WRL::ComPtr;

namespace Hestia
{
    class Material;
    class MaterialShader;
    class RenderTarget;

    inline constexpr uint32_t MATERIAL_CONSTANT_BUFFER_REGISTER = 3;

    struct DXTexture
    {
        ComPtr<ID3D12Resource> resource;
        uint32_t srvIndex = UINT32_MAX;
    };

    /// @brief レンダースレッド専有の同期済み Material 表現
    struct DXMaterial
    {
        const MaterialShader* shader = nullptr;
        uint32_t sortIndex = 0;
        std::vector<std::byte> constantBuffer;
    };

    struct MaterialTextureSync
    {
        uint32_t offset;
        AssetHandle<Texture> handle;
    };

    /// @brief メインスレッドからレンダースレッドへ送る Material 同期データ
    struct MaterialSyncData
    {
        const Material* key = nullptr;
        const MaterialShader* shader = nullptr;
        uint32_t sortIndex = 0;
        std::vector<std::byte> constantBuffer;
        std::vector<MaterialTextureSync> textures;
    };

    struct PerFrameConstants
    {
        float time;
        uint32_t skyTextureIndex;
    };
    static_assert(sizeof(PerFrameConstants) == 8 && offsetof(PerFrameConstants, skyTextureIndex) == 4);

    /// @brief カメラの描画先と設定をフレームへ提出するデータ
    struct CameraSubmission
    {
        const RenderTarget* target = nullptr;
        CameraConstants camera;
        CameraClearMode clearMode = CameraClearMode::ClearColor;
        bool renderUI = false;
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
    };

    /// @brief b1 で GPU に渡す行列とワールド位置
    struct CameraShaderConstants
    {
        Matrix4x4_SIMD view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        Vector3 position{};
    };
    static_assert(sizeof(CameraShaderConstants) == 144 && offsetof(CameraShaderConstants, position) == 128);

    /// @brief ECS からフレームへ提出する平行光
    struct DirectionalLightData
    {
        Vector3 direction; // 光の進行方向
        Vector3 color;
        float intensity;
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
    };

    /// @brief ShadowCaster と Forward が同じビューで参照する照明定数
    struct LightConstants
    {
        std::array<Matrix4x4_SIMD, 4> shadowViewProjections{
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity(),
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity() };
        Vector3 direction;
        float intensity;
        Vector3 color;
        float lightPadding = 0.0f;
        std::array<float, 4> cascadeFarDistances{};
        std::array<float, 4> cascadeBlendStarts{};
        std::array<float, 4> cascadeWorldTexelSizes{};
        std::uint32_t cascadeCount = 0;
        std::uint32_t cascadeIndex = 0;
        std::uint32_t shadowMapIndex = UINT32_MAX;
    };
    static_assert(sizeof(LightConstants) == 352 && offsetof(LightConstants, direction) == 256 &&
        offsetof(LightConstants, color) == 272 && offsetof(LightConstants, lightPadding) == 284 &&
        offsetof(LightConstants, cascadeFarDistances) == 288 &&
        offsetof(LightConstants, cascadeBlendStarts) == 304 &&
        offsetof(LightConstants, cascadeWorldTexelSizes) == 320 &&
        offsetof(LightConstants, cascadeCount) == 336 && offsetof(LightConstants, cascadeIndex) == 340 &&
        offsetof(LightConstants, shadowMapIndex) == 344);

    static_assert(sizeof(Matrix4x4_SIMD) == 64);

    struct DXVertexBuffer
    {
        ComPtr<ID3D12Resource> resource;
        D3D12_VERTEX_BUFFER_VIEW view{};
    };

    struct DXMesh
    {
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> streams;
        ComPtr<ID3D12Resource> indexBuffer;
        D3D12_INDEX_BUFFER_VIEW indexView{};
        uint32_t vertexCount = 0;
        std::vector<SubMesh> subMeshes;
#if HESTIA_PROFILE_COUNTERS
        std::vector<std::uint32_t> subMeshUniqueVertexCounts;
#endif
        Vector3 boundsCenter{};
        Vector3 boundsExtents{};
    };

    /// @brief Material Slot はフレーム共有配列の範囲で表す
    struct DynamicRenderSubmission
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        AssetHandle<Mesh> mesh;
        uint32_t materialOffset = 0;
        uint32_t materialCount = 0;
        uint32_t overrideOffset = 0;
        uint32_t overrideCount = 0;
    };

    /// @brief ECS の構造変更に依存しない Static の更新値。Material は AssetSystem から借用
    struct StaticRenderableData
    {
        EntityHandle entity;
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        AssetHandle<Mesh> mesh;
        std::vector<const Material*> materials;
        std::vector<InstancePropertyOverride> overrides;
    };

    /// @brief Canvas の投影と画像を含む矩形 UI の提出値
    struct UIDrawItem
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
        AssetHandle<Mesh> mesh;
        const Material* material = nullptr;
        AssetHandle<Texture> mainImage;
        std::int32_t priority = 0;
    };

    /// @brief 各 Pass が共有する解決済みの SubMesh
    /// @note Asset と GPU Mesh は全ビューの Record が終わるまで借用する
    struct RenderItem
    {
        const DXMesh* mesh;
        const DXMaterial* material;
        const MaterialShader* shader;
        std::size_t subMeshIndex;
        std::size_t objectIndex;
        const std::byte* packedInstance = nullptr;
        std::span<const InstancePropertyOverride> overrides{};
    };

    /// @brief メインスレッドからレンダースレッドへ受け渡す 1 フレーム分の値データ
    struct RenderFramePacket
    {
        std::uint64_t frameNumber = 0;
        ProfileRecordMode profileMode = ProfileRecordMode::Off;
        float totalTime = 0.0f;
        std::vector<CameraSubmission> cameras;
        std::optional<DirectionalLightData> light;
        const Material* skyMaterial = nullptr;
        std::vector<DynamicRenderSubmission> dynamicSubmissions;
        std::vector<const Material*> dynamicMaterials;
        std::vector<InstancePropertyOverride> dynamicOverrides;
        std::vector<UIDrawItem> uiItems;

        void Clear()
        {
            frameNumber = 0;
            profileMode = ProfileRecordMode::Off;
            totalTime = 0.0f;
            cameras.clear();
            light.reset();
            skyMaterial = nullptr;
            dynamicSubmissions.clear();
            dynamicMaterials.clear();
            dynamicOverrides.clear();
            uiItems.clear();
        }
    };

}

#endif // _DX12_OBJECT_H_
