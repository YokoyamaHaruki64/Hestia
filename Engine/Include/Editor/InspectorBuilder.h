/*=============================================================================

 File   : InspectorBuilder.h
 Desc   : Process の宣言から Inspector の項目と描画設定を構築する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_BUILDER_H_
#define _INSPECTOR_BUILDER_H_

#include <concepts>
#include <string_view>
#include <type_traits>
#include <vector>
#include "Editor/InspectorProperty.h"

namespace Hestia
{
    namespace InspectorDetail
    {
        template<class T>
        inline constexpr bool IsVector = false;

        template<class T>
        inline constexpr bool IsVector<std::vector<T>> = true;
    }

    /// @brief 宣言順に Inspector の項目を作り、確定した Layout を返す
    class InspectorBuilder
    {
    public:
        InspectorBuilder() = default;
        /// @brief Layout を所有する Editor を Asset 操作用に借用する
        explicit InspectorBuilder(Editor& editor) noexcept : m_editor(&editor) {}
        InspectorBuilder(InspectorBuilder&&) noexcept = default;
        InspectorBuilder& operator=(InspectorBuilder&&) noexcept = default;

        /// @brief Component のメンバーから値型と解決関数を決めて項目を追加する
        template<auto Member>
        auto Property(std::string_view name)
        {
            using Binding = InspectorDetail::MemberBinding<Member>;
            return AddProperty<typename Binding::Value>(name, &Binding::Resolve);
        }

        /// @brief Getter と Setter を使う項目など、編集値の型を明示して追加する
        template<class T>
        InspectorPropertyBuilder<T> Property(std::string_view name)
        {
            return AddProperty<T>(name, nullptr);
        }

        /// @brief 表示用の見出しを追加する
        InspectorBuilder& Header(std::string_view name);
        /// @brief 宣言を確定する。定義エラーの場合はログを出して空の Layout を返す
        InspectorLayout Build();

    private:
        template<class T>
        friend class InspectorPropertyBuilder;

        template<class T>
        InspectorPropertyBuilder<T> AddProperty(std::string_view name, T* (*resolveMember)(EntityHandle))
        {
            auto property = std::make_unique<Hestia::Property<T>>(std::string{ name }, resolveMember);
            auto& item = *property;
            m_layout.m_items.push_back(std::move(property));
            return InspectorPropertyBuilder<T>{ *this, item };
        }

        void Reject(std::string_view name, std::string_view reason);

        InspectorLayout m_layout;
        Editor* m_editor = nullptr;
        bool m_valid = true;
    };

    /// @brief 直前に宣言した一つの Property に、型付きの設定を追加する
    template<class T>
    class InspectorPropertyBuilder
    {
        static constexpr bool IsFloatVector = std::same_as<T, Vector2> || std::same_as<T, Vector3> ||
            std::same_as<T, Vector4>;
        static constexpr bool IsDraggable = IsFloatVector || std::same_as<T, float> || std::same_as<T, Quaternion>;
        using SliderValue = std::conditional_t<IsFloatVector, float, T>;

    public:
        InspectorPropertyBuilder(const InspectorPropertyBuilder&) = delete;
        InspectorPropertyBuilder& operator=(const InspectorPropertyBuilder&) = delete;

        /// @brief Getter を指定する
        InspectorPropertyBuilder& Getter(T (*getter)(EntityHandle))
        {
            m_property.m_access.m_getter = getter;
            return *this;
        }

        /// @brief Setter を指定する
        InspectorPropertyBuilder& Setter(bool (*setter)(EntityHandle, const T&))
        {
            m_property.m_access.m_setter = setter;
            return *this;
        }

        /// @brief 値の編集を無効にする
        InspectorPropertyBuilder& ReadOnly()
        {
            m_property.m_flags = static_cast<InspectorItemFlags>(std::to_underlying(m_property.m_flags) |
                std::to_underlying(InspectorItemFlags::ReadOnly));
            return *this;
        }

        /// @brief 値型に対応する Drag を選ぶ
        InspectorPropertyBuilder& Drag() requires IsDraggable
        {
            SelectWidget(true);
            return *this;
        }

        /// @brief Drag の速度を指定する。ほかの UI 種別では入力オプションとして無視する
        InspectorPropertyBuilder& DragSpeed(float speed)
        {
            m_widgetLocked = true;
            if (m_acceptsDragOptions)
            {
                if constexpr (std::same_as<T, Quaternion>)
                    static_cast<InspectorUI::DragRotationContext*>(m_property.m_ctx.get())->m_speed = speed;
                else
                    SetContext(InspectorUI::DragContext{ speed });
            }
            return *this;
        }

        /// @brief 値型に対応する Slider を選び、上下限を指定する
        InspectorPropertyBuilder& Slider(SliderValue minimum, SliderValue maximum)
            requires (IsFloatVector || std::same_as<T, float> ||
                std::same_as<T, std::int32_t> || std::same_as<T, std::uint32_t>)
        {
            if (!SelectWidget())
                return *this;
            if (!(minimum <= maximum))
            {
                m_builder.Reject(m_property.m_name, "Slider minimum must be at most its maximum");
                return *this;
            }

            // スカラーはその型の範囲を使い、ベクトルでは全軸に float の範囲を使う
            SetContext(InspectorUI::SliderContext<SliderValue>{ minimum, maximum });
            if constexpr (std::same_as<T, float>)
                m_property.m_draw = InspectorUI::SliderFloat;
            else if constexpr (std::same_as<T, std::int32_t>)
                m_property.m_draw = InspectorUI::SliderInt32;
            else if constexpr (std::same_as<T, std::uint32_t>)
                m_property.m_draw = InspectorUI::SliderUInt32;
            else if constexpr (std::same_as<T, Vector2>)
                m_property.m_draw = InspectorUI::SliderVector2;
            else if constexpr (std::same_as<T, Vector3>)
                m_property.m_draw = InspectorUI::SliderVector3;
            else
                m_property.m_draw = InspectorUI::SliderVector4;
            return *this;
        }

        /// @brief RGB のみ編集する
        InspectorPropertyBuilder& ColorRGB() requires (std::same_as<T, Color> || std::same_as<T, Vector3>)
        {
            if (SelectWidget())
                m_property.m_draw = InspectorUI::ColorRGB;
            return *this;
        }

        /// @brief RGBA を編集する
        InspectorPropertyBuilder& ColorRGBA() requires (std::same_as<T, Color> || std::same_as<T, Vector4>)
        {
            if (SelectWidget())
                m_property.m_draw = InspectorUI::ColorRGBA;
            return *this;
        }

        /// @brief 単一の GUID または GUID 配列の要素に、指定した型の Asset ドロップを使う
        InspectorPropertyBuilder& DropAsset(AssetType expectedType, Editor* editor = nullptr, bool clearable = true)
            requires (std::same_as<T, AssetGuid> || std::same_as<T, std::vector<AssetGuid>>)
        {
            if (!SelectWidget())
                return *this;

            // 配列でも同じ単体ウィジェットと Asset 種別を使う
            SetContext(InspectorUI::DropAssetContext{ expectedType, clearable, editor ? editor : m_builder.m_editor });
            if constexpr (std::same_as<T, AssetGuid>)
                m_property.m_draw = InspectorUI::DropAsset;
            else
                m_property.m_draw = InspectorUI::Vector<AssetGuid, &InspectorUI::DropAsset>;
            return *this;
        }

        /// @brief コンテキストなしの専用描画を登録する
        InspectorPropertyBuilder& Custom(DrawUIFn<T> draw)
        {
            SelectCustom(draw);
            return *this;
        }

        /// @brief 専用描画と、Layout が所有するコンテキストの初期値を登録する
        /// @param updateContext 描画の直前に対象 Entity から補助値を読み取る任意の関数
        template<class Context>
        InspectorPropertyBuilder& Custom(DrawUIFn<T> draw, Context context,
            void (*updateContext)(EntityHandle, void*) = nullptr)
        {
            if (SelectCustom(draw))
            {
                SetContext(std::move(context));
                m_property.m_updateContext = updateContext;
            }
            return *this;
        }

        /// @brief メンバーを指定して次の項目を追加する
        template<auto Member>
        auto Property(std::string_view name) { return m_builder.Property<Member>(name); }
        /// @brief 編集値の型を指定して次の項目を追加する
        template<class Value>
        auto Property(std::string_view name) { return m_builder.Property<Value>(name); }
        /// @brief 次の項目として見出しを追加する
        InspectorBuilder& Header(std::string_view name) { return m_builder.Header(name); }
        /// @brief Builder の宣言を確定する
        InspectorLayout Build() { return m_builder.Build(); }

    private:
        friend class InspectorBuilder;

        InspectorPropertyBuilder(InspectorBuilder& builder, Hestia::Property<T>& property)
            : m_builder(builder), m_property(property)
        {
            m_property.m_draw = DefaultDraw<T>();
            SetDefaultContext<T>();
        }

        bool SelectWidget(bool acceptsDragOptions = false)
        {
            if (m_widgetLocked)
            {
                m_builder.Reject(m_property.m_name, "Select the Inspector widget before widget options");
                return false;
            }
            m_widgetLocked = true;
            m_acceptsDragOptions = acceptsDragOptions;
            if (!acceptsDragOptions)
                m_property.m_ctx.reset();
            return true;
        }

        bool SelectCustom(DrawUIFn<T> draw)
        {
            if (!SelectWidget())
                return false;
            if (!draw)
            {
                m_builder.Reject(m_property.m_name, "Custom Inspector widget requires a draw function");
                return false;
            }
            m_property.m_draw = draw;
            return true;
        }

        template<class Context>
        void SetContext(Context context)
        {
            // 実体の型が分かる登録時に破棄方法を決め、Property の所有権と組にする
            m_property.m_ctx = decltype(m_property.m_ctx){
                new Context(std::move(context)),
                [](void* ptr) { delete static_cast<Context*>(ptr); }
            };
        }

        template<class Value>
        void SetDefaultContext()
        {
            // 配列でも要素の入力状態を一つ持ち、描画関数が ImGui ID で操作中の要素を区別する
            if constexpr (std::same_as<Value, std::string>)
                SetContext(InspectorUI::InputTextContext{});
            else if constexpr (std::same_as<Value, Quaternion>)
                SetContext(InspectorUI::DragRotationContext{});
            else if constexpr (InspectorDetail::IsVector<Value>)
                SetDefaultContext<typename Value::value_type>();
        }

        template<class Value>
        static constexpr DrawUIFn<Value> DefaultDraw()
        {
            using namespace InspectorUI;
            if constexpr (std::same_as<Value, bool>)
                return Checkbox;
            else if constexpr (std::same_as<Value, std::string>)
                return InputText;
            else if constexpr (std::same_as<Value, std::int32_t>)
                return InputInt32;
            else if constexpr (std::same_as<Value, std::uint32_t>)
                return InputUInt32;
            else if constexpr (std::same_as<Value, float>)
                return DragFloat;
            else if constexpr (std::same_as<Value, Vector2>)
                return DragVector2;
            else if constexpr (std::same_as<Value, Vector3>)
                return DragVector3;
            else if constexpr (std::same_as<Value, Vector4>)
                return DragVector4;
            else if constexpr (std::same_as<Value, Quaternion>)
                return DragRotation;
            else if constexpr (std::same_as<Value, Color>)
                return InspectorUI::ColorRGBA;
            else if constexpr (InspectorDetail::IsVector<Value>)
            {
                using Element = typename Value::value_type;
                constexpr auto drawElement = DefaultDraw<Element>();
                if constexpr (drawElement != nullptr)
                    return Vector<Element, drawElement>;
            }
            return nullptr;
        }

        InspectorBuilder& m_builder;
        Hestia::Property<T>& m_property;
        bool m_widgetLocked = false;
        bool m_acceptsDragOptions = IsDraggable;
    };
}

#endif // _INSPECTOR_BUILDER_H_
