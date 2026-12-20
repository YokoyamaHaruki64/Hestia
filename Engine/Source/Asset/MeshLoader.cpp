/*=============================================================================

 File   : MeshLoader.cpp
 Desc   : Mesh Assetのバイナリ読み込みと書き出しを実装する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetTraits.h"

#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"
#include "Serialize/Serializer.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <type_traits>

namespace Hestia
{
    namespace
    {
        // 一辺 1 の立方体 Mesh を作る
        std::unique_ptr<Mesh> CreateCubeMesh()
        {
            auto mesh = std::make_unique<Mesh>();
            constexpr float halfSize = 0.5f;
            constexpr std::array<std::array<std::array<float, 3>, 4>, 6> faces = {{
                {{{-halfSize, -halfSize, -halfSize}, {-halfSize, halfSize, -halfSize},
                  {halfSize, halfSize, -halfSize}, {halfSize, -halfSize, -halfSize}}},
                {{{-halfSize, -halfSize, halfSize}, {halfSize, -halfSize, halfSize},
                  {halfSize, halfSize, halfSize}, {-halfSize, halfSize, halfSize}}},
                {{{-halfSize, -halfSize, halfSize}, {-halfSize, halfSize, halfSize},
                  {-halfSize, halfSize, -halfSize}, {-halfSize, -halfSize, -halfSize}}},
                {{{halfSize, -halfSize, -halfSize}, {halfSize, halfSize, -halfSize},
                  {halfSize, halfSize, halfSize}, {halfSize, -halfSize, halfSize}}},
                {{{-halfSize, -halfSize, halfSize}, {-halfSize, -halfSize, -halfSize},
                  {halfSize, -halfSize, -halfSize}, {halfSize, -halfSize, halfSize}}},
                {{{-halfSize, halfSize, -halfSize}, {-halfSize, halfSize, halfSize},
                  {halfSize, halfSize, halfSize}, {halfSize, halfSize, -halfSize}}}
            }};
            constexpr std::array<std::array<float, 3>, 6> normals = {{
                {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f},
                {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                {0.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}
            }};
            constexpr std::array<std::array<float, 3>, 6> tangents = {{
                {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f},
                {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}
            }};
            constexpr std::array<std::array<float, 2>, 4> uvs = {{
                {0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}
            }};

            // 面ごとに頂点を分け、法線と UV の継ぎ目を保つ
            for (std::size_t face = 0; face < faces.size(); ++face)
            {
                const uint32_t firstVertex = static_cast<uint32_t>(mesh->positions.size());
                for (std::size_t vertex = 0; vertex < 4; ++vertex)
                {
                    mesh->positions.push_back({ faces[face][vertex] });
                    mesh->normalTangents.push_back({ normals[face], {
                        tangents[face][0], tangents[face][1], tangents[face][2], 1.0f
                    } });
                    mesh->primaryTexCoords.push_back({ uvs[vertex] });
                }

                mesh->indices.insert(mesh->indices.end(), {
                    firstVertex, firstVertex + 1, firstVertex + 2,
                    firstVertex, firstVertex + 2, firstVertex + 3
                });
            }

            return mesh;
        }

        // XZ 平面上の 10 m 四方、10 分割の上向き平面 Mesh を作る
        std::unique_ptr<Mesh> CreatePlaneMesh()
        {
            auto mesh = std::make_unique<Mesh>();
            constexpr uint32_t divisions = 10;
            constexpr uint32_t verticesPerSide = divisions + 1;
            constexpr float spacing = 1.0f;
            constexpr float halfSize = divisions * spacing * 0.5f;

            // 1 m 間隔で頂点 Stream を作成
            for (uint32_t z = 0; z < verticesPerSide; ++z)
            {
                for (uint32_t x = 0; x < verticesPerSide; ++x)
                {
                    mesh->positions.push_back({ {
                        -halfSize + x * spacing, 0.0f, -halfSize + z * spacing
                    } });
                    mesh->normalTangents.push_back({
                        { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }
                    });
                    mesh->primaryTexCoords.push_back({ {
                        static_cast<float>(x), static_cast<float>(z)
                    } });
                }
            }

            // 隣接頂点を二つの三角形で接続
            for (uint32_t z = 0; z < divisions; ++z)
            {
                for (uint32_t x = 0; x < divisions; ++x)
                {
                    const uint32_t topLeft = z * verticesPerSide + x;
                    const uint32_t bottomLeft = topLeft + verticesPerSide;
                    const uint32_t topRight = topLeft + 1;
                    const uint32_t bottomRight = bottomLeft + 1;
                    mesh->indices.insert(mesh->indices.end(), {
                        topLeft, bottomLeft, topRight,
                        topRight, bottomLeft, bottomRight
                    });
                }
            }

            return mesh;
        }

        // XY 平面上で -Z を向く一辺 1 の四角形 Mesh を作る
        std::unique_ptr<Mesh> CreateQuadMesh()
        {
            auto mesh = std::make_unique<Mesh>();
            mesh->positions = {
                { { -0.5f, 0.5f, 0.0f } }, { { 0.5f, 0.5f, 0.0f } },
                { { -0.5f, -0.5f, 0.0f } }, { { 0.5f, -0.5f, 0.0f } }
            };
            mesh->normalTangents.resize(4, {
                { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }
            });
            mesh->primaryTexCoords = {
                { { 0.0f, 0.0f } }, { { 1.0f, 0.0f } },
                { { 0.0f, 1.0f } }, { { 1.0f, 1.0f } }
            };
            mesh->indices = { 0, 1, 2, 2, 1, 3 };
            return mesh;
        }

        // 半径 1 の UV 球 Mesh を作る
        std::unique_ptr<Mesh> CreateSphereMesh()
        {
            auto mesh = std::make_unique<Mesh>();
            constexpr uint32_t longitudeSegments = 16;
            constexpr uint32_t latitudeSegments = 8;
            constexpr float pi = std::numbers::pi_v<float>;

            // 緯度・経度から位置、法線、接線、UV を作成
            for (uint32_t latitude = 0; latitude <= latitudeSegments; ++latitude)
            {
                const float v = static_cast<float>(latitude) / latitudeSegments;
                const float angle = -pi * 0.5f + pi * v;
                const float ringRadius = std::cos(angle);
                const float y = std::sin(angle);

                for (uint32_t longitude = 0; longitude <= longitudeSegments; ++longitude)
                {
                    const float u = static_cast<float>(longitude) / longitudeSegments;
                    const float theta = 2.0f * pi * u;
                    const std::array<float, 3> normal = {
                        ringRadius * std::cos(theta), y, ringRadius * std::sin(theta)
                    };
                    mesh->positions.push_back({ normal });
                    mesh->normalTangents.push_back({
                        normal, { -std::sin(theta), 0.0f, std::cos(theta), 1.0f }
                    });
                    mesh->primaryTexCoords.push_back({ { u, 1.0f - v } });
                }
            }

            const uint32_t verticesPerRing = longitudeSegments + 1;
            // 隣り合う緯度・経度の頂点を三角形で接続
            for (uint32_t latitude = 0; latitude < latitudeSegments; ++latitude)
            {
                for (uint32_t longitude = 0; longitude < longitudeSegments; ++longitude)
                {
                    const uint32_t lowerLeft = latitude * verticesPerRing + longitude;
                    const uint32_t upperLeft = lowerLeft + verticesPerRing;
                    const uint32_t lowerRight = lowerLeft + 1;
                    const uint32_t upperRight = upperLeft + 1;
                    mesh->indices.insert(mesh->indices.end(), {
                        lowerLeft, upperLeft, lowerRight,
                        lowerRight, upperLeft, upperRight
                    });
                }
            }

            return mesh;
        }

        constexpr std::array<char, 4> MESH_MAGIC{ 'H', 'M', 'S', 'H' };    // .mesh 先頭の識別子
        constexpr uint32_t MESH_VERSION = 1;                                // 読み込みはこの版だけを受け付ける

        static_assert(std::endian::native == std::endian::little);                  // リトルエンディアンで扱う
        static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4); // floatは IEEE 754 binary32

        // メモリ上の構造体サイズとディスク上のストリームサイズが一致することを確認する
        static_assert(
            sizeof(PositionVertex) == 12 &&
            sizeof(NormalTangentVertex) == 28 &&
            sizeof(PrimaryTexCoordVertex) == 8 &&
            sizeof(ColorVertex) == 16 &&
            sizeof(SubMesh) == 12);

        // 配列の領域へバイト列をそのまま読み込む。空の配列は成功扱い
        template<class T>
        bool ReadBytes(std::istream& stream, std::span<T> values)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            return values.empty() || static_cast<bool>(
                stream.read(reinterpret_cast<char*>(values.data()), values.size_bytes()));
        }

        // 配列のメモリ表現をそのままバイト列として書き出す
        template<class T>
        void WriteBytes(std::ostream& stream, std::span<const T> values)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            if (!values.empty())
                stream.write(reinterpret_cast<const char*>(values.data()), values.size_bytes());
        }

        // WinFileSystem::WriteFile から呼ばれ、context の Mesh を .mesh 形式で書き出す
        bool WriteMesh(std::ostream& file, const void* context)
        {
            const auto& mesh = *static_cast<const Mesh*>(context);

            // 固定ヘッダーに続けて各配列の実データを出力する
            const std::array<uint32_t, 7> header{ MESH_VERSION, static_cast<uint32_t>(mesh.positions.size()),
                static_cast<uint32_t>(mesh.normalTangents.size()), static_cast<uint32_t>(mesh.primaryTexCoords.size()),
                static_cast<uint32_t>(mesh.colors.size()), static_cast<uint32_t>(mesh.indices.size()),
                static_cast<uint32_t>(mesh.subMeshes.size()) };
            WriteBytes(file, std::span<const char>(MESH_MAGIC));
            WriteBytes(file, std::span<const uint32_t>(header));
            WriteBytes(file, std::span<const PositionVertex>(mesh.positions));
            WriteBytes(file, std::span<const NormalTangentVertex>(mesh.normalTangents));
            WriteBytes(file, std::span<const PrimaryTexCoordVertex>(mesh.primaryTexCoords));
            WriteBytes(file, std::span<const ColorVertex>(mesh.colors));
            WriteBytes(file, std::span<const uint32_t>(mesh.indices));
            WriteBytes(file, std::span<const SubMesh>(mesh.subMeshes));
            return static_cast<bool>(file);
        }
    }

    std::unique_ptr<Mesh> Serializer<Mesh>::Read(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file)
            return {};

        // ファイル長と各Streamの上限を確認してから配列を確保する
        const auto size = file.tellg();
        file.seekg(0);
        std::array<char, 4> magic{};
        std::array<uint32_t, 7> header{};
        if (!ReadBytes(file, std::span<char>(magic)) || !ReadBytes(file, std::span<uint32_t>(header)) ||
            magic != MESH_MAGIC || header[0] != MESH_VERSION)
            return {};

        const auto [version, positions, normals, texCoords, colors, indices, subMeshes] = header;
        constexpr std::array<uint64_t, 6> strides{ sizeof(PositionVertex), sizeof(NormalTangentVertex),
            sizeof(PrimaryTexCoordVertex), sizeof(ColorVertex), sizeof(uint32_t), sizeof(SubMesh) };
        uint64_t expectedSize = MESH_MAGIC.size() + sizeof(header);
        for (size_t i = 0; i < strides.size(); ++i)
        {
            const auto bytes = header[i + 1] * strides[i];
            if (bytes > UINT32_MAX)
                return {};
            expectedSize += bytes;
        }
        if (size != static_cast<std::streamoff>(expectedSize) || positions == 0 || indices == 0 ||
            (normals != 0 && normals != positions) || (texCoords != 0 && texCoords != positions) ||
            (colors != 0 && colors != positions))
            return {};

        auto mesh = std::make_unique<Mesh>();
        auto readStream = [&file]<class T>(std::vector<T>& values, uint32_t count)
        {
            values.resize(count);
            return ReadBytes(file, std::span<T>(values));
        };
        // ディスク上の順序はWriterと共通。実行時のHandleやGPU資源はここで復元しない
        if (!readStream(mesh->positions, positions) || !readStream(mesh->normalTangents, normals) ||
            !readStream(mesh->primaryTexCoords, texCoords) || !readStream(mesh->colors, colors) ||
            !readStream(mesh->indices, indices) || !readStream(mesh->subMeshes, subMeshes) || !mesh->IsValid())
            return {};

        mesh->name = PathToUtf8(path.stem());
        return mesh;
    }

    bool Serializer<Mesh>::Write(const Mesh& mesh, const std::filesystem::path& path)
    {
        // IsValid が見ない SubMesh 配列のサイズも、Reader の上限に合わせて確認する
        if (!mesh.IsValid() || mesh.subMeshes.size() > UINT32_MAX / sizeof(SubMesh))
            return false;

        return WinFileSystem::WriteFile(path, false, WriteMesh, &mesh);
    }

    std::span<const BuiltinMesh> GetBuiltinMeshes()
    {
        // SceneやPrefabが保持する永続IDなので、形状を修正しても変更しない
        static const std::array definitions{
            BuiltinMesh{ "Cube", AssetMetadata::ParseGuid("e9bba8da-8941-4ec8-9b7a-90ff8eee3708"), &CreateCubeMesh },
            BuiltinMesh{ "Plane", AssetMetadata::ParseGuid("52454a7c-e91c-44c5-87b9-54f088acd1af"), &CreatePlaneMesh },
            BuiltinMesh{ "Quad", AssetMetadata::ParseGuid("90dabd42-8892-454e-8ba3-8f69759f873e"), &CreateQuadMesh },
            BuiltinMesh{ "Sphere", AssetMetadata::ParseGuid("d1e730d4-44f4-4897-bca2-8901c97c2684"), &CreateSphereMesh }
        };
        return definitions;
    }

    std::unique_ptr<Mesh> AssetTraits<Mesh>::Load(const AssetSource& source)
    {
        // 組み込み Mesh は物理ファイルを持たない仮想項目のため、表の生成関数で形状を作る
        std::unique_ptr<Mesh> mesh;
        const auto builtin = GetBuiltinMeshes();
        if (const auto found = std::ranges::find(builtin, source.info.guid, &BuiltinMesh::guid); found != builtin.end())
            mesh = found->create();
        else
            mesh = Serializer<Mesh>::Read(PathFromUtf8(source.path));

        // ファイル由来と組み込みのどちらも、登録前に同じ検証を通す
        if (!mesh || !mesh->IsValid())
        {
            Logger::Error("Could not load Mesh: " + source.info.path);
            return nullptr;
        }
        return mesh;
    }

    void AssetTraits<Mesh>::OnRegistered(AssetHandle<Mesh> handle, Mesh& mesh)
    {
        // 転送の予約前に境界を確定する。GPU 転送だけの失敗では CPU Asset と Handle を残す
        mesh.ComputeBounds();
        if (!GraphicsSystem::UploadMesh(handle, mesh))
            Logger::Error("Mesh was cached on CPU but GPU upload failed");
    }
}
