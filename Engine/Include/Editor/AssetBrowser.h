/*=============================================================================

 File   : AssetBrowser.h
 Desc   : Asset Browser の現在地、一覧、ドロップ先を管理する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_BROWSER_H_
#define _ASSET_BROWSER_H_

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "API/AssetTypes.h"
#include "Editor/EditorCommands.h"
#include "Editor/EditorWindow.h"
#include "Utility/Include/Math/Vector2.h"
#include "imgui.h"

namespace Hestia
{
    class AssetDB;
    class Editor;
    class EditorCommandHistory;

    /// @brief ゲームと組み込みの Asset を閲覧し、ファイル操作を既存のキューに積む。
    class AssetBrowser final : public EditorWindow
    {
    public:
        static constexpr const char* WINDOW_NAME = "Asset Browser";
        static constexpr const char* ASSET_PAYLOAD = "HESTIA_ASSET_GUID";
        static constexpr int ICON_CELL_SIZE = 64;
        static constexpr int ICON_COLUMNS = 4;
        static constexpr int ICON_ROWS = 2;

        struct DeleteRequest
        {
            std::string m_path;
            bool m_folder;
            std::unique_ptr<IEditorCommand> m_command;
        };

        AssetBrowser() : EditorWindow(EditorWindowKind::AssetBrowser, WINDOW_NAME) {}

        void Draw(Editor& editor, AssetDB& database, EditorCommandHistory& commands, bool editing, ImTextureRef iconAtlas);
        void ResetSelection();
        /// @brief Asset タイルからドラッグを始められる間は true
        bool IsHoldingAssetTile() const noexcept { return m_holdingAssetTile; }
        /// @brief 選択した項目のインライン改名を始める
        void RenameSelection();
        /// @brief 選択した項目の削除確認を予約する
        void DeleteSelection(AssetDB& database);
        std::optional<DeleteRequest> TakeDeleteRequest();
        /// @brief メイン HWND のドロップ座標を前回描画したドロップ先と照合する。
        void AcceptExplorerDrop(ImVec2 position, std::vector<std::filesystem::path> sources,
            AssetDB& database, EditorCommandHistory& commands);

    private:
        struct Tile
        {
            std::string m_path;
            AssetGuid m_guid;
            AssetType m_type = AssetType::None;
        };

        struct DropArea
        {
            ImVec2 m_min;
            ImVec2 m_max;
            std::string m_directory;
        };

        void ReloadDirectories(const AssetDB& database);
        void NavigateTo(const std::string& directory);
        void UpdateDirectory(const AssetDB& database);
        void DrawNavigation();
        void DrawTree(const std::string& directory, AssetDB& database, EditorCommandHistory& commands);
        void DrawGrid(Editor& editor, AssetDB& database, EditorCommandHistory& commands, ImTextureRef iconAtlas);
        void DrawTile(Editor& editor, const Tile& tile, AssetDB& database, EditorCommandHistory& commands,
            ImTextureRef iconAtlas);
        void OnStateChanged(EditorWindowState state) override;
        bool IsSelected(const Tile& tile) const;
        const Tile* GetEditableSelection() const;
        void Select(const Tile& tile);
        void BeginRename(const Tile& tile);
        void DrawRename(const Tile& tile, AssetDB& database, EditorCommandHistory& commands);
        void CreateFolder(AssetDB& database, EditorCommandHistory& commands);
        void RequestDelete(const Tile& tile, AssetDB& database);
        void DirectoryDrop(const std::string& directory, AssetDB& database, EditorCommandHistory& commands);
        void RecordDropArea(ImVec2 min, ImVec2 max, std::string directory);

        float m_iconSize = 80.0f;
        Vector2 m_gridGap{ 4.0f, 4.0f };
        std::string m_currentDirectory = "Assets";
        std::map<std::string, std::vector<std::string>, std::less<>> m_children;
        std::vector<Tile> m_tiles;
        std::vector<DropArea> m_dropAreas;
        std::array<char, 128> m_search{};
        std::array<char, 1024> m_name{};
        std::variant<std::monostate, AssetGuid, std::string> m_selection;
        std::optional<DeleteRequest> m_deleteRequest;
        std::string m_createdFolder;
        AssetType m_filter = AssetType::None;
        std::size_t m_revision = 0;
        bool m_foldersDirty = true;
        bool m_listingDirty = true;
        bool m_scrollToTop = false;
        bool m_editing = false;
        bool m_holdingAssetTile = false;
        bool m_mainViewport = false;
        bool m_renaming = false;
        bool m_focusName = false;
    };
}

#endif // _ASSET_BROWSER_H_
