#include "pch.h"
#include "Asset/ModelImporter.h"

#include "Asset/AssetDB.h"
#include "Asset/AssetData.h"
#include "Log/Logger.h"
#include "Serialize/SerializeFields.h"
#include "Serialize/Serializer.h"
#include "Serialize/YamlFile.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"
#include "Utility/Include/RapidYamlIO.h"

#include <assimp/cimport.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <format>
#include <set>
#include <unordered_set>

namespace Hestia
{
    namespace
    {

        std::unique_ptr<Mesh> BuildMesh(const aiScene& scene, const aiNode& node,
            std::vector<uint32_t>& materialIndices, std::string_view& error)
        {
            const auto fail = [&error](std::string_view reason) -> std::unique_ptr<Mesh>
            {
                error = reason;
                return {};
            };

            // 全Meshのサイズと属性を先に集計し、Buffer上限内で必要なStreamだけを確保
            constexpr uint32_t unusedSlot = UINT32_MAX;
            std::vector<uint32_t> materialSlots(scene.mNumMaterials, unusedSlot);
            uint64_t vertexCount = 0;
            uint64_t indexCount = 0;

            bool hasNormalTangents = false;
            bool hasUVs = false;
            bool hasColors = false;
            for (unsigned int i = 0; i < node.mNumMeshes; ++i)
            {
                const aiMesh& source = *scene.mMeshes[node.mMeshes[i]];
                if (!source.HasPositions() || !source.HasFaces())
                    return fail("Mesh has no vertices or faces");
                if (source.mMaterialIndex >= materialSlots.size())
                    return fail("Mesh refers to an invalid material index");

                vertexCount += source.mNumVertices;
                indexCount += uint64_t{3} * source.mNumFaces;
                if (vertexCount > UINT32_MAX / sizeof(PositionVertex) ||
                    indexCount > UINT32_MAX / sizeof(uint32_t))
                    return fail("Mesh exceeds the GPU buffer size limit");

                materialSlots[source.mMaterialIndex] = 0;
                hasNormalTangents |= source.HasNormals() || source.HasTangentsAndBitangents();
                hasUVs |= source.HasTextureCoords(0);
                hasColors |= source.HasVertexColors(0);
            }
            if ((hasNormalTangents && vertexCount > UINT32_MAX / sizeof(NormalTangentVertex)) ||
                (hasUVs && vertexCount > UINT32_MAX / sizeof(PrimaryTexCoordVertex)) ||
                (hasColors && vertexCount > UINT32_MAX / sizeof(ColorVertex)))
                return fail("Mesh exceeds the GPU vertex stream size limit");

            for (uint32_t index = 0; index < materialSlots.size(); ++index)
            {
                auto& slot = materialSlots[index];
                if (slot != unusedSlot)
                {
                    slot = static_cast<uint32_t>(materialIndices.size());
                    materialIndices.push_back(index);
                }
            }

            auto mesh = std::make_unique<Mesh>();
            mesh->m_positions.reserve(static_cast<std::size_t>(vertexCount));
            if (hasNormalTangents)
                mesh->m_normalTangents.resize(static_cast<std::size_t>(vertexCount));
            if (hasUVs)
                mesh->m_primaryTexCoords.resize(static_cast<std::size_t>(vertexCount));
            if (hasColors)
                mesh->m_colors.resize(static_cast<std::size_t>(vertexCount), ColorVertex{{ 1.0f, 1.0f, 1.0f, 1.0f }});
            mesh->m_indices.reserve(static_cast<std::size_t>(indexCount));
            mesh->m_subMeshes.reserve(node.mNumMeshes);

            for (unsigned int i = 0; i < node.mNumMeshes; ++i)
            {
                const aiMesh& source = *scene.mMeshes[node.mMeshes[i]];
                const auto firstVertex = static_cast<uint32_t>(mesh->m_positions.size());
                const auto firstIndex = static_cast<uint32_t>(mesh->m_indices.size());

                // Mesh内の頂点番号を共有Index列へ移し、SubMeshに描画範囲を記録
                for (unsigned int faceIndex = 0; faceIndex < source.mNumFaces; ++faceIndex)
                {
                    const aiFace& face = source.mFaces[faceIndex];
                    if (face.mNumIndices != 3)
                        return fail("Only triangle faces are supported");
                    for (unsigned int corner = 0; corner < 3; ++corner)
                    {
                        const unsigned int index = face.mIndices[corner];
                        if (index >= source.mNumVertices)
                            return fail("Face refers to an invalid vertex index");
                        mesh->m_indices.push_back(firstVertex + index);
                    }
                }
                mesh->m_subMeshes.push_back({
                    firstIndex, static_cast<uint32_t>(mesh->m_indices.size()) - firstIndex,
                    materialSlots[source.mMaterialIndex]
                });

                // ファイルにある属性だけをコピーし、欠損頂点にはStreamの既定値を残す
                const bool hasNormals = source.HasNormals();
                const bool hasTangents = source.HasTangentsAndBitangents();
                const bool hasSourceUVs = source.HasTextureCoords(0);
                const bool hasSourceColors = source.HasVertexColors(0);
                for (unsigned int vertex = 0; vertex < source.mNumVertices; ++vertex)
                {
                    const auto dst = firstVertex + vertex;
                    const auto& position = source.mVertices[vertex];
                    mesh->m_positions.push_back({{ position.x, position.y, position.z }});
                    if (hasNormals)
                    {
                        const auto& normal = source.mNormals[vertex];
                        mesh->m_normalTangents[dst].m_normal = { normal.x, normal.y, normal.z };
                    }
                    if (hasTangents)
                    {
                        const auto& n = mesh->m_normalTangents[dst].m_normal;
                        const auto& t = source.mTangents[vertex];
                        const auto& b = source.mBitangents[vertex];
                        const float sign = ((aiVector3D(n[0], n[1], n[2]) ^ t) * b) < 0.0f ? -1.0f : 1.0f;
                        mesh->m_normalTangents[dst].m_tangent = { t.x, t.y, t.z, sign };
                    }
                    if (hasSourceUVs)
                    {
                        const auto& uv = source.mTextureCoords[0][vertex];
                        mesh->m_primaryTexCoords[dst].m_uv = { uv.x, uv.y };
                    }
                    if (hasSourceColors)
                    {
                        const auto& color = source.mColors[0][vertex];
                        mesh->m_colors[dst].m_color = { color.r, color.g, color.b, color.a };
                    }
                }
            }

            return mesh;
        }

        std::string FileStem(std::string name, std::string_view fallback)
        {
            std::ranges::replace_if(name, [](unsigned char c)
            {
                return c < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos;
            }, '_');
            while (!name.empty() && (name.back() == '.' || name.back() == ' '))
                name.pop_back();
            if (name.empty())
                return std::string(fallback);

            // Windowsの予約名は拡張子を付けても使用できない
            const auto base = ToLowerAscii(std::string_view(name).substr(0, name.find('.')));
            if (base == "con" || base == "prn" || base == "aux" || base == "nul" ||
                (base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) &&
                    base.back() >= '1' && base.back() <= '9'))
                name.insert(name.begin(), '_');
            return name;
        }

        using MaterialProperties = std::vector<std::pair<std::string_view, SerializedValue>>;

        MaterialProperties ReadMaterialProperties(const aiMaterial& source)
        {
            using SerializeDetail::ToSerializedValue;
            MaterialProperties properties;
            aiColor4D color;
            if (aiGetMaterialColor(&source, AI_MATKEY_BASE_COLOR, &color) == AI_SUCCESS ||
                aiGetMaterialColor(&source, AI_MATKEY_COLOR_DIFFUSE, &color) == AI_SUCCESS)
                properties.emplace_back("_BaseColor", ToSerializedValue(Color(color.r, color.g, color.b, color.a)));

            ai_real value;
            if (aiGetMaterialFloat(&source, AI_MATKEY_METALLIC_FACTOR, &value) == AI_SUCCESS)
                properties.emplace_back("_Metallic", ToSerializedValue(value));
            if (aiGetMaterialFloat(&source, AI_MATKEY_ROUGHNESS_FACTOR, &value) == AI_SUCCESS)
                properties.emplace_back("_Roughness", ToSerializedValue(value));
            return properties;
        }

        struct MeshOutput
        {
            AssetInfo m_info;
            std::unique_ptr<Mesh> m_mesh;
            std::vector<uint32_t> m_materialIndices;
            SerializedEntity* m_entity = nullptr;
        };

        struct MaterialOutput
        {
            AssetInfo m_info;
            MaterialProperties m_properties;
        };
    }

    bool ModelImporter::IsSource(const std::filesystem::path& path)
    {
        const auto extension = ToLowerAscii(PathToUtf8(path.extension()));
        return extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb";
    }

    bool ModelImporter::Import(const std::filesystem::path& source, AssetDB& database,
        std::vector<AssetGuid>* registered)
    {
        const auto fail = [&source](std::string_view reason)
        {
            Logger::Error(std::format("Could not import Model '{}': {}", PathToUtf8(source), reason));
            return false;
        };

        // ゲームのAssets内にある素材だけを、同じ階層へ展開する
        const auto rootPath = database.SourcePath(".");
        if (rootPath.empty())
            return fail("AssetDB is unavailable");
        std::error_code status;
        const auto root = std::filesystem::weakly_canonical(rootPath, status);
        if (status)
            return fail(status.message());
        const auto input = std::filesystem::canonical(source, status);
        if (status || !std::filesystem::is_regular_file(input, status))
            return fail("source is not a regular file");
        const auto relative = input.lexically_relative(root);
        if (relative.empty() || *relative.begin() == L"..")
            return fail("source must be inside Assets");

        const auto extension = ToLowerAscii(PathToUtf8(input.extension()));
        if (!IsSource(input))
            return fail("unsupported model format");
        const auto output = input.parent_path() / input.stem();
        if (!std::filesystem::create_directory(output, status))
            return fail(status ? status.message() : "output folder already exists");

        // 登録前の失敗では今回作った出力だけを取り除けるよう、書き込み先を記録する
        std::vector<std::filesystem::path> written;
        const auto abort = [&written, &output, &fail](std::string_view reason)
        {
            std::error_code error;
            for (const auto& path : written)
                std::filesystem::remove(path, error);
            std::filesystem::remove(output, error);
            return fail(reason);
        };

        // Assimpの階層とLocal座標を保ち、描画側の座標規約に揃える
        unsigned int flags = aiProcess_ValidateDataStructure | aiProcess_Triangulate |
            aiProcess_MakeLeftHanded | aiProcess_FlipWindingOrder | aiProcess_FlipUVs;
        if (extension == ".fbx")
            flags |= aiProcess_GlobalScale;
        std::unique_ptr<const aiScene, decltype(&aiReleaseImport)> scene(
            aiImportFile(PathToUtf8(input).c_str(), flags), aiReleaseImport);
        if (!scene)
            return abort(aiGetErrorString());
        if ((scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0 || !scene->mRootNode || !scene->HasMeshes())
            return abort("scene is incomplete or has no meshes");

        const auto* shader = database.FindByPath("Shaders/MatShaders/DefaultPBR.matsh");
        if (!shader || shader->m_type != AssetType::MaterialShader)
            return abort("built-in DefaultPBR.matsh is unavailable");
        const AssetGuid shaderGuid = shader->m_guid;

        // 命名とGUIDの発行をメモリ上で完了させる
        const auto outputRelative = output.lexically_relative(root);
        const auto compareNames = [](const std::wstring& left, const std::wstring& right)
        {
            return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        };
        std::set<std::wstring, decltype(compareNames)> names(compareNames);
        const auto makeInfo = [&](std::string name, std::string_view fallback, std::string_view suffix, AssetType type)
        {
            const auto stem = FileStem(std::move(name), fallback);
            auto fileName = stem + std::string(suffix);
            for (uint32_t i = 2; !names.emplace(PathFromUtf8(fileName).native()).second; ++i)
                fileName = std::format("{}_{}{}", stem, i, suffix);
            return AssetInfo{ AssetMetadata::GenerateGuid(), type, PathToUtf8(outputRelative / PathFromUtf8(fileName)) };
        };
        const auto prefabName = PathToUtf8(input.stem());
        const auto prefabInfo = makeInfo(prefabName, "Model", ".prefab", AssetType::Prefab);
        SerializedEntity prefab;
        std::vector<MeshOutput> meshes;
        std::vector<MaterialOutput> materials(scene->mNumMaterials);
        std::string error;
        using SerializeDetail::ToSerializedValue;

        const auto visit = [&](auto&& self, const aiNode& node, SerializedEntity& entity, bool isRoot) -> bool
        {
            std::string sourceName = extension == ".obj" && isRoot ? "Root" : node.mName.C_Str();
            if (sourceName.empty() && node.mNumMeshes != 0)
                sourceName = scene->mMeshes[node.mMeshes[0]]->mName.C_Str();
            const std::string name = sourceName.empty() ? "Node" : sourceName;

            // 保存済みEntityと同じComponent構成とLocal TRSでノードを表す
            aiVector3D scale;
            aiVector3D position;
            aiQuaternion rotation;
            aiDecomposeMatrix(&node.mTransformation, &scale, &rotation, &position);
            entity.m_components = {
                { "Hestia::Name", { { "value", ToSerializedValue(name) } } },
                { "Hestia::Tag", {} },
                { "Hestia::Layer", {} },
                { "Hestia::Transform", {
                    { "position", ToSerializedValue(Vector3(position.x, position.y, position.z)) },
                    { "rotation", ToSerializedValue(Quaternion(rotation.x, rotation.y, rotation.z, rotation.w)) },
                    { "scale", ToSerializedValue(Vector3(scale.x, scale.y, scale.z)) },
                } },
                { "Hestia::TransformCache", {} },
                { "Hestia::TransformHierarchy", {} },
            };

            if (node.mNumMeshes != 0)
            {
                auto& mesh = meshes.emplace_back();
                std::string_view meshError;
                mesh.m_mesh = BuildMesh(*scene, node, mesh.m_materialIndices, meshError);
                if (!mesh.m_mesh)
                {
                    error = std::format("{}: {}", name, meshError);
                    return false;
                }

                mesh.m_info = makeInfo(sourceName, "Mesh", ".mesh", AssetType::Mesh);
                mesh.m_entity = &entity;
                for (const auto index : mesh.m_materialIndices)
                {
                    auto& material = materials[index];
                    if (!material.m_info.m_path.empty())
                        continue;

                    const auto& sourceMaterial = *scene->mMaterials[index];
                    aiString materialName;
                    aiGetMaterialString(&sourceMaterial, AI_MATKEY_NAME, &materialName);
                    material.m_info = makeInfo(materialName.C_Str(), "Material", ".material", AssetType::Material);
                    material.m_properties = ReadMaterialProperties(sourceMaterial);
                }
            }

            // 配列を先に確保し、Meshの参照先Entityのアドレスを固定する
            entity.m_children.resize(node.mNumChildren);
            for (unsigned int i = 0; i < node.mNumChildren; ++i)
            {
                if (!self(self, *node.mChildren[i], entity.m_children[i], false))
                    return false;
            }
            return true;
        };
        if (!visit(visit, *scene->mRootNode, prefab, true))
            return abort(error);
        scene.reset();

        // 作成予定の全パスとGUIDを、書き込み前に既存の索引と照合する
        std::vector<const AssetInfo*> outputs{ &prefabInfo };
        for (const auto& mesh : meshes)
            outputs.push_back(&mesh.m_info);
        for (const auto& material : materials)
        {
            if (!material.m_info.m_path.empty())
                outputs.push_back(&material.m_info);
        }
        std::unordered_set<AssetGuid, AssetGuid::Hash> guids;
        for (const auto* info : outputs)
        {
            if (!info->m_guid || !guids.emplace(info->m_guid).second || database.FindByGuid(info->m_guid) ||
                database.FindByPath(info->m_path))
                return abort("output GUID or path is unavailable: " + info->m_path);
        }

        // 確定したGUIDをPrefabのMeshRendererへ、サブメッシュのSlot順で書き込む
        for (const auto& mesh : meshes)
        {
            std::vector<AssetGuid> references;
            for (const auto index : mesh.m_materialIndices)
                references.push_back(materials[index].m_info.m_guid);

            auto& renderer = mesh.m_entity->m_components.emplace_back("Hestia::MeshRenderer");
            renderer.m_fields.emplace("mesh", ToSerializedValue(mesh.m_info.m_guid));
            renderer.m_fields.emplace("materials", ToSerializedValue(references));
        }

        // ファイルを書き切ってから索引へ登録する
        const auto destination = [&output](const AssetInfo& info)
        {
            return output / PathFromUtf8(info.m_path).filename();
        };
        for (const auto& mesh : meshes)
        {
            const auto path = destination(mesh.m_info);
            if (!Serializer<Mesh>::Write(*mesh.m_mesh, path))
                return abort("could not write " + mesh.m_info.m_path);
            written.push_back(path);
        }
        for (const auto& material : materials)
        {
            if (material.m_info.m_path.empty())
                continue;
            const auto tree = Serializer<Material>::Serialize(shaderGuid, material.m_properties);
            const auto path = destination(material.m_info);
            if (!tree || !WinFileSystem::WriteFile(path, false, WriteYaml, &*tree))
                return abort("could not write " + material.m_info.m_path);
            written.push_back(path);
        }
        const auto tree = Serializer<Prefab>::Serialize(prefab, prefabName);
        const auto prefabPath = destination(prefabInfo);
        if (!tree || !WinFileSystem::WriteFile(prefabPath, false, WriteYaml, &*tree))
            return abort("could not write " + prefabInfo.m_path);
        written.push_back(prefabPath);

        for (const auto* info : outputs)
        {
            auto path = destination(*info);
            if (!AssetMetadata::Write(path, *info, error))
                return abort(error);
            path += L".meta";
            written.push_back(std::move(path));
        }

        // 単独インポートでも、登録途中の失敗を含めて一式を取り消す
        std::vector<AssetGuid> added;
        added.reserve(outputs.size());
        for (const auto* info : outputs)
        {
            if (!database.RegisterFile(info->m_path))
            {
                for (const auto& guid : added)
                    database.Unregister(guid);
                return abort("could not register " + info->m_path);
            }
            added.push_back(info->m_guid);
        }
        if (registered)
            registered->insert(registered->end(), added.begin(), added.end());
        return true;
    }
}
