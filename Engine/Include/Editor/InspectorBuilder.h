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
#include <span>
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

    namespace InspectorDetail
    {
        // ドラッグの描画を作る。回転は操作中の Euler 角を lambda の状態に持つ
        template<class T>
        DrawUIFn<T> MakeDrag(float speed)
        {
            using namespace InspectorUI;
            if constexpr (std::same_as<T, Quaternion>)
                return [speed, state = DragRotationState{}](EntityHandle, const char* name, T& value, InspectorItemFlags flags) mutable
                {
                    return DragRotation(name, value, state, speed, flags);
                };
            else
                return [speed](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    if constexpr (std::same_as<T, float>)
                        return DragFloat(name, value, speed, flags);
                    else if constexpr (std::same_as<T, Vector2>)
                        return DragVector2(name, value, speed, flags);
                    else if constexpr (std::same_as<T, Vector3>)
                        return DragVector3(name, value, speed, flags);
                    else
                        return DragVector4(name, value, speed, flags);
                };
        }
    }

    /// @brief 直前に宣言した一つの Property に、型付きの設定を追加する
    /// @note ウィジェットを選ぶ呼び出し（Drag・Slider・Combo・Color・DropAsset・Custom）は 1 回だけ。2 回選ぶと定義エラーにする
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
            m_property.m_access.getter = getter;
            return *this;
        }

        /// @brief Setter を指定する
        InspectorPropertyBuilder& Setter(bool (*setter)(EntityHandle, const T&))
        {
            m_property.m_access.setter = setter;
            return *this;
        }

        /// @brief 値の編集を無効にする
        InspectorPropertyBuilder& ReadOnly()
        {
            m_property.m_flags = static_cast<InspectorItemFlags>(std::to_underlying(m_property.m_flags) |
                std::to_underlying(InspectorItemFlags::ReadOnly));
            return *this;
        }

        /// @brief ドラッグで編集する。速さを省略した場合は 0.1
        InspectorPropertyBuilder& Drag(float speed = 0.1f) requires IsDraggable
        {
            if (SelectWidget())
                m_property.m_draw = InspectorDetail::MakeDrag<T>(speed);
            return *this;
        }

        /// @brief 値型に対応する Slider を選び、上下限を指定する。ベクトルでは全軸に同じ範囲を使う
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

            m_property.m_draw = [minimum, maximum](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
            {
                using namespace InspectorUI;
                if constexpr (std::same_as<T, float>)
                    return SliderFloat(name, value, minimum, maximum, flags);
                else if constexpr (std::same_as<T, std::int32_t>)
                    return SliderInt32(name, value, minimum, maximum, flags);
                else if constexpr (std::same_as<T, std::uint32_t>)
                    return SliderUInt32(name, value, minimum, maximum, flags);
                else if constexpr (std::same_as<T, Vector2>)
                    return SliderVector2(name, value, minimum, maximum, flags);
                else if constexpr (std::same_as<T, Vector3>)
                    return SliderVector3(name, value, minimum, maximum, flags);
                else
                    return SliderVector4(name, value, minimum, maximum, flags);
            };
            return *this;
        }

        /// @brief 整数値を選択肢から選ぶ。添字がそのまま値になる。選択肢は Layout の寿命中に借用する
        InspectorPropertyBuilder& Combo(std::span<const char* const> choices) requires std::same_as<T, std::int32_t>
        {
            if (SelectWidget())
                m_property.m_draw = [choices](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    return InspectorUI::ComboInt32(name, value, choices, flags);
                };
            return *this;
        }

        /// @brief RGB のみ編集する
        InspectorPropertyBuilder& ColorRGB() requires (std::same_as<T, Color> || std::same_as<T, Vector3>)
        {
            if (SelectWidget())
                m_property.m_draw = [](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    return InspectorUI::ColorRGB(name, value, flags);
                };
            return *this;
        }

        /// @brief RGBA を編集する
        InspectorPropertyBuilder& ColorRGBA() requires (std::same_as<T, Color> || std::same_as<T, Vector4>)
        {
            if (SelectWidget())
                m_property.m_draw = [](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    return InspectorUI::ColorRGBA(name, value, flags);
                };
            return *this;
        }

        /// @brief 単一の GUID または GUID 配列の要素に、指定した型の Asset ドロップを使う
        InspectorPropertyBuilder& DropAsset(AssetType expectedType)
            requires (std::same_as<T, AssetGuid> || std::same_as<T, std::vector<AssetGuid>>)
        {
            if (!SelectWidget())
                return *this;

            // 配列でも同じ単体ウィジェットと Asset 種別を使う。Material を開く Editor は Builder から借りる
            const auto drawElement = [expectedType, editor = m_builder.m_editor](const char* name, AssetGuid& value,
                InspectorItemFlags flags)
            {
                return InspectorUI::DropAsset(name, value, expectedType, editor, flags);
            };
            if constexpr (std::same_as<T, AssetGuid>)
                m_property.m_draw = [drawElement](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    return drawElement(name, value, flags);
                };
            else
                m_property.m_draw = [drawElement](EntityHandle, const char* name, T& value, InspectorItemFlags flags)
                {
                    return InspectorUI::Vector(name, value, [&](const char* label, AssetGuid& element)
                    {
                        return drawElement(label, element, flags);
                    });
                };
            return *this;
        }

        /// @brief 専用の描画を登録する。必要な状態は lambda に持たせ、Entity は引数で受け取る
        InspectorPropertyBuilder& Custom(DrawUIFn<T> draw)
        {
            if (!SelectWidget())
                return *this;
            if (!draw)
            {
                m_builder.Reject(m_property.m_name, "Custom Inspector widget requires a draw function");
                return *this;
            }
            m_property.m_draw = std::move(draw);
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
        }

        // ウィジェットを選ぶのは 1 回だけにする
        bool SelectWidget()
        {
            if (m_widgetSelected)
            {
                m_builder.Reject(m_property.m_name, "Select the Inspector widget only once");
                return false;
            }
            m_widgetSelected = true;
            return true;
        }

        // 値型ごとの既定のウィジェット。配列は要素の既定のウィジェットを添字順に使う
        template<class Value>
        static DrawUIFn<Value> DefaultDraw()
        {
            using namespace InspectorUI;
            if constexpr (std::same_as<Value, bool>)
                return [](EntityHandle, const char* name, Value& value, InspectorItemFlags flags) { return Checkbox(name, value, flags); };
            else if constexpr (std::same_as<Value, std::string>)
                return [state = InputTextState{}](EntityHandle, const char* name, Value& value, InspectorItemFlags flags) mutable
                {
                    return InputText(name, value, state, flags);
                };
            else if constexpr (std::same_as<Value, std::int32_t>)
                return [](EntityHandle, const char* name, Value& value, InspectorItemFlags flags) { return InputInt32(name, value, flags); };
            else if constexpr (std::same_as<Value, std::uint32_t>)
                return [](EntityHandle, const char* name, Value& value, InspectorItemFlags flags) { return InputUInt32(name, value, flags); };
            else if constexpr (std::same_as<Value, float>)
                return InspectorDetail::MakeDrag<float>(0.01f);
            else if constexpr (std::same_as<Value, Vector2> || std::same_as<Value, Vector3> ||
                std::same_as<Value, Vector4> || std::same_as<Value, Quaternion>)
                return InspectorDetail::MakeDrag<Value>(0.1f);
            else if constexpr (std::same_as<Value, Color>)
                return [](EntityHandle, const char* name, Value& value, InspectorItemFlags flags)
                {
                    return InspectorUI::ColorRGBA(name, value, flags);
                };
            else if constexpr (std::same_as<Value, HDRColor>)
                return [](EntityHandle, const char* name, Value& value, InspectorItemFlags flags)
                {
                    return InspectorUI::ColorHDR(name, value, flags);
                };
            else if constexpr (InspectorDetail::IsVector<Value>)
            {
                // 全要素で 1 つの描画（入力の途中の状態を含む）を共用し、ImGui ID で操作中の要素を区別する
                using Element = typename Value::value_type;
                auto drawElement = DefaultDraw<Element>();
                if (!drawElement)
                    return {};
                return [drawElement](EntityHandle entity, const char* name, Value& value, InspectorItemFlags flags) mutable
                {
                    return Vector(name, value, [&](const char* label, Element& element)
                    {
                        return drawElement(entity, label, element, flags);
                    });
                };
            }
            else
                return {};
        }

        InspectorBuilder& m_builder;
        Hestia::Property<T>& m_property;
        bool m_widgetSelected = false;
    };
}

#endif // _INSPECTOR_BUILDER_H_
