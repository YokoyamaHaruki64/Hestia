/*=============================================================================

 File   : AssetData.h
 Desc   : 初期 Asset の CPU データと共有型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_DATA_H_
#define _ASSET_DATA_H_

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Utility/Include/Math/Vector3.h"
#include "API/AssetTypes.h"
#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    /// @brief Entity階層とComponentの保存データを保持するAsset
    struct Prefab
    {
        AssetHandle<Prefab> handle;
        std::string name;
        SerializedEntity root;
    };

    /// @brief Mesh の頂点位置。
    struct PositionVertex
    {
        std::array<float, 3> position{};
    };

    /// @brief Mesh の法線と接線。片方だけ設定する場合も、もう片方は既定値で埋まる。
    struct NormalTangentVertex
    {
        std::array<float, 3> normal{ 0.0f, 0.0f, -1.0f };
        std::array<float, 4> tangent{ 1.0f, 0.0f, 0.0f, 1.0f };
    };

    /// @brief Mesh の第一 UV 座標。
    struct PrimaryTexCoordVertex
    {
        std::array<float, 2> uv{};
    };

    /// @brief Mesh の頂点カラー。
    struct ColorVertex
    {
        std::array<float, 4> color{};
    };

    /// @brief CPU Mesh が保持する頂点 Stream の区分。
    enum class VertexStream
    {
        Position,
        NormalTangent,
        PrimaryTexCoord,
        Color,
        Count
    };

    /// @brief GPU Texture と CPU Asset 間で共有する形式。
    enum class TextureFormat
    {
        RGBA8Unorm,
        RGBA8Srgb
    };

    /// @brief 2D Texture の寸法、Mip 数、形式。
    struct TextureDesc
    {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mipLevels = 1;
        TextureFormat format = TextureFormat::RGBA8Unorm;

        /// @brief 初期 Texture 条件を満たす記述か確認する。
        /// @return 寸法が正で Mip が一つの場合: true。
        bool IsValid() const;
    };

    /// @brief Mesh 全体で共有する Index 配列内の描画範囲と MaterialSlot
    struct SubMesh
    {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        uint32_t materialSlot = 0;      // 描画側の Material 配列の添字。範囲外は代替 Material で描画
    };

    /// @brief 静的 Mesh の CPU 頂点 Stream、Index と SubMesh を保持する
    struct Mesh
    {
        AssetHandle<Mesh> handle;
        std::string name;
        std::vector<PositionVertex> positions;
        std::vector<NormalTangentVertex> normalTangents;
        std::vector<PrimaryTexCoordVertex> primaryTexCoords;
        std::vector<ColorVertex> colors;
        std::vector<uint32_t> indices;
        std::vector<SubMesh> subMeshes;
        Vector3 boundsCenter{};         // ローカル AABB の中心。ComputeBounds で確定する
        Vector3 boundsExtents{};        // ローカル AABB の各軸の半分の長さ

        /// @brief 登録時に全頂点からローカル AABB を確定する。空の Mesh は原点の点とする
        void ComputeBounds();

        /// @brief 必須 Stream、属性長、Index、GPU Buffer サイズ、SubMesh の範囲を検証する
        /// @return 全ての Mesh 契約を満たす場合: true。
        bool IsValid() const;

        /// @brief 描画範囲の数を返す。SubMesh 未指定の場合は全 Index を一つの範囲とする
        /// @pre IsValid() が true
        std::size_t GetSubMeshCount() const;

        /// @brief 描画範囲を取得する。SubMesh 未指定の場合は全 Index を MaterialSlot 0 に対応付ける
        /// @param index 取得する SubMesh の添字
        /// @param out 成功時に描画範囲を格納する
        /// @return 取得成功: true / 添字が範囲外: false
        /// @pre IsValid() が true
        bool GetSubMesh(std::size_t index, SubMesh& out) const;
    };

    /// @brief GPU Texture の参照情報だけを持つ CPU Asset。
    struct Texture
    {
        /// @brief 登録後の GPU 転送まで持つデコード済みの画素。転送の依頼で手放す
        struct PendingPixels
        {
            const void* data = nullptr;
            size_t rowPitch = 0;
            size_t slicePitch = 0;
            std::shared_ptr<const void> owner;  // data を所有する。転送コマンドの消化まで生かす
        };

        AssetHandle<Texture> handle;
        TextureDesc desc;
        PendingPixels pendingPixels;
    };

    inline bool TextureDesc::IsValid() const
    {
        if (width == 0 || height == 0 || mipLevels != 1)
            return false;

        switch (format)
        {
        case TextureFormat::RGBA8Unorm:
        case TextureFormat::RGBA8Srgb:
            return true;
        }

        return false;
    }

    inline void Mesh::ComputeBounds()
    {
        if (positions.empty())
        {
            boundsCenter = {};
            boundsExtents = {};
            return;
        }

        // 原点を含まない Mesh も最初の頂点を基準に範囲を求める
        const auto& first = positions.front().position;
        Vector3 minimum{ first[0], first[1], first[2] };
        Vector3 maximum = minimum;
        for (const auto& vertex : positions)
        {
            const auto& p = vertex.position;
            const Vector3 position{ p[0], p[1], p[2] };
            minimum = Vector3::ComponentMin(minimum, position);
            maximum = Vector3::ComponentMax(maximum, position);
        }

        boundsCenter = (minimum + maximum) * 0.5f;
        boundsExtents = (maximum - minimum) * 0.5f;
    }

    inline bool Mesh::IsValid() const
    {
        // 描画に必要な Stream と Index の有無を確認
        if (positions.empty() || indices.empty())
            return false;

        // 各 Stream と Index が GPU Buffer のサイズ上限に収まることを確認
        const std::size_t maxBufferBytes = UINT32_MAX;
        const auto fitsBuffer = [maxBufferBytes](std::size_t count, std::size_t elementSize)
        {
            return count <= maxBufferBytes / elementSize;
        };

        if (!fitsBuffer(positions.size(), sizeof(PositionVertex)) ||
            !fitsBuffer(normalTangents.size(), sizeof(NormalTangentVertex)) ||
            !fitsBuffer(primaryTexCoords.size(), sizeof(PrimaryTexCoordVertex)) ||
            !fitsBuffer(colors.size(), sizeof(ColorVertex)) ||
            !fitsBuffer(indices.size(), sizeof(uint32_t)))
            return false;

        // 頂点ごとの属性数を揃え、Index が共有頂点配列を参照することを確認
        const std::size_t vertexCount = positions.size();
        if ((!normalTangents.empty() && normalTangents.size() != vertexCount) ||
            (!primaryTexCoords.empty() && primaryTexCoords.size() != vertexCount) ||
            (!colors.empty() && colors.size() != vertexCount))
            return false;

        for (const uint32_t index : indices)
        {
            if (index >= vertexCount)
                return false;
        }

        // 描画範囲の終端を加算せず、共有 Index 配列の残り要素数で検証
        const std::size_t indexCount = indices.size();
        for (const SubMesh& subMesh : subMeshes)
        {
            if (subMesh.indexCount == 0 ||
                subMesh.firstIndex >= indexCount ||
                subMesh.indexCount > indexCount - subMesh.firstIndex)
                return false;
        }

        return true;
    }

    inline std::size_t Mesh::GetSubMeshCount() const
    {
        return subMeshes.empty() ? 1 : subMeshes.size();
    }

    inline bool Mesh::GetSubMesh(std::size_t index, SubMesh& out) const
    {
        if (index >= GetSubMeshCount())
            return false;

        // SubMesh を持たない既存 Mesh は全 Index を Slot 0 で描画する範囲を返す
        out = subMeshes.empty()
            ? SubMesh{ 0, static_cast<uint32_t>(indices.size()), 0 }
            : subMeshes[index];
        return true;
    }
}

#endif // _ASSET_DATA_H_
