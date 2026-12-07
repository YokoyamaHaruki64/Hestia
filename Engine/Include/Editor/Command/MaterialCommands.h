/*=============================================================================

 File   : MaterialCommands.h
 Desc   : Material の Property と Shader の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_COMMANDS_H_
#define _MATERIAL_COMMANDS_H_

#include <optional>
#include <vector>

#include "API/AssetTypes.h"
#include "API/MaterialPropertyValue.h"
#include "Editor/Command/IEditorCommand.h"

namespace Hestia
{
    /// @brief 既存 Material の型付き Property を設定する
    class SetMaterialPropertyCmd final : public IEditorCommand
    {
    public:
        SetMaterialPropertyCmd(AssetGuid material, MaterialPropertyID property, MaterialPropertyValue value);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        friend class EditorCommandHistory;
        EditorCommandResult Apply(const MaterialPropertyValue& value, const MaterialPropertyValue* expected);
        EditorCommandResult Continue(const SetMaterialPropertyCmd& next);
        bool HasChange() const;

        AssetGuid m_material;
        MaterialPropertyID m_property;
        MaterialPropertyValue m_after;
        std::optional<MaterialPropertyValue> m_before;
        AssetGuid m_shader;
    };

    /// @brief Shader を差し替え、Undo で旧 Shader 固有の値も復元する
    class SetMaterialShaderCmd final : public IEditorCommand
    {
    public:
        SetMaterialShaderCmd(AssetGuid material, AssetGuid shader);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        friend class EditorCommandHistory;
        EditorCommandResult Apply(AssetGuid target, AssetGuid expected, bool restore);

        AssetGuid m_material;
        AssetGuid m_before;
        AssetGuid m_after;
        std::vector<MaterialPropertyValue> m_previousValues;
    };
}

#endif // _MATERIAL_COMMANDS_H_
