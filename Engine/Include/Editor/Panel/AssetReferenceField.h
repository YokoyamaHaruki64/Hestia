/*=============================================================================

 File   : AssetReferenceField.h
 Desc   : Asset の参照欄とドラッグ＆ドロップを扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_REFERENCE_FIELD_H_
#define _ASSET_REFERENCE_FIELD_H_

#include "API/AssetTypes.h"

namespace Hestia
{
    class Editor;

    inline constexpr char ASSET_PAYLOAD[] = "HESTIA_ASSET_GUID";

    /// @brief 現在のドロップ先で指定の型に一致する Asset を受け取る
    AssetGuid AcceptAssetDrop(AssetType expected);
    /// @brief Asset の参照欄を描画し、型が合うドロップを GUID に反映する
    bool DrawAssetReference(AssetGuid& guid, AssetType expected, bool editable, bool clearable, Editor* editor = nullptr);
}

#endif // _ASSET_REFERENCE_FIELD_H_
