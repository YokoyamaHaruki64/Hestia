/*=============================================================================

 File   : MaterialCommands.h
 Desc   : Material の Property と Shader の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_COMMANDS_H_
#define _MATERIAL_COMMANDS_H_

#include <utility>

#include "API/AssetTypes.h"
#include "Asset/PropertyValues.h"
#include "Editor/Command/IEditorCommand.h"

namespace Hestia
{
    /// @brief Material の Shader と、その既定値から変えた値の組
    struct MaterialState
    {
        AssetGuid shader;
        PropertyValues values;

        bool operator==(const MaterialState&) const = default;
    };

    /// @brief 既存 Material の Shader と値を、編集の前後の組で入れ替える
    /// @note 組ごと戻すので、Shader を替えた後の Undo では、旧 Shader 固有の値も元に戻る
    class EditMaterialCmd final : public IEditorCommand
    {
    public:
        /// @param after 編集した後の状態。編集する前の状態は、最初の実行で記録する
        EditMaterialCmd(AssetGuid material, MaterialState after) : m_material(material), m_after(std::move(after)) {}

        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override { return Apply(m_after, m_before); }
        EditorCommandResult Redo() override { return Apply(m_before, m_after); }

        /// @brief 同じドラッグの続きの編集を、この 1 件にまとめる
        EditorCommandResult Continue(const EditMaterialCmd& next);
        bool HasChange() const { return m_before != m_after; }

    private:
        // Material が from のままのときだけ to へ替え、別の処理が変えた値を上書きしない
        EditorCommandResult Apply(const MaterialState& from, const MaterialState& to);

        AssetGuid m_material;
        MaterialState m_before;
        MaterialState m_after;
    };
}

#endif // _MATERIAL_COMMANDS_H_
