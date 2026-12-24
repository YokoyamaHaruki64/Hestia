/*=============================================================================

 File   : DX12Types.h
 Desc   : レンダースレッドが使う GPU 資源と定数バッファの型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_TYPES_H_
#define _DX12_TYPES_H_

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

#include "Graphics/RenderSubmission.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{
    using Microsoft::WRL::ComPtr;

    class MaterialShader;

    inline constexpr uint32_t MATERIAL_CONSTANT_BUFFER_REGISTER = 3; // Root Signature と生成 HLSL の PerMaterial で共有する b 番号

    inline constexpr uint32_t SHADING_MODEL_CONSTANT_BUFFER_REGISTER = 6; // .litsh の Properties

    struct DXTexture
    {
        ComPtr<ID3D12Resource> resource;
        uint32_t srvIndex = UINT32_MAX;                 // Shader-Visible ヒープ上の位置。UINT32_MAX は未作成
    };

    /// @brief レンダースレッド専有の同期済み Material 表現
    struct DXMaterial
    {
        const MaterialShader* shader = nullptr;         // AssetSystem から借用。ロード後は不変
        uint32_t handleIndex = 0;                       // Material の Handle の index。並べ替えのキーに使う
        std::vector<std::byte> constantBuffer;          // Texture の位置へ SRV インデックスを書き込み済みの定数
    };

    struct PerFrameConstants
    {
        float time;                                     // TimeSystem::TotalTime の秒
    };
    static_assert(sizeof(PerFrameConstants) == 4);

    /// @brief b1 で GPU に渡す、ビューごとの値。Core.hlsl の CameraBuffer と並びを一致させる
    struct CameraShaderConstants
    {
        Matrix4x4_SIMD view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        Vector3 position{};
        std::uint32_t frameIndex = 0;                   // レイの向きを毎フレーム変えるための番号
        Matrix4x4_SIMD viewProjection = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD inverseViewProjection = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD previousViewProjection = Matrix4x4_SIMD::Identity();
        Vector3 ambientColor{};
        std::uint32_t hasPreviousFrame = 0;             // PreviousSceneColor に前フレームの画面が入っているか
        Color backgroundColor{};
        Vector2 screenSize{};
        Vector2 padding{};
    };
    static_assert(sizeof(CameraShaderConstants) == 384 && offsetof(CameraShaderConstants, position) == 128 &&
        offsetof(CameraShaderConstants, viewProjection) == 144 && offsetof(CameraShaderConstants, ambientColor) == 336 &&
        offsetof(CameraShaderConstants, backgroundColor) == 352 && offsetof(CameraShaderConstants, screenSize) == 368);

    /// @brief ShadowCaster と Forward が同じビューで参照する照明定数
    struct LightConstants
    {
        std::array<Matrix4x4_SIMD, 4> shadowViewProjections{
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity(),
            Matrix4x4_SIMD::Identity(), Matrix4x4_SIMD::Identity() };
        Vector3 direction;
        float intensity;
        Vector3 color;
        float lightPadding = 0.0f;                      // HLSL の 16 バイト境界に合わせる詰め物
        std::array<float, 4> cascadeFarDistances{};     // カメラからの距離で表す各カスケードの終端
        std::array<float, 4> cascadeBlendStarts{};      // 次のカスケードと混ぜ始める距離
        std::array<float, 4> cascadeWorldTexelSizes{};  // 1 テクセルが覆うワールド幅。法線方向のずらし量に使う
        std::uint32_t cascadeCount = 0;                 // 0 は影なし
        std::uint32_t cascadeIndex = 0;                 // ShadowCaster が描くカスケード。Forward では使わない
        std::uint32_t shadowMapIndex = UINT32_MAX;      // 影用深度配列の SRV。影なしビューは共用 null SRV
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
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> streams; // resource が null の Stream は共用の既定値で補う
        ComPtr<ID3D12Resource> indexBuffer;
        D3D12_INDEX_BUFFER_VIEW indexView{};
        std::vector<SubMesh> subMeshes;
        uint32_t handleIndex = 0;                       // Mesh の Handle の index。並べ替えのキーに使う
#if HESTIA_PROFILE_COUNTERS
        std::vector<std::uint32_t> subMeshUniqueVertexCounts; // SubMesh が参照する頂点の重複なし件数
#endif
    };

    /// @brief 各 Pass が共有する解決済みの SubMesh
    /// @note Asset と GPU Mesh は全ビューの Record が終わるまで借用する
    struct RenderItem
    {
        const DXMesh* mesh;
        const DXMaterial* material;
        const MaterialShader* shader;
        std::size_t subMeshIndex;
        const Matrix4x4_SIMD* world;                    // 受け渡し枠か Static の行列。全ビューの記録が終わるまで借用する
        const std::byte* packedInstance = nullptr;      // Static の上書き済みインスタンスデータ。null は行列と既定値から作る
        std::span<const InstancePropertyOverride> overrides{}; // Dynamic の上書き値。BindInstances でパックする
        const Matrix4x4_SIMD* previousWorld = nullptr;  // 前フレームの行列。GBuffer の収集だけが設定する
    };
}

#endif // _DX12_TYPES_H_
