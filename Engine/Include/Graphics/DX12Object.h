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

#include "Asset/AssetData.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

using Microsoft::WRL::ComPtr;

namespace Hestia
{
    class Material;

    static constexpr uint32_t MATERIAL_CONSTANT_BUFFER_REGISTER = 2;
    static constexpr uint32_t MATERIAL_TEXTURE_REGISTER_SPACE = 1;
    static constexpr uint32_t INSTANCE_BUFFER_REGISTER_SPACE = 2;
    static constexpr int MAX_MATERIAL_TEXTURE = 16;

    struct DXTexture
    {
        ComPtr<ID3D12Resource> m_resource;
        uint32_t m_masterSRVIndex = UINT32_MAX;
    };

    struct PerFrameConstants
    {
        float m_time;
    };

    enum class DX12View { Game, Scene, Count };

    using DX12ViewTextures = std::array<D3D12_GPU_DESCRIPTOR_HANDLE, static_cast<std::size_t>(DX12View::Count)>;

    struct CameraConstants
    {
        Matrix4x4_SIMD m_view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD m_projection = Matrix4x4_SIMD::Identity();
        Vector3 m_position{};
    };

    struct PerObjectConstants
    {
        Matrix4x4_SIMD worldMatrix;
    };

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

    /// @brief 1オブジェクト分の描画提出
    /// @note Mesh と Material は非所有参照。提出の消費まで参照先を維持する
    struct RenderData
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        const Mesh* mesh = nullptr;

        /// @brief SubMesh の MaterialSlot に対応する Material の配列
        /// @note 範囲外または空の Slot に対応する SubMesh は描画しない
        std::vector<const Material*> materials;
        Vector4 instanceColor{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    /// @brief 1件のスクリーンスペースUI描画要求
    struct UIRenderItem
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        AssetHandle<Texture> mainImage;
        AssetHandle<Material> material;
        Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
        int priority = 0;
    };
}

#endif // _DX12_OBJECT_H_
