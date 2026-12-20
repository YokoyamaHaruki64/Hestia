/*=============================================================================

 File   : InspectorUI.h
 Desc   : Inspector の値型に対応する描画関数と設定

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_UI_H_
#define _INSPECTOR_UI_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "API/AssetTypes.h"
#include "Utility/Include/Color.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"
#include "imgui.h"

namespace Hestia
{
    class Editor;

    /// @brief Property の描画時と編集コマンド発行時に使う属性
    enum class InspectorItemFlags : std::uint32_t
    {
        None = 0,
        ReadOnly = 1,
    };

    /// @brief 編集不可の指定を含むか返す
    constexpr bool IsReadOnly(InspectorItemFlags flags) noexcept
    {
        return (std::to_underlying(flags) & std::to_underlying(InspectorItemFlags::ReadOnly)) != 0;
    }

    /// @brief 描画中の値の変更と入力操作の継続を示す
    struct InspectorEditState
    {
        bool changed = false;
        bool active = false;
    };

    /// @brief Property の編集用コピーを描画して変更する関数
    template<class T>
    using DrawUIFn = InspectorEditState (*)(const char* name, T& value, void* ctx, InspectorItemFlags flags);

    namespace InspectorUI
    {
        /// @brief 左側の名前欄と右側の 4 個の数値枠から成る Property 行の配置
        struct PropertyRowLayout
        {
            ImVec2 valuePosition{};
            float valueWidth = 0.0f;
            float cellWidth = 0.0f;
            float cellSpacing = 0.0f;
            bool editable = false;
        };

        /// @brief 文字列入力の確定前の値を、操作中の項目 ID とともに保持する
        struct InputTextContext
        {
            std::string buffer;
            ImGuiID itemId = 0;
        };

        /// @brief Drag の速度を指定する
        struct DragContext
        {
            float speed = 0.1f;
        };

        /// @brief 回転のドラッグ中に度数の Euler 角を保持する
        struct DragRotationContext
        {
            float speed = 0.1f;
            Vector3 eulerDegrees;
            ImGuiID itemId = 0;
            ImGuiID activeId = 0;
        };

        /// @brief 整数値に対応する選択肢を借用する。添字がそのまま値になる
        struct ComboContext
        {
            std::span<const char* const> choices;
        };

        /// @brief Slider の上下限を指定する。ベクトルでは各軸に同じ範囲を使う
        template<class T>
        struct SliderContext
        {
            T minimum{};
            T maximum{};
        };

        /// @brief ドロップを受け付ける Asset の型、解除可否、Material を開くための Editor を指定する
        struct DropAssetContext
        {
            AssetType expectedType = AssetType::None;
            bool clearable = true;
            Editor* editor = nullptr;
        };

        /// @brief 名前欄を描画し、値欄の位置と幅を返す
        PropertyRowLayout BeginPropertyRow(std::string_view name);
        /// @brief BeginPropertyRow で開始した ImGui 行を閉じる
        void EndPropertyRow();

        /// @brief 見出しと区切り線を描画する
        InspectorEditState Header(const char* name);

        /// @brief 真偽値をチェックボックスで編集する
        InspectorEditState Checkbox(const char* name, bool& value, void* ctx, InspectorItemFlags flags);
        /// @brief 文字列を Enter で確定する。ctx は InputTextContext を指す
        InspectorEditState InputText(const char* name, std::string& value, void* ctx, InspectorItemFlags flags);
        /// @brief 符号付き 32 ビット整数を直接入力する
        InspectorEditState InputInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags);
        /// @brief 符号なし 32 ビット整数を直接入力する
        InspectorEditState InputUInt32(const char* name, std::uint32_t& value, void* ctx, InspectorItemFlags flags);
        /// @brief ComboContext の選択肢から整数値を選ぶ
        InspectorEditState ComboInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags);

        /// @brief 浮動小数点数をドラッグで編集する。ctx は DragContext または nullptr
        InspectorEditState DragFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags);
        /// @brief 2 成分をドラッグで編集する。ctx は DragContext または nullptr
        InspectorEditState DragVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags);
        /// @brief 3 成分をドラッグで編集する。ctx は DragContext または nullptr
        InspectorEditState DragVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags);
        /// @brief 4 成分をドラッグで編集する。ctx は DragContext または nullptr
        InspectorEditState DragVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags);
        /// @brief 度数の Euler 角で回転を編集する。ctx は DragRotationContext を指す
        InspectorEditState DragRotation(const char* name, Quaternion& value, void* ctx, InspectorItemFlags flags);

        /// @brief 浮動小数点数をスライダーで編集する。ctx は SliderContext<float> を指す
        InspectorEditState SliderFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags);
        /// @brief 符号付き 32 ビット整数をスライダーで編集する。ctx は SliderContext<std::int32_t> を指す
        InspectorEditState SliderInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags);
        /// @brief 符号なし 32 ビット整数をスライダーで編集する。ctx は SliderContext<std::uint32_t> を指す
        InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, void* ctx, InspectorItemFlags flags);
        /// @brief 2 成分をスライダーで編集する。ctx は SliderContext<float> を指す
        InspectorEditState SliderVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags);
        /// @brief 3 成分をスライダーで編集する。ctx は SliderContext<float> を指す
        InspectorEditState SliderVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags);
        /// @brief 4 成分をスライダーで編集する。ctx は SliderContext<float> を指す
        InspectorEditState SliderVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags);

        /// @brief RGB を編集し、アルファ値を保持する
        InspectorEditState ColorRGB(const char* name, Color& value, void* ctx, InspectorItemFlags flags);
        /// @brief 3 成分のベクトルを RGB として編集する
        InspectorEditState ColorRGB(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags);
        /// @brief RGBA を編集する
        InspectorEditState ColorRGBA(const char* name, Color& value, void* ctx, InspectorItemFlags flags);
        /// @brief 4 成分のベクトルを RGBA として編集する
        InspectorEditState ColorRGBA(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags);

        /// @brief Asset の参照欄を描画する。ctx は DropAssetContext を指す
        InspectorEditState DropAsset(const char* name, AssetGuid& value, void* ctx, InspectorItemFlags flags);

        /// @brief 区間を帯、目盛り、範囲一覧で描画し、ドラッグした境界の両隣の重みを更新する
        /// @param rangeLabel 範囲一覧の各見出しに付ける名前。末尾に区間の添字を表示する
        /// @pre weights は合計1に正規化済み。unit は目盛りに付ける単位。単位なしの場合は空文字列
        InspectorEditState Split(const char* name, std::span<float> weights, float minimum,
            float maximum, const char* unit, InspectorItemFlags flags, const char* rangeLabel = "Split");

        /// @brief 配列を添字順に描画し、変更された要素を編集用配列へ反映する
        /// @param ctx 全要素で共用し、DrawElement にそのまま渡す設定
        /// @note 要素の描画は添字で分けられた ImGui ID スコープで呼ばれる
        template<class T, DrawUIFn<T> DrawElement>
        InspectorEditState Vector(const char* name, std::vector<T>& value, void* ctx, InspectorItemFlags flags)
        {
            // 見出しは値欄を持たず、各要素が自身の入力行を描く
            ImGui::TextUnformatted(name);

            // 型付きの編集値を要素ごとに渡し、変更のあった添字だけを書き戻す
            InspectorEditState state;
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                char label[32];
                std::snprintf(label, sizeof(label), "[%zu]", index);
                ImGui::PushID(label);
                T element = value[index];
                const auto edit = DrawElement(label, element, ctx, flags);
                ImGui::PopID();

                if (edit.changed)
                    value[index] = std::move(element);
                state.changed |= edit.changed;
                state.active |= edit.active;
            }
            return state;
        }
    }
}

#endif // _INSPECTOR_UI_H_
