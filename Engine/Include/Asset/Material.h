/*=============================================================================

 File   : Material.h
 Desc   : Shader を参照する Material Asset と型付き Property 値を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_H_
#define _MATERIAL_H_

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "Asset/MaterialProperty.h"
#include "Log/Logger.h"

namespace Hestia
{

    class MaterialShader;
    template<class T> struct AssetTraits;
    template<class T> struct Serializer;
    template<class T> class AssetStorage;

    /// @brief Shader の参照と、型付き Property 値および転送用キャッシュを保持する。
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

        /// @brief Shader を付け替え、同名・同型の値を引き継ぐ。nullptr で参照を解除する。
        /// @param shader 非所有の Shader。Shader の破棄時には参照が自動的に解除される。
        void SetShader(MaterialShader* shader);

        /// @brief 現在の Shader を借用する。未設定または解除済みなら nullptr。
        const MaterialShader* GetShader() const { return m_shader; }

        /// @brief 型を検証して値を更新し、CBuffer キャッシュと世代、dirty を反映する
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

        /// @brief GPU 転送用 CBuffer の View。Shader の変更または破棄まで有効。
        std::span<const std::byte> GetConstantBuffer() const { return m_constantBuffer; }

        /// @brief 値の更新または Shader の差し替えごとに進む世代。
        uint64_t GetValueRevision() const { return m_valueRevision; }

        /// @brief 登録済みの識別子。未登録なら無効。
        AssetHandle<Material> GetHandle() const { return m_handle; }

        /// @brief 描画同期対象として自身を dirty 集合へ登録する
        void MarkDirty();

        /// @brief Property 値の配列を借用する。現在の Shader の Property の宣言順に並び、Shader の変更まで有効
        std::span<const MaterialPropertyValue> GetPropertyValues() const { return m_values; }

        /// @brief 2 つの Property 値が同じ型で等しいか。同じ値の再設定で世代と dirty を進めないために使う
        static bool PropertyValuesEqual(const MaterialPropertyValue& left, const MaterialPropertyValue& right);

        /// @brief 前回回収以降の dirty Material 一覧を取り出し、dirty フラグを解除する
        static std::vector<Material*> ConsumeDirtyMaterials();

    private:
        friend class MaterialShader;

        friend class AssetStorage<Material>;
        friend struct AssetTraits<Material>;
        friend struct Serializer<Material>;

        // Shader のレイアウト検証に実際のパックサイズを使う
        static std::size_t GetPackedConstantSize(const MaterialPropertyDesc& property);

        // Shader 側が逆索引を破棄する際に借用参照と依存データを解除
        void OnShaderDestroyed();

        AssetHandle<Material> m_handle;                 // 自分のHandle
        MaterialShader* m_shader = nullptr;             // 非所有の Shader 参照
        std::vector<MaterialPropertyValue> m_values;    // Property 値の配列。Shader の定義順に対応
        std::vector<std::byte> m_constantBuffer;        // GPU 転送用 CBuffer のキャッシュ
        uint64_t m_valueRevision = 0;                   // 値の更新または Shader の差し替えごとに進む世代
        bool m_dirty = false;                           // s_dirtyMaterials に登録済み

        static std::vector<Material*> s_dirtyMaterials; // 描画同期待ちの Material。破棄時に自身を外す
    };
}

#endif // _MATERIAL_H_
