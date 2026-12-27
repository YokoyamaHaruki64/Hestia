/*=============================================================================

 File   : Material.h
 Desc   : Shader を参照する Material Asset と型付き Property 値を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_H_
#define _MATERIAL_H_

#include <string_view>
#include <vector>

#include "Asset/MaterialProperty.h"
#include "Asset/PropertyValues.h"
#include "Log/Logger.h"

namespace Hestia
{
    class MaterialShader;
    template<class T> struct AssetTraits;
    template<class T> struct Serializer;
    template<class T> class AssetStorage;

    /// @brief Shader の参照と、その既定値から変えた Property 値を保持する。
    class Material
    {
    public:
        Material() = default;

        /// @brief Shader の逆索引から自身を解除する。
        ~Material();

        Material(const Material&) = delete;
        Material& operator=(const Material&) = delete;

        /// @brief 名前を UTF-8 バイト列としてハッシュし、Shader 非依存の ID を生成する。
        static MaterialPropertyID MakePropertyID(std::string_view name);

        /// @brief Shader を付け替える。変えた値は、同名・同型の Property に引き継がれる。nullptr で参照を解除する。
        /// @param shader 非所有の Shader。Shader の破棄時には参照が自動的に解除される。
        /// @note 引き継げない値も残しておき、元の Shader に戻すとまた使う。保存はしない
        void SetShader(MaterialShader* shader);

        /// @brief 現在の Shader を借用する。未設定または解除済みなら nullptr。
        const MaterialShader* GetShader() const { return m_shader; }

        /// @brief 型を検証して値を更新し、変わったら dirty にする
        /// @return 設定成功: true / Property が Shader に存在しない・型が異なる: false
        /// @note Engine 内では値をそのまま渡せば MaterialPropertyValue へ暗黙に変換される
        bool SetProperty(MaterialPropertyID id, const MaterialPropertyValue& value);

        /// @brief 現在の Shader 定義から値を探す。存在しない場合はログを残して nullptr
        const MaterialPropertyValue* FindPropertyValue(MaterialPropertyID id) const;

        /// @brief 型が一致する Property 値を返す。存在しない・型が異なる場合はログを残して既定値を返す
        template<class T>
        T GetPropertyOr(MaterialPropertyID id) const
        {
            const MaterialPropertyValue* value = FindPropertyValue(id);
            if (value == nullptr)
                return T{};
            if (const T* typed = std::get_if<T>(value))
                return *typed;

            Logger::Error("Material Property type does not match the request");
            return T{};
        }

        /// @brief 登録済みの識別子。未登録なら無効。
        AssetHandle<Material> GetHandle() const { return m_handle; }

        /// @brief 描画同期対象として自身を dirty 集合へ登録する
        void MarkDirty();

        /// @brief Shader の既定値から変えた値
        const PropertyValues& GetValues() const { return m_values; }

        /// @brief 変えた値をまとめて置き換える
        void SetValues(PropertyValues values);

        /// @brief 前回回収以降の dirty Material 一覧を取り出し、dirty フラグを解除する
        static std::vector<Material*> ConsumeDirtyMaterials();

    private:
        friend class MaterialShader;

        friend class AssetStorage<Material>;
        friend struct AssetTraits<Material>;
        friend struct Serializer<Material>;

        // Shader 側が逆索引を破棄する際に借用参照を解除
        void OnShaderDestroyed();

        AssetHandle<Material> m_handle;                 // 自分のHandle
        MaterialShader* m_shader = nullptr;             // 非所有の Shader 参照
        PropertyValues m_values;                        // Shader の既定値から変えた値
        bool m_dirty = false;                           // s_dirtyMaterials に登録済み

        static std::vector<Material*> s_dirtyMaterials; // 描画同期待ちの Material。破棄時に自身を外す
    };
}

#endif // _MATERIAL_H_
