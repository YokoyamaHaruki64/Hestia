/*=============================================================================

 File   : AssetSystem.cpp
 Desc   : AssetSystem の初期化・名前解決・所有管理を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"
#include "Utility/Include/RapidYamlIO.h"
#include "Asset/AssetSystem.h"

#include "Asset/AssetMetadata.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"
#include "Serialize/Serializer.h"
#include "Serialize/YamlFile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <type_traits>
#include <utility>

namespace Hestia
{
    namespace
    {
        // 自動命名の基にできる Windows のファイル名か確認する
        bool CanUseFileName(std::string_view name)
        {
            if (name.empty() || name.back() == ' ' || name.back() == '.' ||
                name.find_first_of("<>:\"/\\|?*") != std::string_view::npos ||
                std::ranges::any_of(name, [](unsigned char letter) { return letter < 32; }))
                return false;

            // 拡張子を付けてもWindowsのデバイス名として解釈される名前を避ける
            const auto base = ToLowerAscii(name.substr(0, name.find('.')));
            if (base == "con" || base == "prn" || base == "aux" || base == "nul")
                return false;
            return base.size() != 4 || (!base.starts_with("com") && !base.starts_with("lpt")) ||
                base.back() < '1' || base.back() > '9';
        }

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

        // 組み込み Mesh の予約名、永続参照、生成関数の対応
        struct PrimitiveMeshDefinition
        {
            std::string_view name;      // 小文字の予約名。手動登録には使えない
            AssetGuid ref;
            std::unique_ptr<Mesh> (*create)();
        };

        // 組み込み Mesh の定義一覧を返す
        const auto& GetPrimitiveMeshes()
        {
            // SceneやPrefabが保持する永続IDなので、形状を修正しても変更しない
            static const std::array definitions{
                PrimitiveMeshDefinition{ "cube", AssetMetadata::ParseGuid("e9bba8da-8941-4ec8-9b7a-90ff8eee3708"), &CreateCubeMesh },
                PrimitiveMeshDefinition{ "plane", AssetMetadata::ParseGuid("52454a7c-e91c-44c5-87b9-54f088acd1af"), &CreatePlaneMesh },
                PrimitiveMeshDefinition{ "quad", AssetMetadata::ParseGuid("90dabd42-8892-454e-8ba3-8f69759f873e"), &CreateQuadMesh },
                PrimitiveMeshDefinition{ "sphere", AssetMetadata::ParseGuid("d1e730d4-44f4-4897-bca2-8901c97c2684"), &CreateSphereMesh }
            };
            return definitions;
        }

        // 大小文字を区別せず予約名から組み込み Mesh を探す
        const PrimitiveMeshDefinition* FindPrimitiveMesh(std::string_view name)
        {
            const auto& definitions = GetPrimitiveMeshes();
            const auto found = std::ranges::find(definitions, ToLowerAscii(name), &PrimitiveMeshDefinition::name);
            return found != definitions.end() ? &*found : nullptr;
        }

        // 永続参照から組み込み Mesh を探す
        const PrimitiveMeshDefinition* FindPrimitiveMesh(const AssetGuid& ref)
        {
            const auto& definitions = GetPrimitiveMeshes();
            const auto found = std::ranges::find(definitions, ref, &PrimitiveMeshDefinition::ref);
            return found != definitions.end() ? &*found : nullptr;
        }
    }

    AssetSystem* AssetSystem::s_instance = nullptr;

    AssetSystem::~AssetSystem()
    {
        Finalize();
    }

    bool AssetSystem::Initialize(GraphicsSystem* graphics, const std::filesystem::path& assetsRoot,
        const std::filesystem::path& builtinRoot)
    {
        if (graphics == nullptr || s_instance != nullptr)
            return false;

        // 指定されたアセットディレクトリを索引化してから Loader を準備する
        AssetDB assetDB;
        if (!assetDB.Initialize(assetsRoot, builtinRoot))
            return false;

        // Loader を初期化
        if (!GetLoader<Texture>().Initialize(graphics))
            return false;

        m_assetDB = std::move(assetDB);
        m_graphics = graphics;
        s_instance = this;
        return true;
    }

    void AssetSystem::Finalize()
    {
        if (s_instance != this)
            return;

        // レンダースレッドが借用中の CPU Asset を破棄前に消化させる
        if (m_graphics != nullptr)
            m_graphics->Flush(false);

        // 借用元の Material を先に破棄して Shader の逆索引を解除
        GetStorage<Material>() = {};

        // CPU Asset と検索情報を解放
        m_storages = {};
        m_assetDB = {};
        m_loaders = {};
        m_graphics = nullptr;
        s_instance = nullptr;
    }

    template<class T>
    AssetHandle<T> AssetSystem::Load(std::string_view path)
    {
        auto* system = s_instance;
        if (system == nullptr)
            return {};

        // 手動登録は名前で引き、組み込みMeshの予約名は永続参照に変換する
        auto& storage = system->GetStorage<T>();
        if (const auto cached = storage.Find(path); cached.IsValid())
            return cached;

        if constexpr (std::is_same_v<T, Mesh>)
        {
            if (const auto* primitive = FindPrimitiveMesh(path))
                return system->LoadReference<Mesh>(primitive->ref, nullptr);
        }

        // それ以外は AssetDB の相対パス索引からファイル Asset を引く
        const auto* info = system->m_assetDB.FindByPath(path);
        if (info == nullptr)
        {
            Logger::Error("Asset path is not registered: " + std::string(path));
            return {};
        }

        return system->LoadReference<T>(info->guid, info);
    }

    template<class T>
    AssetHandle<T> AssetSystem::Load(const AssetGuid& ref)
    {
        auto* system = s_instance;
        return system != nullptr ? system->LoadReference<T>(ref, nullptr) : AssetHandle<T>{};
    }

    template<class T>
    AssetHandle<T> AssetSystem::LoadReference(const AssetGuid& ref, const AssetInfo* info)
    {
        auto& storage = GetStorage<T>();
        if (const auto cached = storage.Find(ref); cached.IsValid())
            return cached;

        // 組み込みMeshも同じ永続参照の索引を使い、初回のみ生成と登録を行う
        if constexpr (std::is_same_v<T, Mesh>)
        {
            if (const auto* primitive = FindPrimitiveMesh(ref))
            {
                auto mesh = primitive->create();
                if (!mesh->IsValid())
                {
                    Logger::Error("Built-in Mesh contains invalid CPU data: " + std::string(primitive->name));
                    return {};
                }
                return RegisterFromLoader(ref, std::move(mesh));
            }
        }

        // パスとGUIDの入口を同じ型検証と個別ファイルのロードへ揃える
        if (info == nullptr)
            info = m_assetDB.FindByGuid(ref);
        if (info == nullptr)
        {
            Logger::Error("Asset GUID is not registered: " + AssetMetadata::FormatGuid(ref));
            return {};
        }

        if (info->type != AssetTypeOf<T>())
        {
            Logger::Error("Asset type does not match the request: " + info->path);
            return {};
        }

        if constexpr (std::is_same_v<T, Prefab>)
            return GetLoader<T>().Load(*info, m_assetDB);
        else if constexpr (std::is_same_v<T, Mesh>)
            return GetLoader<T>().Load(ref, PathFromUtf8(m_assetDB.SourcePath(*info)));
        else if constexpr (std::is_same_v<T, MaterialShader>)
            return GetLoader<T>().Load(ref, m_assetDB.SourcePath(*info), m_assetDB.GetBuiltinRoot());
        else
            return GetLoader<T>().Load(ref, m_assetDB.SourcePath(*info));
    }

    std::optional<std::string> AssetSystem::ResolveSavePath(std::string_view path, std::string_view extension,
        std::string_view name, std::string_view defaultName)
    {
        if (!path.empty())
        {
            // 明示パスは型とAssetルートを照合し、登録済みなら索引のパス表記に揃える
            const auto normalized = PathFromUtf8(path).lexically_normal();
            const auto relative = PathToUtf8(normalized);
            if (ToLowerAscii(PathToUtf8(normalized.extension())) != extension ||
                m_assetDB.SourcePath(relative).empty())
            {
                Logger::Error("Invalid Asset save path: " + std::string(path));
                return std::nullopt;
            }

            const auto* info = m_assetDB.FindByPath(relative);
            if (info != nullptr && info->builtin)
            {
                Logger::Error("Cannot save over SDK Asset: " + relative);
                return std::nullopt;
            }
            return info != nullptr ? info->path : relative;
        }

        // ファイル、.meta、索引のいずれかに残る名前は新規保存に使わない
        const auto stem = CanUseFileName(name) ? name : defaultName;
        for (size_t suffix = 0; ; ++suffix)
        {
            const auto candidate = suffix == 0
                ? std::format("{}{}", stem, extension)
                : std::format("{}_{}{}", stem, suffix, extension);
            if (m_assetDB.FindByPath(candidate))
                continue;

            const auto output = m_assetDB.SourcePath(candidate);
            const auto metadata = AssetMetadata::MetadataPath(output);
            std::error_code error;
            const bool exists = std::filesystem::exists(output, error);
            const bool hasMetadata = !error && std::filesystem::exists(metadata, error);
            if (error)
            {
                Logger::Error("Could not choose an Asset save path '" + candidate + "': " + error.message());
                return std::nullopt;
            }
            if (!exists && !hasMetadata)
                return candidate;
        }
    }

    template<class T, class... Args>
    std::optional<std::string> AssetSystem::SaveFile(const std::string& path, bool replaceExisting, Args&&... args)
    {
        const auto output = m_assetDB.SourcePath(path);
        const auto metadata = AssetMetadata::MetadataPath(output);
        std::error_code status;
        const bool hasMetadata = std::filesystem::exists(metadata, status);
        if (status || (!replaceExisting && hasMetadata))
        {
            // 新しいAssetに別ファイルの永続IDを引き継がせない
            Logger::Error("Could not save Asset '" + path + "': destination metadata is unavailable or in use");
            return std::nullopt;
        }

        // Serializerで型ごとの検証を済ませてからファイルを反映する
        const auto tree = Serializer<T>::Serialize(std::forward<Args>(args)...);
        if (!tree)
        {
            Logger::Error("Could not serialize Asset '" + path + "'");
            return std::nullopt;
        }
        // 新規保存のGUIDは本体を書き換える前に確定する
        std::string error;
        AssetInfo info;
        if (hasMetadata)
        {
            if (!AssetMetadata::Read(output, info, error))
            {
                Logger::Error(error);
                return std::nullopt;
            }
        }
        else
        {
            constexpr auto type = std::is_same_v<T, std::span<const SerializedEntity>>
                ? AssetType::Scene : AssetTypeOf<T>();
            info = { AssetMetadata::GenerateGuid(), type, path };
            if (!AssetMetadata::Write(output, info, error))
            {
                Logger::Error("Could not prepare metadata for '" + path + "': " + error);
                return std::nullopt;
            }
        }

        // 初回保存に失敗した場合は、この操作で発行した .meta も片付ける
        if (!WinFileSystem::WriteFile(output, replaceExisting, WriteYaml, &*tree))
        {
            if (!hasMetadata)
                std::filesystem::remove(metadata, status);
            Logger::Error("Could not save Asset: " + path);
            return std::nullopt;
        }

        // 本体と .meta が揃った後に索引へ登録する
        if (!m_assetDB.RegisterFile(path))
        {
            Logger::Error("Asset file was written but could not be registered: " + path);
            return std::nullopt;
        }
        return path;
    }

    std::optional<std::string> AssetSystem::Save(const AssetGuid& guid)
    {
        if (!s_instance)
            return std::nullopt;

        // 編集済みのストレージだけを使い、書き出しのためにディスクから再ロードしない
        const auto* info = s_instance->m_assetDB.FindByGuid(guid);
        if (!info || info->builtin || info->type != AssetType::Material)
        {
            Logger::Error("Asset does not support saving by GUID: " + AssetMetadata::FormatGuid(guid));
            return std::nullopt;
        }
        const auto handle = s_instance->GetStorage<Material>().Find(guid);
        if (!handle.IsValid())
        {
            Logger::Error("Cannot save an unloaded Material: " + info->path);
            return std::nullopt;
        }
        return Save(handle);
    }

    std::optional<std::string> AssetSystem::Save(AssetHandle<Material> handle, std::string_view path)
    {
        auto* system = s_instance;
        const auto* material = Get(handle);
        if (!material)
        {
            Logger::Error("Could not save Material: invalid handle");
            return std::nullopt;
        }

        // 元のMaterialを保存する場合は既存のGUIDを引き継ぐ
        const auto ref = GetReference(handle);
        const auto* source = system->m_assetDB.FindByGuid(ref);
        const bool hasSource = source && source->type == AssetType::Material;
        if (path.empty() && hasSource)
            path = source->path;

        const auto name = path.empty() ? system->GetStorage<Material>().GetRegisteredName(handle) : std::string_view{};
        const auto target = system->ResolveSavePath(path, ".material", name, "NewMaterial");
        if (!target)
            return std::nullopt;

        // 上書きは自身の元ファイルだけに限り、別 Asset の GUID を奪わない
        const auto* existing = system->m_assetDB.FindByPath(*target);
        const bool overwriteSource = hasSource && existing == source;
        if (existing && !overwriteSource)
        {
            Logger::Error("A different Asset already owns the Material save path: " + *target);
            return std::nullopt;
        }
        return system->SaveFile<Material>(*target, overwriteSource, *material);
    }

    std::optional<std::string> AssetSystem::Save(std::span<const SerializedEntity> roots, std::string_view path,
        const SceneSettings& settings)
    {
        auto* system = s_instance;
        if (!system)
        {
            Logger::Error("Could not save Scene: AssetSystem is unavailable");
            return std::nullopt;
        }

        const auto target = system->ResolveSavePath(path, ".scene", {}, "NewScene");
        return target ?
            system->SaveFile<std::span<const SerializedEntity>>(*target, !path.empty(), roots, settings) : std::nullopt;
    }

    std::optional<std::string> AssetSystem::Save(const SerializedEntity& root, std::string_view prefabName,
        std::string_view path)
    {
        auto* system = s_instance;
        if (!system)
        {
            Logger::Error("Could not save Prefab: AssetSystem is unavailable");
            return std::nullopt;
        }

        const auto target = system->ResolveSavePath(path, ".prefab", prefabName, "NewPrefab");
        return target ? system->SaveFile<Prefab>(*target, !path.empty(), root, prefabName) : std::nullopt;
    }

    template<class T>
    T* AssetSystem::Get(AssetHandle<T> handle)
    {
        return s_instance != nullptr ? s_instance->GetStorage<T>().Get(handle) : nullptr;
    }

    template<class T>
    AssetGuid AssetSystem::GetReference(AssetHandle<T> handle)
    {
        return s_instance != nullptr ? s_instance->GetStorage<T>().GetReference(handle) : AssetGuid{};
    }

    template<class T>
    AssetHandle<T> AssetSystem::Register(std::string_view name, T* asset)
    {
        // 失敗時も受け取った Asset を破棄するため、最初に所有権を受け取る
        std::unique_ptr<T> owner(asset);
        if (FindPrimitiveMesh(name))
        {
            Logger::Error("Primitive mesh name is reserved");
            return {};
        }

        return s_instance != nullptr ? s_instance->RegisterNamed<T>(name, std::move(owner)) : AssetHandle<T>{};
    }

    template<class T>
    AssetHandle<T> AssetSystem::RegisterNamed(std::string_view name, std::unique_ptr<T> asset)
    {
        if (name.empty() || !asset)
        {
            Logger::Error("Asset registration requires a non-empty name and Asset");
            return {};
        }

        // 型ごとの登録条件を検証する。Texture は GPU 用の画素を持たないため手動登録できない
        if constexpr (std::is_same_v<T, Texture>)
        {
            Logger::Error("Texture registration requires decoded loader pixels");
            return {};
        }
        else if constexpr (std::is_same_v<T, Mesh>)
        {
            if (!asset->IsValid())
            {
                Logger::Error("Mesh registration rejected invalid CPU data");
                return {};
            }
        }
        else if constexpr (std::is_same_v<T, Material>)
        {
            if (asset->GetShader() == nullptr)
            {
                Logger::Error("Material registration requires a shader");
                return {};
            }
        }

        // 名前登録の衝突を型別Cacheとファイルの相対パスに対して確認する
        const bool alreadyCached = std::apply([name](const auto&... storage)
        {
            return (storage.Contains(name) || ...);
        }, m_storages);
        if (alreadyCached || m_assetDB.FindByPath(name) != nullptr)
        {
            Logger::Error("Asset name already exists");
            return {};
        }

        // 所有権を Storage へ移す前に、後処理用の参照を控える
        auto& storage = GetStorage<T>();
        T& registered = *asset;
        const auto handle = storage.Register(name, std::move(asset));
        if (!handle.IsValid())
        {
            Logger::Error("Asset storage rejected registration");
            return {};
        }

        // Mesh は GPU へ Upload し、Material は描画側へ定数の再転送を要求する
        if constexpr (std::is_same_v<T, Mesh>)
            OnRegistered(handle, registered);
        else if constexpr (std::is_same_v<T, Material>)
            registered.MarkDirty();
        return handle;
    }

    template<class T>
    AssetHandle<T> AssetSystem::RegisterFromLoader(const AssetGuid& ref, std::unique_ptr<T> asset)
    {
        // 生成・検証済みのCPU Assetを永続参照で登録する
        T& registered = *asset;
        const auto handle = s_instance->GetStorage<T>().Register(ref, std::move(asset));
        if constexpr (std::is_same_v<T, Mesh>)
        {
            if (handle.IsValid())
                s_instance->OnRegistered(handle, registered);
        }
        else if constexpr (std::is_same_v<T, Material>)
        {
            if (handle.IsValid())
                registered.MarkDirty();
        }
        return handle;
    }

    template<class T>
    AssetLoader<T>& AssetSystem::GetLoader()
    {
        return std::get<AssetLoader<T>>(m_loaders);
    }

    template<class T>
    AssetStorage<T>& AssetSystem::GetStorage()
    {
        return std::get<AssetStorage<T>>(m_storages);
    }

    void AssetSystem::OnRegistered(AssetHandle<Mesh> handle, Mesh& mesh)
    {
        // Loader と実行時登録の合流点で、アップロードの予約前に確定する
        mesh.ComputeBounds();
        if (m_graphics == nullptr || !m_graphics->UploadMesh(handle, mesh))
            Logger::Error("Mesh was cached on CPU but GPU upload failed");
    }

    // .cppで定義したAsset APIを各型で使用できるようにする
    template AssetHandle<Mesh> AssetSystem::Load<Mesh>(std::string_view);
    template AssetHandle<Texture> AssetSystem::Load<Texture>(std::string_view);
    template AssetHandle<MaterialShader> AssetSystem::Load<MaterialShader>(std::string_view);
    template AssetHandle<Material> AssetSystem::Load<Material>(std::string_view);
    template AssetHandle<Prefab> AssetSystem::Load<Prefab>(std::string_view);

    template AssetHandle<Mesh> AssetSystem::Load<Mesh>(const AssetGuid&);
    template AssetHandle<Texture> AssetSystem::Load<Texture>(const AssetGuid&);
    template AssetHandle<MaterialShader> AssetSystem::Load<MaterialShader>(const AssetGuid&);
    template AssetHandle<Material> AssetSystem::Load<Material>(const AssetGuid&);
    template AssetHandle<Prefab> AssetSystem::Load<Prefab>(const AssetGuid&);

    template Mesh* AssetSystem::Get<Mesh>(AssetHandle<Mesh>);
    template Texture* AssetSystem::Get<Texture>(AssetHandle<Texture>);
    template MaterialShader* AssetSystem::Get<MaterialShader>(AssetHandle<MaterialShader>);
    template Material* AssetSystem::Get<Material>(AssetHandle<Material>);
    template Prefab* AssetSystem::Get<Prefab>(AssetHandle<Prefab>);

    template AssetGuid AssetSystem::GetReference<Mesh>(AssetHandle<Mesh>);
    template AssetGuid AssetSystem::GetReference<Texture>(AssetHandle<Texture>);
    template AssetGuid AssetSystem::GetReference<MaterialShader>(AssetHandle<MaterialShader>);
    template AssetGuid AssetSystem::GetReference<Material>(AssetHandle<Material>);
    template AssetGuid AssetSystem::GetReference<Prefab>(AssetHandle<Prefab>);

    template AssetHandle<Mesh> AssetSystem::Register<Mesh>(std::string_view, Mesh*);
    template AssetHandle<Texture> AssetSystem::Register<Texture>(std::string_view, Texture*);
    template AssetHandle<MaterialShader> AssetSystem::Register<MaterialShader>(std::string_view, MaterialShader*);
    template AssetHandle<Material> AssetSystem::Register<Material>(std::string_view, Material*);

    template AssetHandle<Mesh> AssetSystem::RegisterFromLoader(const AssetGuid&, std::unique_ptr<Mesh>);
    template AssetHandle<Texture> AssetSystem::RegisterFromLoader(const AssetGuid&, std::unique_ptr<Texture>);
    template AssetHandle<MaterialShader> AssetSystem::RegisterFromLoader(
        const AssetGuid&, std::unique_ptr<MaterialShader>);
    template AssetHandle<Material> AssetSystem::RegisterFromLoader(const AssetGuid&, std::unique_ptr<Material>);
    template AssetHandle<Prefab> AssetSystem::RegisterFromLoader(const AssetGuid&, std::unique_ptr<Prefab>);
}
