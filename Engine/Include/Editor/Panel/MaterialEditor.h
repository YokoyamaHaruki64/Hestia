/*=============================================================================

 File   : MaterialEditor.h
 Desc   : 独立した Material Asset の表示と編集要求を扱う。

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _MATERIAL_EDITOR_H_
#define _MATERIAL_EDITOR_H_

#include <cstddef>
#include <optional>

#include "API/AssetTypes.h"
#include "API/MaterialPropertyValue.h"
#include "Editor/Panel/EditorWindow.h"

namespace Hestia
{
    class AssetDB;
    class EditorCommandHistory;
    class Material;

    /// @brief フォーカスと独立して、編集中の Material を GUID で保持する
    class MaterialEditor final : public EditorWindow
    {
    public:
        MaterialEditor() : EditorWindow(EditorWindowKind::MaterialEditor, "Material Editor") {}

        /// @brief 次の描画で対象を切り替え、既存のドックを前面に出す
        void RequestOpen(AssetGuid guid) { m_openRequest = guid; }
        /// @brief 現在の Material を読み、入力結果をコマンドとして発行する
        void Draw(const AssetDB& database, EditorCommandHistory& commands, bool editing);

    private:
        void DrawProperties(const Material& material, EditorCommandHistory& commands, bool editable);

        AssetGuid m_material;
        std::optional<AssetGuid> m_openRequest;
        MaterialPropertyID m_dragProperty = 0;          // ドラッグ中の Property
        std::size_t m_dragId = 0;                       // ドラッグ中の変更をまとめる履歴の番号。0 はドラッグなし
        bool m_raiseViewportPending = false;
    };
}

#endif // _MATERIAL_EDITOR_H_
