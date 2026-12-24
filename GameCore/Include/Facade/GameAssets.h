/*=============================================================================

 File   : GameAssets.h
 Desc   : GameRuntime から Engine の Asset 操作を利用する Facade を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_ASSETS_H_
#define _GAME_CORE_GAME_ASSETS_H_

#include "Engine/Include/API/AssetAPI.h"
#include "GameCore/Include/Facade/EngineConnection.h"
#include "Utility/Include/StringUtils.h"

namespace HestiaGame
{
    class Assets;

    namespace Detail
    {
        class AssetAccess;

        /// @brief Engine が所有する Asset を GameRuntime の接続中だけ借用する。
        template<class T>
        class AssetFacade
        {
        public:
            using EngineType = T;

            /// @brief 解決済み実体を参照できるかを返す。
            bool IsValid() const noexcept { return m_asset != nullptr; }

        protected:
            T* m_asset = nullptr;               // Engine が所有する実体の借用。未解決なら null

        private:
            friend class AssetAccess;
            Hestia::AssetHandle<T> m_handle;    // m_asset の解決元。解決成功時だけ設定する
        };

        /// @brief GameCore 内でだけ Handle と Facade を相互に解決する。
        class AssetAccess
        {
        public:
            template<class Facade, class T = typename Facade::EngineType>
            static Facade Resolve(Hestia::AssetHandle<T> handle)
            {
                Facade facade;
                if (!handle.IsValid())
                    return facade;

                facade.m_asset = API().GetOperations<T>().Get(handle);
                if (facade.m_asset)
                    facade.m_handle = handle;
                return facade;
            }

            template<class T>
            static Hestia::AssetHandle<T> Handle(const AssetFacade<T>& facade) noexcept { return facade.m_handle; }

            template<class T>
            static T* Pointer(const AssetFacade<T>& facade) noexcept { return facade.m_asset; }

            template<class T>
            static Hestia::AssetGuid Guid(const AssetFacade<T>& facade)
            {
                return facade.IsValid() ? API().GetOperations<T>().GetGuid(facade.m_handle) : Hestia::AssetGuid{};
            }

            template<class T>
            static const Hestia::AssetAPI::Operations<T>* Operations() noexcept
            {
                return &API().GetOperations<T>();
            }

            static const Hestia::AssetAPI::MaterialOperations& MaterialOperations() noexcept
            {
                return API().GetMaterialOperations();
            }

        private:
            // 接続中の Engine の Asset テーブル
            static const Hestia::AssetAPI& API() noexcept { return *Engine().asset; }
        };

        /// @brief Script の Facade から Engine と共通の Asset 種別を得る。
        template<class T>
        constexpr Hestia::AssetType GameAssetTypeOf() noexcept
        {
            if constexpr (requires { typename T::EngineType; })
                return Hestia::AssetTypeOf<typename T::EngineType>();
            return Hestia::AssetType::None;
        }
    }

    using Mesh = Detail::AssetFacade<Hestia::Mesh>;
    using Texture = Detail::AssetFacade<Hestia::Texture>;
    using Prefab = Detail::AssetFacade<Hestia::Prefab>;
    using MaterialShader = Detail::AssetFacade<Hestia::MaterialShader>;

    /// @brief Shader とプロパティを解決済みの Material に対して操作する。
    class Material : public Detail::AssetFacade<Hestia::Material>
    {
    public:
        MaterialShader GetShader() const
        {
            return IsValid() ? Detail::AssetAccess::Resolve<MaterialShader>(
                Detail::AssetAccess::MaterialOperations().GetShader(m_asset)) : MaterialShader{};
        }

        void SetShader(const MaterialShader& shader) const
        {
            if (IsValid())
                Detail::AssetAccess::MaterialOperations().SetShader(m_asset, Detail::AssetAccess::Pointer(shader));
        }

        bool SetTexture(std::string_view name, const Texture& texture) const
        {
            return SetProperty(name, Detail::AssetAccess::Handle(texture));
        }

        Texture GetTexture(std::string_view name) const
        {
            return Detail::AssetAccess::Resolve<Texture>(GetProperty<Hestia::AssetHandle<Hestia::Texture>>(name));
        }

        bool SetBool(std::string_view name, const bool& value) const { return SetProperty(name, value); }
        bool GetBool(std::string_view name) const { return GetProperty<bool>(name); }

        bool SetInt(std::string_view name, const int32_t& value) const { return SetProperty(name, value); }
        int32_t GetInt(std::string_view name) const { return GetProperty<int32_t>(name); }

        bool SetFloat(std::string_view name, const float& value) const { return SetProperty(name, value); }
        float GetFloat(std::string_view name) const { return GetProperty<float>(name); }

        bool SetFloat2(std::string_view name, const Vector2& value) const { return SetProperty(name, value); }
        Vector2 GetFloat2(std::string_view name) const { return GetProperty<Vector2>(name); }

        bool SetFloat3(std::string_view name, const Vector3& value) const { return SetProperty(name, value); }
        Vector3 GetFloat3(std::string_view name) const { return GetProperty<Vector3>(name); }

        bool SetFloat4(std::string_view name, const Vector4& value) const { return SetProperty(name, value); }
        Vector4 GetFloat4(std::string_view name) const { return GetProperty<Vector4>(name); }

        bool SetColor(std::string_view name, const Color& value) const { return SetProperty(name, value); }
        Color GetColor(std::string_view name) const { return GetProperty<Color>(name); }

        bool SetHDRColor(std::string_view name, const HDRColor& value) const { return SetProperty(name, value); }
        HDRColor GetHDRColor(std::string_view name) const { return GetProperty<HDRColor>(name); }

        bool SetMatrix3x3(std::string_view name, const Matrix3x3& value) const { return SetProperty(name, value); }
        Matrix3x3 GetMatrix3x3(std::string_view name) const { return GetProperty<Matrix3x3>(name); }

        bool SetMatrix4x4(std::string_view name, const Matrix4x4& value) const { return SetProperty(name, value); }
        Matrix4x4 GetMatrix4x4(std::string_view name) const { return GetProperty<Matrix4x4>(name); }

    private:
        // プロパティ名をハッシュ化し、Engine の Material へ値を設定する
        bool SetProperty(std::string_view name, const Hestia::MaterialPropertyValue& value) const
        {
            return IsValid() && Detail::AssetAccess::MaterialOperations().SetProperty(
                m_asset, Hestia::StringToHash(name), value);
        }

        // 保持する値の型が T と一致する場合だけ返す。未設定・型不一致は既定値
        template<class T>
        T GetProperty(std::string_view name) const
        {
            Hestia::MaterialPropertyValue value;
            if (IsValid() && Detail::AssetAccess::MaterialOperations().GetProperty(m_asset, Hestia::StringToHash(name), value))
            {
                if (const auto* item = std::get_if<T>(&value))
                    return *item;
            }
            return {};
        }
    };

    /// @brief GameRuntime に接続した型付き Asset の取得口。
    class Assets
    {
    public:
        /// @brief Asset ルート相対パスまたは組み込み名から取得する。
        template<class T>
        static T Load(std::string_view name)
        {
            const auto* operations = Detail::AssetAccess::Operations<typename T::EngineType>();
            return operations && operations->Load ? Detail::AssetAccess::Resolve<T>(operations->Load(name)) : T{};
        }

        /// @brief 永続 GUID で取得する。未設定・解決不能なら空の Facade。
        template<class T>
        static T Load(const Hestia::AssetGuid& guid)
        {
            const auto* operations = Detail::AssetAccess::Operations<typename T::EngineType>();
            return operations && operations->LoadByReference && guid
                ? Detail::AssetAccess::Resolve<T>(operations->LoadByReference(guid)) : T{};
        }
    };
}

#endif // _GAME_CORE_GAME_ASSETS_H_
