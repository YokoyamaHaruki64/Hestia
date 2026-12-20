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

namespace Hestia
{
    using Microsoft::WRL::ComPtr;

    class Material;
    class MaterialShader;
    class RenderTarget;

    inline constexpr uint32_t MATERIAL_CONSTANT_BUFFER_REGISTER = 3; // Root Signature と生成 HLSL の PerMaterial で共有する b 番号

    struct DXTexture
    {
        ComPtr<ID3D12Resource> resource;
        uint32_t srvIndex = UINT32_MAX;                 // Shader-Visible ヒープ上の位置。UINT32_MAX は未作成
    };

    /// @brief レンダースレッド専有の同期済み Material 表現
    struct DXMaterial
    {
        const MaterialShader* shader = nullptr;         // AssetSystem から借用。ロード後は不変
        uint32_t sortIndex = 0;                         // Material の Handle の index。Forward の Sort Key に使う
        std::vector<std::byte> constantBuffer;          // Texture の位置へ SRV インデックスを書き込み済みの定数
    };

    struct MaterialTextureSync
    {
        uint32_t offset;                                // constantBuffer 内で SRV インデックスを書くバイト位置
        AssetHandle<Texture> handle;
    };

    /// @brief メインスレッドからレンダースレッドへ送る Material 同期データ
    struct MaterialSyncData
    {
        const Material* key = nullptr;                  // DXMaterial の検索キー。レンダースレッドは値を読まない
        const MaterialShader* shader = nullptr;
        uint32_t sortIndex = 0;
        std::vector<std::byte> constantBuffer;          // メイン側の定数のコピー。SRV インデックスはレンダー側で書く
        std::vector<MaterialTextureSync> textures;
    };

    struct PerFrameConstants
    {
        float time;                                     // TimeSystem::TotalTime の秒
        uint32_t skyTextureIndex;                       // Sky Texture の SRV。未設定時は黒 Texture
    };
    static_assert(sizeof(PerFrameConstants) == 8 && offsetof(PerFrameConstants, skyTextureIndex) == 4);

    /// @brief カメラの描画先と設定をフレームへ提出するデータ
    struct CameraSubmission
    {
        const RenderTarget* target = nullptr;           // メインスレッド所有の描画先。レンダー側では GPU 資源の検索キー
        CameraConstants camera;
        CameraClearMode clearMode = CameraClearMode::ClearColor;
        bool renderUI = false;                          // このビューにスクリーンスペース UI を重ねるか
        int targetWidth = 0;                            // 提出時点の target の寸法。レンダースレッドが target を読まないようメインでコピーする
        int targetHeight = 0;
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
        Vector3 color;                                  // intensity を掛ける前の色
        float intensity;                                // 0 以下は影を描かない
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
        uint32_t vertexCount = 0;
        std::vector<SubMesh> subMeshes;
#if HESTIA_PROFILE_COUNTERS
        std::vector<std::uint32_t> subMeshUniqueVertexCounts; // SubMesh が参照する頂点の重複なし件数
#endif
        Vector3 boundsCenter{};                         // ローカル空間の AABB 中心
        Vector3 boundsExtents{};                        // ローカル空間の AABB 半幅
    };

    /// @brief Material Slot はフレーム共有配列の範囲で表す
    struct DynamicRenderSubmission
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        AssetHandle<Mesh> mesh;
        uint32_t materialOffset = 0;                    // RenderFramePacket::dynamicMaterials 内の先頭
        uint32_t materialCount = 0;
        uint32_t overrideOffset = 0;                    // RenderFramePacket::dynamicOverrides 内の先頭
        uint32_t overrideCount = 0;
    };

    /// @brief ECS の構造変更に依存しない Static の更新値。Material は AssetSystem から借用
    struct StaticRenderableData
    {
        EntityHandle entity;
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        AssetHandle<Mesh> mesh;
        std::vector<const Material*> materials;         // MaterialSlot 順
        std::vector<InstancePropertyOverride> overrides;
    };

    /// @brief Canvas の投影と画像を含む矩形 UI の提出値
    struct UIDrawItem
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity(); // Canvas の投影。View は単位行列として扱う
        Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
        AssetHandle<Mesh> mesh;
        const Material* material = nullptr;             // null は代替 Material
        AssetHandle<Texture> mainImage;                 // 無効な Handle は白 Texture
        std::int32_t priority = 0;                      // 小さいほど先に描く。同値は提出順
    };

    /// @brief 各 Pass が共有する解決済みの SubMesh
    /// @note Asset と GPU Mesh は全ビューの Record が終わるまで借用する
    struct RenderItem
    {
        const DXMesh* mesh;
        const DXMaterial* material;
        const MaterialShader* shader;
        std::size_t subMeshIndex;
        std::size_t objectIndex;                        // 同じ収集で作った World 行列列の添字
        const std::byte* packedInstance = nullptr;      // Static の上書き済みインスタンスデータ。null は行列と既定値から作る
        std::span<const InstancePropertyOverride> overrides{}; // Dynamic の上書き値。BindInstances でパックする
    };

    /// @brief メインスレッドからレンダースレッドへ受け渡す 1 フレーム分の値データ
    struct RenderFramePacket
    {
        std::uint64_t frameNumber = 0;                  // Profiler でメインとレンダーの計測を対応付ける番号
        ProfileRecordMode profileMode = ProfileRecordMode::Off;
        float totalTime = 0.0f;
        std::vector<CameraSubmission> cameras;
        std::optional<DirectionalLightData> light;      // 未提出時は Backend の確認用ライトを影なしで使う
        const Material* skyMaterial = nullptr;
        std::vector<DynamicRenderSubmission> dynamicSubmissions;
        std::vector<const Material*> dynamicMaterials;  // 全提出の Material Slot を連結した列
        std::vector<InstancePropertyOverride> dynamicOverrides; // 全提出の上書き値を連結した列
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
