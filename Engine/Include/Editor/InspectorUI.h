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
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "API/AssetTypes.h"
#include "API/EntityHandle.h"
#include "Utility/Include/Color.h"
#include "Utility/Include/Math/Matrix3x3.h"
#include "Utility/Include/Math/Matrix4x4.h"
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

    /// @brief Property の編集用コピーを描画して変更する関数。描画中の Entity を受け取る
    /// @note Builder がウィジェットの種類ごとの値（範囲・速さなど）と入力の途中の状態を覚えた lambda を作って保存する
    template<class T>
    using DrawUIFn = std::function<InspectorEditState(EntityHandle entity, const char* name, T& value, InspectorItemFlags flags)>;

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
        struct InputTextState
        {
            std::string buffer;
            ImGuiID itemId = 0;
        };

        /// @brief 回転のドラッグ中に度数の Euler 角を保持する
        struct DragRotationState
        {
            Vector3 eulerDegrees;
            ImGuiID itemId = 0;
            ImGuiID activeId = 0;
        };
        /// @brief 名前欄を描画し、値欄の位置と幅を返す
        PropertyRowLayout BeginPropertyRow(std::string_view name);
        /// @brief BeginPropertyRow で開始した ImGui 行を閉じる
        void EndPropertyRow();

        /// @brief 見出しと区切り線を描画する
        InspectorEditState Header(const char* name);

        /// @brief 真偽値をチェックボックスで編集する
        InspectorEditState Checkbox(const char* name, bool& value, InspectorItemFlags flags);
        /// @brief 文字列を Enter で確定する。state は同じ欄の描画の間で保持する
        InspectorEditState InputText(const char* name, std::string& value, InputTextState& state, InspectorItemFlags flags);
        /// @brief 符号付き 32 ビット整数を直接入力する
        InspectorEditState InputInt32(const char* name, std::int32_t& value, InspectorItemFlags flags);
        /// @brief 符号なし 32 ビット整数を直接入力する
        InspectorEditState InputUInt32(const char* name, std::uint32_t& value, InspectorItemFlags flags);
        /// @brief 選択肢から整数値を選ぶ。添字がそのまま値になる
        InspectorEditState ComboInt32(const char* name, std::int32_t& value, std::span<const char* const> choices,
            InspectorItemFlags flags);

        /// @brief 符号付き 32 ビット整数をドラッグで編集する
        InspectorEditState DragInt32(const char* name, std::int32_t& value, InspectorItemFlags flags);
        /// @brief 符号付き 64 ビット整数をドラッグで編集する
        InspectorEditState DragInt64(const char* name, std::int64_t& value, InspectorItemFlags flags);
        /// @brief 符号なし 64 ビット整数をドラッグで編集する
        InspectorEditState DragUInt64(const char* name, std::uint64_t& value, InspectorItemFlags flags);
        /// @brief 倍精度の浮動小数点数をドラッグで編集する
        InspectorEditState DragDouble(const char* name, double& value, double speed, InspectorItemFlags flags);
        /// @brief 3x3 行列を行ごとの数値枠で編集する。1 行目にだけ名前を出す
        InspectorEditState DragMatrix(const char* name, Matrix3x3& value, float speed, InspectorItemFlags flags);
        /// @brief 4x4 行列を行ごとの数値枠で編集する。1 行目にだけ名前を出す
        InspectorEditState DragMatrix(const char* name, Matrix4x4& value, float speed, InspectorItemFlags flags);
        /// @brief 浮動小数点数をドラッグで編集する
        InspectorEditState DragFloat(const char* name, float& value, float speed, InspectorItemFlags flags);
        /// @brief 2 成分をドラッグで編集する
        InspectorEditState DragVector2(const char* name, Vector2& value, float speed, InspectorItemFlags flags);
        /// @brief 3 成分をドラッグで編集する
        InspectorEditState DragVector3(const char* name, Vector3& value, float speed, InspectorItemFlags flags);
        /// @brief 4 成分をドラッグで編集する
        InspectorEditState DragVector4(const char* name, Vector4& value, float speed, InspectorItemFlags flags);
        /// @brief 度数の Euler 角で回転を編集する。state は同じ欄の描画の間で保持する
        InspectorEditState DragRotation(const char* name, Quaternion& value, DragRotationState& state, float speed,
            InspectorItemFlags flags);

        /// @brief 浮動小数点数をスライダーで編集する
        InspectorEditState SliderFloat(const char* name, float& value, float minimum, float maximum, InspectorItemFlags flags);
        /// @brief 符号付き 32 ビット整数をスライダーで編集する
        InspectorEditState SliderInt32(const char* name, std::int32_t& value, std::int32_t minimum, std::int32_t maximum,
            InspectorItemFlags flags);
        /// @brief 符号なし 32 ビット整数をスライダーで編集する
        InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, std::uint32_t minimum, std::uint32_t maximum,
            InspectorItemFlags flags);
        /// @brief 2 成分をスライダーで編集する。全軸に同じ範囲を使う
        InspectorEditState SliderVector2(const char* name, Vector2& value, float minimum, float maximum, InspectorItemFlags flags);
        /// @brief 3 成分をスライダーで編集する。全軸に同じ範囲を使う
        InspectorEditState SliderVector3(const char* name, Vector3& value, float minimum, float maximum, InspectorItemFlags flags);
        /// @brief 4 成分をスライダーで編集する。全軸に同じ範囲を使う
        InspectorEditState SliderVector4(const char* name, Vector4& value, float minimum, float maximum, InspectorItemFlags flags);

        /// @brief リニアの色を sRGB の見た目で編集し、アルファ値を保持する
        InspectorEditState ColorRGB(const char* name, Color& value, InspectorItemFlags flags);
        /// @brief 3 成分のベクトルを RGB として編集する
        InspectorEditState ColorRGB(const char* name, Vector3& value, InspectorItemFlags flags);
        /// @brief リニアの色を sRGB の見た目で編集する。アルファは変換しない
        InspectorEditState ColorRGBA(const char* name, Color& value, InspectorItemFlags flags);
        /// @brief 光る色を、色と段数の 2 行で編集する
        InspectorEditState ColorHDR(const char* name, HDRColor& value, InspectorItemFlags flags);
        /// @brief 4 成分のベクトルを RGBA として編集する
        InspectorEditState ColorRGBA(const char* name, Vector4& value, InspectorItemFlags flags);

        /// @brief Asset の参照欄を描画する。参照は解除でき、Material は editor から開ける（editor は省略可）
        InspectorEditState DropAsset(const char* name, AssetGuid& value, AssetType expectedType, Editor* editor,
            InspectorItemFlags flags);

        /// @brief 区間を帯、目盛り、範囲一覧で描画し、ドラッグした境界の両隣の重みを更新する
        /// @param rangeLabel 範囲一覧の各見出しに付ける名前。末尾に区間の添字を表示する
        /// @pre weights は合計1に正規化済み。unit は目盛りに付ける単位。単位なしの場合は空文字列
        InspectorEditState Split(const char* name, std::span<float> weights, float minimum,
            float maximum, const char* unit, InspectorItemFlags flags, const char* rangeLabel = "Split");

        /// @brief 配列を添字順に描画し、変更された要素を編集用配列へ反映する
        /// @param drawElement 要素を描く関数（label, 要素の参照）。全要素で共用する
        /// @note 要素の描画は添字で分けられた ImGui ID スコープで呼ばれる
        template<class T, class DrawElement>
        InspectorEditState Vector(const char* name, std::vector<T>& value, DrawElement&& drawElement)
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
                const auto edit = drawElement(label, element);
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
