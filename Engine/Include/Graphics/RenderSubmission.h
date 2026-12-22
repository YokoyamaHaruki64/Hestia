/*=============================================================================

 File   : RenderSubmission.h
 Desc   : メインスレッドからレンダースレッドへ渡す提出と同期の型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_SUBMISSION_H_
#define _RENDER_SUBMISSION_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "API/EntityHandle.h"
#include "Asset/AssetData.h"
#include "Graphics/Camera.h"
#include "Graphics/InstancePropertyBlock.h"
#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

// スレッドをまたぐ型だけを置き、d3d12 の型を含めない。GPU の型は DX12Types.h に置く
namespace Hestia
{
    class Material;
    class MaterialShader;
    class RenderTarget;

    inline constexpr int DX12_FRAME_COUNT = 2;              // 同時に記録・実行するフレーム数。受け渡し枠の数も兼ねる
    struct MaterialTextureSync
    {
        uint32_t offset;                                // constantBuffer 内で SRV インデックスを書くバイト位置
        AssetHandle<Texture> handle;
        bool blackFallback = false;                     // 未設定・未解決なら黒 Texture で補う（既定は白）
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

    /// @brief カメラの描画先と設定をフレームへ提出するデータ
    struct CameraSubmission
    {
        const RenderTarget* target = nullptr;           // メインスレッド所有の描画先。レンダー側では GPU 資源の検索キー
        CameraConstants camera;
        CameraClearMode clearMode = CameraClearMode::ClearColor;
        const Material* backgroundMaterial = nullptr;   // clearMode が Material のとき全画面に描く。AssetSystem から借用
        bool renderUI = false;                          // このビューにスクリーンスペース UI を重ねるか
        int targetWidth = 0;                            // 提出時点の target の寸法。レンダースレッドが target を読まないようメインでコピーする
        int targetHeight = 0;
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
    };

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

    /// @brief Material Slot はフレーム共有配列の範囲で表す
    struct DynamicRenderSubmission
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        Vector3 boundsCenter{};                         // ECS の WorldBounds で計算済みのワールド AABB
        Vector3 boundsExtents{};
        AssetHandle<Mesh> mesh;
        uint32_t materialOffset = 0;                    // 同じ DynamicSubmissionBuffer の materials 内の先頭
        uint32_t materialCount = 0;
        uint32_t overrideOffset = 0;                    // 同じ DynamicSubmissionBuffer の overrides 内の先頭
        uint32_t overrideCount = 0;
    };

    /// @brief Dynamic の提出列の 1 区画。フレームは区画の配列を持ち、並列の Process はジョブごとに 1 区画へ書く
    /// @note Material と上書き値は区画内の全提出を連結した列に持ち、各提出はこの区画内の範囲を指す
    struct DynamicSubmissionBuffer
    {
        std::vector<DynamicRenderSubmission> submissions;
        std::vector<const Material*> materials;
        std::vector<InstancePropertyOverride> overrides;

        /// @brief 1 件をコピーして追加する
        /// @return 無効な Mesh は追加せず false
        bool Add(const Matrix4x4_SIMD& worldMatrix, const Vector3& boundsCenter, const Vector3& boundsExtents,
            AssetHandle<Mesh> mesh, std::span<const Material* const> slotMaterials,
            std::span<const InstancePropertyOverride> slotOverrides)
        {
            if (!mesh.IsValid())
                return false;

            submissions.push_back({ worldMatrix, boundsCenter, boundsExtents, mesh,
                static_cast<uint32_t>(materials.size()), static_cast<uint32_t>(slotMaterials.size()),
                static_cast<uint32_t>(overrides.size()), static_cast<uint32_t>(slotOverrides.size()) });
            materials.insert(materials.end(), slotMaterials.begin(), slotMaterials.end());
            overrides.insert(overrides.end(), slotOverrides.begin(), slotOverrides.end());
            return true;
        }

        void Clear()
        {
            submissions.clear();
            materials.clear();
            overrides.clear();
        }
    };

    /// @brief ECS の構造変更に依存しない Static の更新値。Material は AssetSystem から借用
    struct StaticRenderableData
    {
        EntityHandle entity;
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();
        Vector3 boundsCenter{};                         // ECS の WorldBounds で計算済みのワールド AABB
        Vector3 boundsExtents{};
        AssetHandle<Mesh> mesh;
        std::vector<const Material*> materials;         // MaterialSlot 順
        std::vector<InstancePropertyOverride> overrides;
    };

    /// @brief 1 フレーム分の Static の変化。レンダー側は Clear、削除、追加・更新の順に適用する
    /// @note 同じフレームの変化の中で Entity は重複しない
    struct StaticRenderableChanges
    {
        bool clear = false;                             // 旧 Scene の Static 登録をすべて解除する
        std::vector<EntityHandle> removed;              // 登録を解除する Entity
        std::vector<StaticRenderableData> upserted;     // 登録・更新する Entity

        bool IsEmpty() const { return !clear && removed.empty() && upserted.empty(); }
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

    /// @brief メインスレッドからレンダースレッドへ受け渡す 1 フレーム分の値データ
    struct RenderFramePacket
    {
        std::uint64_t frameNumber = 0;                  // Profiler でメインとレンダーの計測を対応付ける番号
        ProfileRecordMode profileMode = ProfileRecordMode::Off;
        float totalTime = 0.0f;
        std::vector<CameraSubmission> cameras;
        std::optional<DirectionalLightData> light;      // 未提出時は Backend の確認用ライトを影なしで使う
        // Dynamic の提出を区画の順に並べたもの。区画の数は書き手が決め、縮めずに容量を残す
        std::vector<DynamicSubmissionBuffer> dynamic;
        std::vector<UIDrawItem> uiItems;

        void Clear()
        {
            frameNumber = 0;
            profileMode = ProfileRecordMode::Off;
            totalTime = 0.0f;
            cameras.clear();
            light.reset();
            // 区画の数と各区画の容量は残し、次のフレームの書き手が再確保せずに使えるようにする
            for (auto& segment : dynamic)
                segment.Clear();
            uiItems.clear();
        }
    };
}

#endif // _RENDER_SUBMISSION_H_
