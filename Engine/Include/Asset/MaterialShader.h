/*=============================================================================

 File   : MaterialShader.h
 Desc   : Material のスキーマと Pass の CPU データを定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_SHADER_H_
#define _MATERIAL_SHADER_H_

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

#include "Asset/PropertyLayout.h"
#include "Asset/AssetData.h"

namespace Hestia
{
    class Material;
    template<class T> class AssetStorage;

    enum class RenderType
    {
        GBuffer,
        Forward,
        ShadowCaster,
        UI              // ToneMap の後の FinalColor へ描く
    };

    enum class RenderQueue : std::uint16_t
    {
        Background = 1000,
        Geometry = 2000,
        AlphaTest = 2450,
        GeometryLast = 2500,
        Transparent = 3000,
        Overlay = 4000,
        Max = 5000
    };

    enum class FillMode
    {
        Solid,
        Wireframe
    };

    enum class CullMode
    {
        None,
        Front,
        Back
    };

    enum class BlendMode
    {
        None,
        Alpha,
        Additive
    };

    enum class CompareFunc
    {
        Less,
        LessEqual,
        Greater,
        GreaterEqual,
        Equal,
        NotEqual,
        Always
    };

    enum class PrimitiveTopologyType
    {
        Triangle,
        Line,
        Point
    };

    struct RasterizerState
    {
        FillMode fill = FillMode::Solid;
        CullMode cull = CullMode::Back;
        bool depthClip = true;
    };

    struct DepthStencilState
    {
        bool depthTest = true;
        bool depthWrite = true;
        CompareFunc depthFunc = CompareFunc::LessEqual;
    };

    struct ShaderPipelineDesc
    {
        std::vector<std::byte> vertexShader;
        std::vector<std::byte> pixelShader;
        std::vector<VertexStream> requiredVertexStreams; ///< VS が要求する Stream。重複なし
        RasterizerState rasterizer;
        BlendMode blend = BlendMode::None;
        DepthStencilState depthStencil;
        PrimitiveTopologyType topology = PrimitiveTopologyType::Triangle;
    };

    struct ShaderPassInfo
    {
        std::string name;
        RenderType renderType = RenderType::GBuffer;
        std::uint16_t renderQueue = static_cast<std::uint16_t>(RenderQueue::Geometry);    // 0..RenderQueue::Max。名前付き Queue との差分も許す
        std::uint8_t shadingModel = 0;                  // ShadingModel の番号。0 は None
        bool receivesSSR = true;                        // GBuffer Pass の面に SSR を掛けるか
    };

    struct MaterialShaderPass
    {
        ShaderPipelineDesc pipeline;
        ShaderPassInfo info;
    };

    /// @brief StructuredBuffer のカスタムフィールドの型・既定値・配置
    struct InstanceFieldDesc
    {
        MaterialPropertyID id = 0;
        std::string name;
        MaterialPropertyValue defaultValue;
        uint32_t offset = 0;            // インスタンス要素先頭からのバイト位置。World 行列の後ろに続く
        uint32_t size = 0;              // 密に詰めたバイト数
    };

    /// @brief 先頭64バイトの World 行列と、密に配置されたカスタムフィールド
    struct InstanceLayout
    {
        uint32_t stride = 64;                       // 1 インスタンスのバイト数。既定は World 行列のみ
        std::vector<InstanceFieldDesc> fields;
        std::vector<std::byte> defaultTemplate;     // stride バイトの既定値。World は単位行列
    };

    /// @brief StructuredBuffer 用に数値を密に書き込む。行列は行優先
    /// @pre Texture を渡さず、out に対応するフィールド全体の領域を確保する
    void WriteInstanceField(std::byte* out, const MaterialPropertyValue& value);

    /// @brief Material の共通スキーマと Pass 定義を所有する CPU Asset。
    class MaterialShader
    {
    public:

        /// @brief メモリ上の定義から Shader を構築する
        /// @param name Shader の論理名
        /// @param properties 全 Pass の Reflection を統合済みの配置
        /// @param passes CPU 上の Pass 定義
        /// @param layout インスタンスストライドと既定値。省略時は World 行列のみ
        /// @param usesInstances いずれかの Stage が Instances を参照するか
        /// @return 構築済み Shader。名前か頂点 Stream が不正なら nullptr
        static std::unique_ptr<MaterialShader> Create(std::string name, PropertyLayout properties,
            std::vector<MaterialShaderPass> passes, InstanceLayout layout = {}, bool usesInstances = false);

        /// @brief 配置済みの Property の一覧から構築する。配置が不正でも nullptr
        /// @param constantBufferSize 共通 CBuffer のバイト数。CBV 用の余白は含めない
        static std::unique_ptr<MaterialShader> Create(
            std::string name,
            std::vector<MaterialPropertyDesc> properties,
            uint32_t constantBufferSize,
            std::vector<MaterialShaderPass> passes, InstanceLayout layout = {}, bool usesInstances = false);

        /// @brief 参照中の Material を切り離して Shader を破棄する。
        ~MaterialShader();

        MaterialShader(const MaterialShader&) = delete;
        MaterialShader& operator=(const MaterialShader&) = delete;

        /// @brief ID に対応する定義を借用する。未定義なら nullptr。
        const MaterialPropertyDesc* FindProperty(MaterialPropertyID id) const { return m_properties.Find(id); }

        /// @brief 名前に対応する定義を借用する。未定義なら nullptr。
        const MaterialPropertyDesc* FindProperty(std::string_view name) const { return m_properties.Find(name); }

        /// @brief 宣言順の Property 定義。Shader の寿命内で有効。
        std::span<const MaterialPropertyDesc> GetProperties() const { return m_properties.GetProperties(); }
        const PropertyLayout& GetPropertyLayout() const { return m_properties; }

        /// @brief 宣言順の Pass 定義。Shader の寿命内で有効。
        std::span<const MaterialShaderPass> GetPasses() const { return m_passes; }

        /// @brief いずれかの Stage が Instances を実際に参照するか
        bool UsesInstances() const noexcept { return m_usesInstances; }
        /// @brief Shader の全 Pass が共有する不変のインスタンスレイアウト
        const InstanceLayout& GetInstanceLayout() const noexcept { return m_instanceLayout; }

        /// @brief 共通 CBuffer のバイト数。
        uint32_t GetConstantBufferSize() const { return m_properties.GetConstantBufferSize(); }

        /// @brief Shader の論理名。
        std::string_view GetName() const { return m_name; }

        /// @brief 登録済みの識別子。未登録なら無効。
        AssetHandle<MaterialShader> GetHandle() const { return m_handle; }

    private:
        // 検証済みの定義だけを持たせるため、生成を Create に限定する
        MaterialShader() = default;

        friend class Material;
        friend class AssetStorage<MaterialShader>;

        AssetHandle<MaterialShader> m_handle;           // 自身のAssetHandle
        std::string m_name;                             // Shader の論理名
        PropertyLayout m_properties;                    // Property定義とCBufferの配置
        std::vector<MaterialShaderPass> m_passes;       // Pass定義の配列
        InstanceLayout m_instanceLayout;
        bool m_usesInstances = false;
        std::vector<Material*> m_materials;             // このShaderを参照するMaterialの逆索引
    };
}

#endif // _MATERIAL_SHADER_H_
