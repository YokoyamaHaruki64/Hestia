/*=============================================================================

 File   : Window.h
 Desc   : Win32 ウィンドウの生成と基本操作を行う Window クラスを宣言する。

------------------------------------------------------------------------------

 Date   : 2026/10/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _WINDOW_H_
#define _WINDOW_H_

#include "Utility/Include/WindowsHeaders.h"
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

class Window
{
public:
    /// @brief ウィンドウを作って表示し、このスレッドの COM を初期化する
    /// @return 成功: true / 失敗: false。失敗時は作りかけの資源を解放しないため、呼び出し元は終了する
    bool Initialize(
        int nCmdShow,
        WNDPROC windowProc,
        const wchar_t* title,
        int width,
        int height);

    void Finalize();

    /// @brief パスの途中をサブメニューとし、末尾に実行項目を登録する。
    bool RegisterMenuItem(std::string_view path, void (*execute)(void*), void* context);

    /// @brief 登録済みのメニューコマンドを実行し、処理できた場合は true を返す。
    bool ExecuteMenuCommand(WORD id) const;

    /// @brief Engine のアンロード前にメニューのコールバックを破棄する。
    void ClearMenuCommands() noexcept { m_menuCommands.clear(); }

    HWND GetHandle() const { return m_handle; }

private:
    // メニュー項目に結び付けた Engine 側のコールバック
    struct MenuCommand
    {
        void (*execute)(void*);
        void* context;      // 借用先。Engine のアンロード前に ClearMenuCommands で破棄する
    };

    HWND m_handle = nullptr;
    std::wstring m_title;       // ウィンドウクラス名を兼ね、UnregisterClass に使う
    // 末端項目は nullptr として保持し、同じパスをサブメニューとして再登録できないようにする
    std::map<std::wstring, HMENU, std::less<>> m_menuItems;
    std::vector<MenuCommand> m_menuCommands;    // 添字に 1 を足した値を WM_COMMAND の ID に使う
};

#endif // _WINDOW_H_
