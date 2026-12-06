/*=============================================================================

 File   : AssetBrowser.cpp
 Desc   : Asset の閲覧、ファイル操作、他ウィンドウへのドラッグを描画する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/AssetBrowser.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>
#include <ranges>

#include "imgui_internal.h"
#include "Asset/AssetDB.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/AssetBrowserCommands.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Editor/Editor.h"
#include "Log/Logger.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

namespace Hestia
{
    namespace
    {
        struct TileStyle
        {
            AssetType m_type;
            const char* m_label;
        };

        // 上段左から下段右まで、PNG のセル順と揃える
        constexpr TileStyle STYLES[] = {
            { AssetType::None, "Folder" },
            { AssetType::Mesh, "Mesh" },
            { AssetType::Material, "Material" },
            { AssetType::Texture, "Texture" },
            { AssetType::MaterialShader, "Shader" },
            { AssetType::Prefab, "Prefab" },
            { AssetType::Scene, "Scene" },
            { AssetType::Script, "Script" },
        };
        static_assert(std::size(STYLES) == AssetBrowser::ICON_COLUMNS * AssetBrowser::ICON_ROWS);

        std::string_view FileName(std::string_view path)
        {
            const auto slash = path.find_last_of('/');
            return slash == std::string_view::npos ? path : path.substr(slash + 1);
        }

        std::string_view Parent(std::string_view path)
        {
            const auto slash = path.find_last_of('/');
            return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
        }

        bool GameDirectory(std::string_view directory)
        {
            return directory == "Assets" || directory.starts_with("Assets/");
        }

        std::string GameRelative(std::string_view directory)
        {
            return directory == "Assets" ? "." : std::string(directory.substr(7));
        }
    }

    void AssetBrowser::ReloadDirectories(const AssetDB& database)
    {
        // 表示上の二つのルートと、物理フォルダを同じツリー索引へまとめる
        m_children.clear();
        const auto add = [&](const char* name, const std::filesystem::path& root)
        {
            if (root.empty())
                return;
            std::vector<std::filesystem::path> directories;
            if (!WinFileSystem::ListDirectories(root, directories))
                return;
            for (const auto& path : directories)
            {
                auto directory = PathToUtf8(std::filesystem::path(name) / path);
                m_children[std::string(Parent(directory))].push_back(std::move(directory));
            }
        };
        add("Assets", database.SourcePath("."));
        add("Builtin", database.GetBuiltinRoot());
        for (auto& [parent, children] : m_children)
            std::ranges::sort(children);

        // フォルダ作成の Undo などで現在地が消えた場合は、手前のフォルダを表示する
        auto directory = m_currentDirectory;
        for (auto parent = Parent(directory); !parent.empty(); parent = Parent(directory))
        {
            const auto found = m_children.find(parent);
            if (found != m_children.end() && std::ranges::binary_search(found->second, directory))
                break;
            directory = parent;
        }
        NavigateTo(directory);
        m_foldersDirty = false;
        m_listingDirty = true;
    }

    void AssetBrowser::NavigateTo(const std::string& directory)
    {
        if (m_currentDirectory == directory)
            return;

        m_currentDirectory = directory;
        m_search.fill(0);
        ResetSelection();
        m_listingDirty = true;
        m_scrollToTop = true;
    }

    void AssetBrowser::UpdateDirectory(const AssetDB& database)
    {
        // 通常は直下のフォルダと Asset を、検索中は現在地以下の Asset を表示する
        m_tiles.clear();
        const auto search = ToLowerAscii(m_search.data());
        if (search.empty())
        {
            if (const auto found = m_children.find(m_currentDirectory); found != m_children.end())
            {
                for (const auto& directory : found->second)
                    m_tiles.push_back({ directory });
            }
        }
        const auto treePrefix = m_currentDirectory + '/';
        auto assets = std::vector<Tile>{};
        for (const auto& [guid, info] : database.GetEntries())
        {
            if (m_filter != AssetType::None && m_filter != info.m_type)
                continue;
            auto path = std::string(info.m_builtin ? "Builtin/" : "Assets/") + info.m_path;
            if (search.empty() ? Parent(path) == m_currentDirectory :
                path.starts_with(treePrefix) && ToLowerAscii(info.m_path).find(search) != std::string::npos)
                assets.push_back({ std::move(path), guid, info.m_type });
        }
        std::ranges::sort(assets, {}, &Tile::m_path);
        m_tiles.insert(m_tiles.end(), std::make_move_iterator(assets.begin()), std::make_move_iterator(assets.end()));
        if (m_renaming && std::ranges::none_of(m_tiles, [this](const Tile& tile) { return IsSelected(tile); }))
        {
            m_renaming = false;
            m_focusName = false;
        }
        m_listingDirty = false;
    }

    void AssetBrowser::Draw(Editor& editor, AssetDB& database, EditorCommandHistory& commands, bool editing,
        ImTextureRef iconAtlas)
    {
        m_dropAreas.clear();
        m_holdingAssetTile = false;
        m_editing = editing;
        if (m_revision != database.GetRevision())
        {
            m_revision = database.GetRevision();
            m_foldersDirty = true;
        }
        if (m_foldersDirty)
            ReloadDirectories(database);

        if (Begin())
        {
            // 作成コマンドが成功した次の描画で、新しいタイルの名前欄を開く
            const auto created = std::exchange(m_createdFolder, {});
            if (!created.empty() && GetState() == EditorWindowState::Select)
            {
                const auto path = "Assets/" + created;
                if (Parent(path) == m_currentDirectory)
                {
                    m_search.fill(0);
                    m_listingDirty = true;
                    BeginRename({ path });
                }
            }
            m_mainViewport = ImGui::GetWindowViewport() == ImGui::GetMainViewport();
            DrawNavigation();
            if (ImGui::BeginChild("Folders", { 182.0f, 0.0f }, ImGuiChildFlags_Borders))
            {
                DrawTree("Assets", database, commands);
                DrawTree("Builtin", database, commands);
            }
            ImGui::EndChild();
            ImGui::SameLine();
            if (m_listingDirty)
                UpdateDirectory(database);
            if (ImGui::BeginChild("Assets Grid"))
                DrawGrid(editor, database, commands, iconAtlas);
            ImGui::EndChild();
        }
        ImGui::End();
    }

    void AssetBrowser::DrawNavigation()
    {
        // パンくずをクリックしたときもツリーから移動したときと同じ状態更新を使う
        const auto directory = m_currentDirectory;
        for (std::size_t first = 0;;)
        {
            const auto last = directory.find('/', first);
            const auto label = directory.substr(first, last - first);
            if (last == std::string::npos)
            {
                ImGui::TextUnformatted(label.c_str());
                break;
            }
            ImGui::PushID(static_cast<int>(first));
            if (ImGui::TextLink(label.c_str()))
                NavigateTo(directory.substr(0, last));
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::TextUnformatted("/");
            ImGui::SameLine();
            first = last + 1;
        }

        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::InputTextWithHint("##Search", "Search assets", m_search.data(), m_search.size()))
            m_listingDirty = true;
        ImGui::SameLine();
        const auto selected = std::ranges::find(STYLES, m_filter, &TileStyle::m_type);
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::BeginCombo("##AssetType", m_filter == AssetType::None ? "All types" : selected->m_label))
        {
            for (const auto& style : STYLES)
            {
                if (ImGui::Selectable(style.m_type == AssetType::None ? "All types" : style.m_label,
                    style.m_type == m_filter))
                {
                    m_filter = style.m_type;
                    m_listingDirty = true;
                }
            }
            ImGui::EndCombo();
        }
    }

    void AssetBrowser::DrawTree(const std::string& directory, AssetDB& database, EditorCommandHistory& commands)
    {
        const auto children = m_children.find(directory);
        const bool hasChildren = children != m_children.end() && !children->second.empty();
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (!hasChildren)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (directory == m_currentDirectory)
            flags |= ImGuiTreeNodeFlags_Selected;
        if (hasChildren && m_currentDirectory.starts_with(directory + '/'))
            ImGui::SetNextItemOpen(true, m_scrollToTop ? ImGuiCond_Always : ImGuiCond_Once);

        const auto name = FileName(directory);
        const bool open = ImGui::TreeNodeEx(directory.c_str(), flags, "%.*s", static_cast<int>(name.size()), name.data());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            NavigateTo(directory);
        DirectoryDrop(directory, database, commands);

        if (open && hasChildren)
        {
            for (const auto& child : children->second)
                DrawTree(child, database, commands);
            ImGui::TreePop();
        }
    }

    void AssetBrowser::DrawGrid(Editor& editor, AssetDB& database, EditorCommandHistory& commands, ImTextureRef iconAtlas)
    {
        if (m_scrollToTop)
        {
            ImGui::SetScrollY(0.0f);
            m_scrollToTop = false;
        }

        // 余白を現在地へのドロップ先にし、個々のタイルをより優先する
        const auto min = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        if (m_mainViewport && m_editing && GameDirectory(m_currentDirectory))
            RecordDropArea(min, { min.x + size.x, min.y + size.y }, m_currentDirectory);

        // 最後の列には後ろの間隔が不要で、セル間には両側の余白が入る
        const float columnStep = m_iconSize + m_gridGap.x;
        const int columns = std::clamp(static_cast<int>((size.x + m_gridGap.x) / columnStep), 1, 64);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2{ m_gridGap.x * 0.5f, m_gridGap.y * 0.5f });
        if (ImGui::BeginTable("Tiles", columns,
            ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoPadOuterX))
        {
            for (int i = 0; i < columns; ++i)
                ImGui::TableSetupColumn("##Tile", ImGuiTableColumnFlags_WidthFixed, m_iconSize);
            for (const auto& tile : m_tiles)
            {
                ImGui::TableNextColumn();
                DrawTile(editor, tile, database, commands, iconAtlas);
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();

        if (m_editing && GameDirectory(m_currentDirectory) &&
            ImGui::BeginPopupContextWindow("Grid Menu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Create Folder"))
                CreateFolder(database, commands);
            ImGui::EndPopup();
        }
    }

    void AssetBrowser::DrawTile(Editor& editor, const Tile& tile, AssetDB& database, EditorCommandHistory& commands,
        ImTextureRef iconAtlas)
    {
        // 内部ドロップには DB から再解決できる GUID だけを渡す
        ImGui::PushID(tile.m_path.c_str());
        const auto name = FileName(tile.m_path);
        const bool folder = !tile.m_guid;
        const bool selected = IsSelected(tile);
        const bool renaming = selected && m_renaming;
        const float tileHeight = m_iconSize + ImGui::GetTextLineHeightWithSpacing();
        if (ImGui::InvisibleButton("##Tile", { m_iconSize, renaming ? m_iconSize : tileHeight }))
            Select(tile);
        if (!folder && ImGui::IsItemActive())
            m_holdingAssetTile = true;
        if (!renaming && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            if (folder)
                NavigateTo(tile.m_path);
            else if (tile.m_type == AssetType::Material)
                editor.OpenMaterial(tile.m_guid);
        }
        if (tile.m_guid && ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(ASSET_PAYLOAD, &tile.m_guid, sizeof(tile.m_guid));
            ImGui::TextUnformatted(name.data(), name.data() + name.size());
            ImGui::EndDragDropSource();
        }

        // 選択背景を描いてから、種類に対応するアトラスのセルを中央に置く
        const auto min = ImGui::GetItemRectMin();
        const ImVec2 max{ min.x + m_iconSize, min.y + tileHeight };
        auto* draw = ImGui::GetWindowDrawList();
        const float highlight = GetState() == EditorWindowState::SemiSelect ? 0.45f : 1.0f;
        const bool drawSelected = IsSelected(tile);
        draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
        if (drawSelected)
        {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Header, highlight), 4.0f);
            draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_HeaderActive, highlight), 4.0f);
        }
        const auto style = std::ranges::find(STYLES, tile.m_type, &TileStyle::m_type);
        // 正方形のアイコンの下に、ファイル名を一行表示する
        const ImVec2 iconMax{ max.x, min.y + m_iconSize };
        constexpr float cellU = 1.0f / ICON_COLUMNS;
        constexpr float cellV = 1.0f / ICON_ROWS;
        const auto cell = style - STYLES;
        const ImVec2 uvMin{ static_cast<float>(cell % ICON_COLUMNS) * cellU,
            static_cast<float>(cell / ICON_COLUMNS) * cellV };
        draw->AddImage(iconAtlas, min, iconMax, uvMin, { uvMin.x + cellU, uvMin.y + cellV });

        if (!renaming)
        {
            constexpr float labelPadding = 5.0f;
            const float nameY = max.y - ImGui::GetTextLineHeight();
            ImGui::RenderTextEllipsis(draw, { min.x + labelPadding, nameY },
                { max.x - labelPadding, max.y }, max.x - labelPadding, name.data(), name.data() + name.size(), nullptr);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("%s", tile.m_path.c_str());

        if (folder)
            DirectoryDrop(tile.m_path, database, commands);
        else if (m_mainViewport && m_editing && GameDirectory(m_currentDirectory))
            RecordDropArea(min, max, {});

        // メニューは参照操作、変更操作、型固有の操作の順に並べる
        if (ImGui::BeginPopupContextItem())
        {
            Select(tile);
            const auto* info = database.FindByGuid(tile.m_guid);
            if (ImGui::MenuItem("Show in Explorer"))
            {
                const auto path = info ? PathFromUtf8(database.SourcePath(*info)) : GameDirectory(tile.m_path) ?
                    database.SourcePath(GameRelative(tile.m_path)) : database.GetBuiltinRoot() /
                        PathFromUtf8(tile.m_path.size() > 7 ? tile.m_path.substr(8) : ".");
                if (!path.empty() && !WinFileSystem::ShowInExplorer(path))
                    Logger::Warning("Could not reveal Asset Browser item: " + tile.m_path);
            }
            if (info && ImGui::MenuItem("Copy Asset Path"))
                ImGui::SetClipboardText(info->m_path.c_str());
            if (m_editing && GameDirectory(tile.m_path))
            {
                ImGui::Separator();
                if (ImGui::MenuItem("Rename", "F2"))
                    RenameSelection();
                if (ImGui::MenuItem("Delete", "Del"))
                    DeleteSelection(database);
            }
            if (tile.m_type == AssetType::Material)
            {
                ImGui::Separator();
                if (ImGui::MenuItem("Edit Material"))
                    editor.OpenMaterial(tile.m_guid);
            }
            else if (folder || (m_editing && info && !info->m_builtin && info->m_type == AssetType::Scene))
            {
                ImGui::Separator();
                if (ImGui::MenuItem(folder ? "Open" : "Open Scene"))
                {
                    if (folder)
                        NavigateTo(tile.m_path);
                    else
                        editor.OpenScene(info->m_path);
                }
            }
            ImGui::EndPopup();
        }
        if (renaming && m_renaming && m_editing)
            DrawRename(tile, database, commands);
        ImGui::PopID();
    }

    void AssetBrowser::ResetSelection()
    {
        m_selection = {};
        m_renaming = false;
        m_focusName = false;
    }

    void AssetBrowser::OnStateChanged(EditorWindowState state)
    {
        if (state == EditorWindowState::None)
            ResetSelection();
    }

    bool AssetBrowser::IsSelected(const Tile& tile) const
    {
        if (const auto* guid = std::get_if<AssetGuid>(&m_selection))
            return *guid == tile.m_guid;
        if (const auto* path = std::get_if<std::string>(&m_selection))
            return !tile.m_guid && *path == tile.m_path;
        return false;
    }

    void AssetBrowser::Select(const Tile& tile)
    {
        if (IsSelected(tile))
            return;

        ResetSelection();
        if (tile.m_guid)
            m_selection = tile.m_guid;
        else
            m_selection = tile.m_path;
    }

    void AssetBrowser::BeginRename(const Tile& tile)
    {
        Select(tile);
        const auto file = PathFromUtf8(FileName(tile.m_path));
        const auto name = tile.m_guid ? PathToUtf8(file.stem()) : std::string(FileName(tile.m_path));
        m_name.fill(0);
        std::ranges::copy_n(name.begin(), std::min(name.size(), m_name.size() - 1), m_name.begin());
        m_renaming = true;
        m_focusName = true;
    }

    void AssetBrowser::DrawRename(const Tile& tile, AssetDB& database, EditorCommandHistory& commands)
    {
        // ラベルと同じ位置・高さで入力し、Enter で確定する
        ImGui::SetNextItemWidth(m_iconSize);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ 5.0f, 0.0f });
        const bool focusName = std::exchange(m_focusName, false);
        if (focusName)
            ImGui::SetKeyboardFocusHere();
        const bool entered = ImGui::InputText("##Name", m_name.data(), m_name.size(),
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleVar();
        if (focusName && !ImGui::IsItemVisible())
            ImGui::SetScrollHereY();
        if (!entered)
        {
            if (ImGui::IsItemDeactivated())
                m_renaming = false;
            return;
        }

        // Asset の拡張子は維持し、フォルダ名・ファイル名だけを変更する
        const std::string_view name(m_name.data());
        const bool valid = m_editing && !name.empty() && name.find_first_of("\\/:*?\"<>|") == std::string_view::npos &&
            !name.ends_with(' ') && !name.ends_with('.') &&
            std::ranges::none_of(name, [](unsigned char c) { return c < 32; });
        if (!valid)
        {
            Logger::Warning("Invalid Asset Browser name: " + std::string(name));
            m_focusName = true;
            return;
        }
        m_renaming = false;
        const auto path = GameRelative(tile.m_path);
        const auto source = PathFromUtf8(path);
        auto target = source.parent_path() / PathFromUtf8(name);
        if (tile.m_guid)
        {
            target += source.extension().native();
            commands.Enqueue(std::make_unique<MoveAssetItemCmd>(database, tile.m_guid, path, PathToUtf8(target)),
                "Rename Asset");
        }
        else
        {
            commands.Enqueue(std::make_unique<RenameFolderCmd>(database, path, PathToUtf8(target), m_foldersDirty),
                "Rename Folder");
        }
    }

    void AssetBrowser::CreateFolder(AssetDB& database, EditorCommandHistory& commands)
    {
        // 既存のフォルダやファイルと衝突しない仮名を作成時に決める
        const auto parent = PathFromUtf8(GameRelative(m_currentDirectory));
        auto path = PathToUtf8((parent / "NewFolder").lexically_normal());
        bool exists = false;
        for (int suffix = 1;; ++suffix)
        {
            if (!WinFileSystem::ExistsItem(database.SourcePath(path), exists))
                return;
            if (!exists)
                break;
            path = PathToUtf8((parent / ("NewFolder " + std::to_string(suffix))).lexically_normal());
        }
        commands.Enqueue(std::make_unique<CreateFolderCmd>(database, std::move(path), m_foldersDirty, &m_createdFolder),
            "Create Folder");
    }

    void AssetBrowser::RequestDelete(const Tile& tile, AssetDB& database)
    {
        const auto path = GameRelative(tile.m_path);
        m_deleteRequest = DeleteRequest{ path, !tile.m_guid,
            std::make_unique<DeleteAssetItemCmd>(database, tile.m_guid, path, m_foldersDirty) };
    }

    std::optional<AssetBrowser::DeleteRequest> AssetBrowser::TakeDeleteRequest()
    {
        return std::exchange(m_deleteRequest, std::nullopt);
    }

    const AssetBrowser::Tile* AssetBrowser::GetEditableSelection() const
    {
        if (!m_editing || m_renaming)
            return nullptr;

        const auto tile = std::ranges::find_if(m_tiles, [this](const Tile& item) { return IsSelected(item); });
        return tile != m_tiles.end() && GameDirectory(tile->m_path) ? &*tile : nullptr;
    }

    void AssetBrowser::RenameSelection()
    {
        if (const auto* tile = GetEditableSelection())
            BeginRename(*tile);
    }

    void AssetBrowser::DeleteSelection(AssetDB& database)
    {
        if (const auto* tile = GetEditableSelection())
            RequestDelete(*tile, database);
    }

    void AssetBrowser::DirectoryDrop(const std::string& directory, AssetDB& database, EditorCommandHistory& commands)
    {
        if (!m_editing || !GameDirectory(directory))
            return;
        if (m_mainViewport)
            RecordDropArea(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), directory);
        if (!ImGui::BeginDragDropTarget())
            return;
        if (const auto* payload = ImGui::AcceptDragDropPayload(ASSET_PAYLOAD))
        {
            AssetGuid guid;
            std::memcpy(&guid, payload->Data, sizeof(guid));
            if (const auto* info = database.FindByGuid(guid); info && !info->m_builtin)
            {
                const auto target = PathFromUtf8(GameRelative(directory)) / PathFromUtf8(FileName(info->m_path));
                commands.Enqueue(std::make_unique<MoveAssetItemCmd>(database, guid, info->m_path,
                    PathToUtf8(target.lexically_normal())), "Move Asset");
            }
        }
        ImGui::EndDragDropTarget();
    }

    void AssetBrowser::RecordDropArea(ImVec2 min, ImVec2 max, std::string directory)
    {
        // スクロールで隠れた行やタイルには Explorer ドロップを受け付けない
        const auto* draw = ImGui::GetWindowDrawList();
        const auto clipMin = draw->GetClipRectMin();
        const auto clipMax = draw->GetClipRectMax();
        min = { std::max(min.x, clipMin.x), std::max(min.y, clipMin.y) };
        max = { std::min(max.x, clipMax.x), std::min(max.y, clipMax.y) };
        if (min.x < max.x && min.y < max.y)
            m_dropAreas.push_back({ min, max, std::move(directory) });
    }

    void AssetBrowser::AcceptExplorerDrop(ImVec2 position, std::vector<std::filesystem::path> sources,
        AssetDB& database, EditorCommandHistory& commands)
    {
        // グリッド余白より後に描画したフォルダを優先し、Asset タイル上は受け取らない
        for (const auto& area : m_dropAreas | std::views::reverse)
        {
            if (position.x < area.m_min.x || position.x >= area.m_max.x ||
                position.y < area.m_min.y || position.y >= area.m_max.y)
                continue;
            if (!area.m_directory.empty())
                commands.Enqueue(std::make_unique<DropItemCmd>(database, std::move(sources),
                    GameRelative(area.m_directory), m_foldersDirty), "Import Dropped Items");
            return;
        }
    }
}
