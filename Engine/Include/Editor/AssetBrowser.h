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
#include <string>
#include <vector>

#include "API/AssetTypes.h"
#include "Utility/Include/Math/Vector2.h"
#include "imgui.h"

namespace Hestia
{
    class AssetDB;
    class EditorCommandHistory;

    /// @brief ゲームと組み込みの Asset を閲覧し、ファイル操作を既存のキューに積む。
    class AssetBrowser
    {
    public:
        static constexpr const char* WINDOW_NAME = "Asset Browser";
        static constexpr const char* ASSET_PAYLOAD = "HESTIA_ASSET_GUID";
        static constexpr int ICON_CELL_SIZE = 64;
        static constexpr int ICON_COLUMNS = 4;
        static constexpr int ICON_ROWS = 2;

        void Draw(AssetDB& database, EditorCommandHistory& commands, bool editing, ImTextureRef iconAtlas);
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
        void DrawGrid(AssetDB& database, EditorCommandHistory& commands, ImTextureRef iconAtlas);
        void DrawTile(const Tile& tile, AssetDB& database, EditorCommandHistory& commands, ImTextureRef iconAtlas);
        void DrawNamePrompt(AssetDB& database, EditorCommandHistory& commands);
        void DirectoryDrop(const std::string& directory, AssetDB& database, EditorCommandHistory& commands);
        void RecordDropArea(ImVec2 min, ImVec2 max, std::string directory);

        float m_iconSize = 80.0f;
        Vector2 m_gridGap{ 4.0f, 4.0f };
        std::string m_currentDirectory = "Assets";
        std::map<std::string, std::vector<std::string>, std::less<>> m_children;
        std::vector<Tile> m_tiles;
        std::vector<DropArea> m_dropAreas;
        std::array<char, 128> m_search{};
        std::array<char, 256> m_name{};
        std::string m_selectedPath;
        std::string m_promptPath;
        AssetGuid m_renameGuid;
        AssetType m_filter = AssetType::None;
        std::size_t m_revision = 0;
        bool m_foldersDirty = true;
        bool m_listingDirty = true;
        bool m_scrollToTop = false;
        bool m_editing = false;
        bool m_mainViewport = false;
        bool m_openPrompt = false;
    };
}

#endif // _ASSET_BROWSER_H_
