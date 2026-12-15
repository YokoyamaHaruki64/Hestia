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
#include <cstdint>
#include <cstddef>
#include <deque>
#include <optional>

#include "Asset/AssetData.h"
#include "Graphics/Camera.h"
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
    inline constexpr uint32_t OBJECT_CONSTANT_BUFFER_REGISTER = 4;

    struct DXTexture
    {
        ComPtr<ID3D12Resource> m_resource;
        uint32_t m_srvIndex = UINT32_MAX;
    };

    /// @brief レンダースレッド専有の同期済み Material 表現
    struct DXMaterial
    {
        const MaterialShader* m_shader = nullptr;
        uint32_t m_sortIndex = 0;
        std::vector<std::byte> m_constantBuffer;
    };

    struct MaterialTextureSync
    {
        uint32_t m_offset;
        AssetHandle<Texture> m_handle;
    };

    /// @brief メインスレッドからレンダースレッドへ送る Material 同期データ
    struct MaterialSyncData
    {
        const Material* m_key = nullptr;
        const MaterialShader* m_shader = nullptr;
        uint32_t m_sortIndex = 0;
        std::vector<std::byte> m_constantBuffer;
        std::vector<MaterialTextureSync> m_textures;
    };

    struct PerFrameConstants
    {
        float m_time;
        uint32_t m_skyTextureIndex;
    };
    static_assert(sizeof(PerFrameConstants) == 8 && offsetof(PerFrameConstants, m_skyTextureIndex) == 4);

    /// @brief カメラの描画先と設定をフレームへ提出するデータ
    struct CameraSubmission
    {
        const RenderTarget* m_target = nullptr;
        CameraConstants m_camera;
        CameraClearMode m_clearMode = CameraClearMode::ClearColor;
        bool m_renderUI = false;
    };

    /// @brief b1 で GPU に渡す行列とワールド位置
    struct CameraShaderConstants
    {
        Matrix4x4_SIMD m_view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD m_projection = Matrix4x4_SIMD::Identity();
        Vector3 m_position{};
    };
    static_assert(sizeof(CameraShaderConstants) == 144 && offsetof(CameraShaderConstants, m_position) == 128);

    /// @brief ECS からフレームへ提出する平行光
    struct DirectionalLightData
    {
        Vector3 m_direction; // 光の進行方向
        Vector3 m_color;
        float m_intensity;
    };

    /// @brief ShadowCaster と Forward が同じビューで参照する照明定数
    struct LightConstants
    {
        std::array<Matrix4x4_SIMD, 4> m_shadowViewProjections{
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity(),
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity() };
        Vector3 m_direction;
        float m_intensity;
        Vector3 m_color;
        float m_lightPadding = 0.0f;
        std::array<float, 4> m_cascadeFarDistances{};
        std::array<float, 4> m_cascadeBlendStarts{};
        std::array<float, 4> m_cascadeWorldTexelSizes{};
        std::uint32_t m_cascadeCount = 0;
        std::uint32_t m_cascadeIndex = 0;
        std::uint32_t m_shadowMapIndex = UINT32_MAX;
    };
    static_assert(sizeof(LightConstants) == 352 && offsetof(LightConstants, m_direction) == 256 &&
        offsetof(LightConstants, m_color) == 272 && offsetof(LightConstants, m_lightPadding) == 284 &&
        offsetof(LightConstants, m_cascadeFarDistances) == 288 &&
        offsetof(LightConstants, m_cascadeBlendStarts) == 304 &&
        offsetof(LightConstants, m_cascadeWorldTexelSizes) == 320 &&
        offsetof(LightConstants, m_cascadeCount) == 336 && offsetof(LightConstants, m_cascadeIndex) == 340 &&
        offsetof(LightConstants, m_shadowMapIndex) == 344);

    struct PerObjectConstants
    {
        Matrix4x4_SIMD worldMatrix;
    };

    struct InstanceConstants
    {
        Matrix4x4_SIMD m_worldMatrix;
        Vector4 m_color;
    };
    static_assert(sizeof(InstanceConstants) == 80 && offsetof(InstanceConstants, m_color) == 64);

    struct DXVertexBuffer
    {
        ComPtr<ID3D12Resource> m_resource;
        D3D12_VERTEX_BUFFER_VIEW m_view{};
    };

    struct DXMesh
    {
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> m_streams;
        ComPtr<ID3D12Resource> m_indexBuffer;
        D3D12_INDEX_BUFFER_VIEW m_indexView{};
        uint32_t m_vertexCount = 0;
        std::vector<SubMesh> m_subMeshes;
    };

    enum class RendererKind : std::uint8_t
    {
        None,
        Mesh,
        UI
    };

    /// @brief 1オブジェクト分の描画提出
    /// @note Mesh と Material は非所有参照。提出の消費まで参照先を維持する
    struct RenderData
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        const Mesh* mesh = nullptr;

        /// @brief SubMesh の MaterialSlot に対応する Material の配列
        /// @note 範囲外または空の Slot は描画前に代替 Material へ解決する
        std::vector<const Material*> materials;
        Vector4 instanceColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        RendererKind rendererKind = RendererKind::None;
        /// @brief Renderer 固有データ。UI の場合は UIRenderContext を指す
        void* context = nullptr;
    };

    struct UIRenderContext
    {
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        AssetHandle<Texture> mainImage;
        std::int32_t priority = 0;
    };

    /// @brief 描画対象の Renderer ごとにフレーム内で共有する値
    struct RenderObjectData
    {
        Matrix4x4_SIMD m_worldMatrix;
        Vector4 m_instanceColor;
        RendererKind m_rendererKind;
        void* m_context;
    };

    /// @brief 各 Pass が共有する解決済みの SubMesh
    /// @note Asset と GPU Mesh は全ビューの Record が終わるまで借用する
    struct RenderItem
    {
        const DXMesh* m_mesh;
        const DXMaterial* m_material;
        const MaterialShader* m_shader;
        std::size_t m_subMeshIndex;
        std::size_t m_objectIndex;
    };

    /// @brief メインスレッドからレンダースレッドへ受け渡す 1 フレーム分の値データ
    struct RenderFramePacket
    {
        std::uint64_t m_frameNumber = 0;
        float m_totalTime = 0.0f;
        std::vector<CameraSubmission> m_cameras;
        std::optional<DirectionalLightData> m_light;
        const Material* m_skyMaterial = nullptr;
        std::vector<RenderData> m_renderQueue;
        std::deque<UIRenderContext> m_rendererContexts;

        void Clear()
        {
            m_frameNumber = 0;
            m_totalTime = 0.0f;
            m_cameras.clear();
            m_light.reset();
            m_skyMaterial = nullptr;
            m_renderQueue.clear();
            m_rendererContexts.clear();
        }
    };

}

#endif // _DX12_OBJECT_H_
