/*=============================================================================

 File   : MeshRenderer.h
 Desc   : EntityHandle にひも付く Game 向け MeshRenderer Facade を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_MESH_RENDERER_H_
#define _GAME_MESH_RENDERER_H_

#include "Engine/Include/API/ECSProcess/MeshRendererAPI.h"
#include "GameCore/Include/API/GameAssets.h"
#include "Utility/Include/StringUtils.h"

namespace HestiaGame
{
    class World;

    /// @brief Entity の MeshRenderer を操作する値型 Facade。
    /// @note API を借用するため、取得した GameRuntime の寿命内で使用する。
    class MeshRenderer
    {
    public:
        using API = Hestia::MeshRendererAPI;

        /// @brief 未接続の Facade を作る。
        MeshRenderer() = default;

        /// @brief 生存中かつ MeshRenderer を持つ Entity を参照していれば true。
        bool IsValid() const noexcept { return m_api != nullptr && m_api->IsValid(m_entity); }

        /// @brief MeshRenderer 自身の有効設定を返す。無効な参照は false。
        bool IsActive() const noexcept { return m_api != nullptr && m_api->IsActive(m_entity); }

        /// @brief MeshRenderer 自身の有効設定を更新する。成功時は true。
        bool SetActive(bool active) noexcept { return m_api != nullptr && m_api->SetActive(m_entity, active); }

        /// @brief 設定済みの Mesh を返す。未設定時は空の Facade。
        Mesh GetMesh() const noexcept
        {
            return m_api ? Detail::AssetAccess::Resolve<Mesh>(m_api->GetMesh(m_entity)) : Mesh{};
        }

        /// @brief Mesh を設定する。空の Facade で解除する。
        bool SetMesh(const Mesh& mesh)
        {
            return m_api && m_api->SetMesh(m_entity, Detail::AssetAccess::Handle(mesh));
        }

        /// @brief 空きを含む MaterialSlot 数を返す。無効な参照は 0。
        std::size_t GetMaterialCount() const noexcept
        {
            return m_api != nullptr ? m_api->GetMaterialCount(m_entity) : 0;
        }

        /// @brief MaterialSlot の値を返す。未設定・範囲外は空の Facade。
        Material GetMaterial(std::size_t index) const noexcept
        {
            return m_api ? Detail::AssetAccess::Resolve<Material>(m_api->GetMaterial(m_entity, index)) : Material{};
        }

        /// @brief MaterialSlot を設定する。空の Facade で既存 Slot を解除する。
        bool SetMaterial(std::size_t index, const Material& material)
        {
            return m_api && m_api->SetMaterial(m_entity, index, Detail::AssetAccess::Handle(material));
        }

        /// @brief Shader 非依存の個体別数値を設定する
        bool SetInstanceProperty(Hestia::MaterialPropertyID id, const Hestia::MaterialPropertyValue& value)
        {
            return m_api && m_api->SetInstanceProperty(m_entity, id, value);
        }

        /// @brief フィールド名から個体別数値を設定する
        bool SetInstanceProperty(std::string_view name, const Hestia::MaterialPropertyValue& value)
        {
            return SetInstanceProperty(Hestia::StringToHash(name), value);
        }

        /// @brief 指定したフィールドの上書きを解除する
        bool RemoveInstanceProperty(Hestia::MaterialPropertyID id)
        {
            return m_api && m_api->RemoveInstanceProperty(m_entity, id);
        }

        bool RemoveInstanceProperty(std::string_view name) { return RemoveInstanceProperty(Hestia::StringToHash(name)); }

        /// @brief この MeshRenderer の上書きをすべて解除する
        bool ClearInstanceProperties()
        {
            return m_api && m_api->ClearInstanceProperties(m_entity);
        }

    private:
        friend class World;

        // World::GetProcess が対象 Entity と接続中の API から生成する
        MeshRenderer(Hestia::EntityHandle entity, const API* api) noexcept : m_entity(entity), m_api(api) {}

        Hestia::EntityHandle m_entity;
        const API* m_api = nullptr;     // Engine が所有する Process API の借用。未接続なら null
    };
}

#endif // _GAME_MESH_RENDERER_H_
