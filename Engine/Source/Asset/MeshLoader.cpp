/*=============================================================================

 File   : MeshLoader.cpp
 Desc   : Mesh Assetのバイナリ読み込みと書き出しを実装する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetLoader.h"

#include "Asset/AssetSystem.h"
#include "Log/Logger.h"
#include "Serialize/Serializer.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#include <array>
#include <bit>
#include <fstream>
#include <limits>
#include <type_traits>

namespace Hestia
{
    namespace
    {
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

    AssetHandle<Mesh> AssetLoader<Mesh>::Load(const AssetGuid& guid, const std::filesystem::path& path)
    {
        auto mesh = Serializer<Mesh>::Read(path);
        if (!mesh)
        {
            Logger::Error("Could not load Mesh: " + PathToUtf8(path));
            return {};
        }

        return AssetSystem::RegisterFromLoader(guid, std::move(mesh));
    }
}
