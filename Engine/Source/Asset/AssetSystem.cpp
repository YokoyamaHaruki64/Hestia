/*=============================================================================

 File   : AssetSystem.cpp
 Desc   : AssetSystem の初期化・参照の解決・所有管理を定義する。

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
#include "Asset/AssetTraits.h"
#include "Asset/LightingShader.h"
#include "Asset/ScreenEffect.h"
#include "Log/Logger.h"
#include "Serialize/Serializer.h"
#include "Serialize/YamlFile.h"

#include <algorithm>
#include <format>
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
    }

    AssetSystem* AssetSystem::s_instance = nullptr;

    AssetSystem::~AssetSystem()
    {
        Finalize();
    }

    void AssetSystem::Initialize(const std::filesystem::path& assetsRoot, const std::filesystem::path& builtinRoot)
    {
        assert(s_instance == nullptr);

        // 指定されたアセットディレクトリと組み込み Mesh を索引化する
        m_assetDB.Initialize(assetsRoot, builtinRoot);
        m_storages.emplace();
        s_instance = this;
    }

    void AssetSystem::Finalize()
    {
        if (s_instance != this)
            return;

        // Storage は型の一覧の逆順に破棄する（Material が Shader の逆索引を解除してから Shader を破棄する）
        // レンダースレッドの借用は、Engine が Graphics を先に終了させることで解けている
        m_storages.reset();
        m_assetDB = {};
        s_instance = nullptr;
    }

    template<class T>
    AssetHandle<T> AssetSystem::Load(std::string_view path)
    {
        assert(s_instance);

        // ファイルも組み込み Mesh の名前も、AssetDB の相対パスの索引で引く
        const auto* info = s_instance->m_assetDB.FindByPath(path);
        if (info == nullptr)
        {
            Logger::Error("Asset path is not registered: " + std::string(path));
            return {};
        }
        return s_instance->LoadEntry<T>(*info);
    }

    template<class T>
    AssetHandle<T> AssetSystem::Load(const AssetGuid& ref)
    {
        assert(s_instance);

        const auto* info = s_instance->m_assetDB.FindByGuid(ref);
        if (info == nullptr)
        {
            Logger::Error("Asset GUID is not registered: " + AssetMetadata::FormatGuid(ref));
            return {};
        }
        return s_instance->LoadEntry<T>(*info);
    }

    template<class T>
    AssetHandle<T> AssetSystem::LoadEntry(const AssetInfo& info)
    {
        // パスとGUIDの入口を、同じ型の照合とキャッシュの確認へ揃える
        if (info.type != AssetTypeOf<T>())
        {
            Logger::Error("Asset type does not match the request: " + info.path);
            return {};
        }
        auto& storage = GetStorage<T>();
        if (const auto cached = storage.Find(info.guid); cached.IsValid())
            return cached;

        // 型ごとの読み込みは登録をしない。作られた CPU Asset をここで登録する
        auto asset = AssetTraits<T>::Load({ info, m_assetDB.SourcePath(info), m_assetDB.GetBuiltinRoot() });
        if (!asset)
            return {};
        T& registered = *asset;
        const auto handle = storage.Register(info.guid, std::move(asset));

        // GPU 転送の依頼や dirty の登録など、登録後の処理を持つ型だけ呼ぶ
        if constexpr (requires { AssetTraits<T>::OnRegistered(handle, registered); })
            AssetTraits<T>::OnRegistered(handle, registered);
        return handle;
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
        assert(s_instance);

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

        const auto target = system->ResolveSavePath(path, ".material", {}, "NewMaterial");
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

    std::optional<std::string> AssetSystem::Save(std::span<const SerializedEntity> roots, std::string_view path)
    {
        auto* system = s_instance;
        if (!system)
        {
            Logger::Error("Could not save Scene: AssetSystem is unavailable");
            return std::nullopt;
        }

        const auto target = system->ResolveSavePath(path, ".scene", {}, "NewScene");
        return target ?
            system->SaveFile<std::span<const SerializedEntity>>(*target, !path.empty(), roots) : std::nullopt;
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
        assert(s_instance);
        return s_instance->GetStorage<T>().Get(handle);
    }

    template<class T>
    AssetGuid AssetSystem::GetReference(AssetHandle<T> handle)
    {
        assert(s_instance);
        return s_instance->GetStorage<T>().GetReference(handle);
    }

    // .cppで定義したAsset APIを各型で使用できるようにする。型を足すときはここに 1 行足す
#define HESTIA_INSTANTIATE_ASSET(T) \
    template AssetHandle<T> AssetSystem::Load<T>(std::string_view); \
    template AssetHandle<T> AssetSystem::Load<T>(const AssetGuid&); \
    template T* AssetSystem::Get<T>(AssetHandle<T>); \
    template AssetGuid AssetSystem::GetReference<T>(AssetHandle<T>);

    HESTIA_INSTANTIATE_ASSET(Texture)
    HESTIA_INSTANTIATE_ASSET(MaterialShader)
    HESTIA_INSTANTIATE_ASSET(ScreenEffect)
    HESTIA_INSTANTIATE_ASSET(LightingShader)
    HESTIA_INSTANTIATE_ASSET(Material)
    HESTIA_INSTANTIATE_ASSET(Mesh)
    HESTIA_INSTANTIATE_ASSET(Prefab)

#undef HESTIA_INSTANTIATE_ASSET
}
