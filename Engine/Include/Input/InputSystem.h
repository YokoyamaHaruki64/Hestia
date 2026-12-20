/*=============================================================================

 File   : InputSystem.h
 Desc   : ウィンドウの入力状態とカーソル設定を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INPUT_SYSTEM_H_
#define _INPUT_SYSTEM_H_

#include <bitset>
#include <cstddef>

#include "API/InputAPI.h"
#include "Utility/Include/WindowsHeaders.h"

namespace Hestia
{
    /// @brief App の更新スレッドでキーボード・マウス入力を保持する。
    class InputSystem
    {
    public:
        /// @brief マウスの Raw Input を登録する。
        /// @param window Application が所有する Window の HWND。Window がなければ nullptr
        /// @return 初期化成功: true / Raw Input 登録失敗: false
        static bool Initialize(HWND window) noexcept;
        /// @brief カーソル制限と Raw Input 登録を解除する。
        static void Finalize() noexcept;
        /// @brief キーの押下状態と遷移をすべてクリアする。
        static void Reset() noexcept;
        /// @brief ウィンドウメッセージから押下状態と遷移を反映する。
        static void KeyboardHook(UINT message, WPARAM wParam, LPARAM lParam) noexcept;
        /// @brief マウス通知とカーソル設定を処理する。
        /// @param result 処理済みのとき WindowProc が返す値
        /// @return 既定処理を省略する: true / 既定処理へ渡す: false
        static bool MouseHook(HWND window, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) noexcept;
        /// @brief 現フレームの押下・解放の遷移とマウスの移動・スクロール量をクリアする。
        static void EndFrame() noexcept;
#if HESTIA_EDITOR
        /// @brief ImGui が操作中のデバイスをゲーム入力から外す
        /// @param mouse Editor がマウスを使っている場合は true
        /// @param keyboard Editor がキーボードを使っている場合は true
        static void SetEditorCapture(bool mouse, bool keyboard) noexcept;
#endif
        /// @brief GameRuntime へ渡す入力 API テーブルを取得する。
        static const InputAPI& GetAPI() noexcept;

    private:
        InputSystem() = delete;
        // 押下状態が変わったときだけ保持と遷移を更新する
        static void SetKey(std::size_t key, bool held) noexcept;
        // Raw Inputからマウスの移動量・ホイール・ボタン遷移を累積する
        static void ReadRawMouse(HRAWINPUT handle) noexcept;
        // 押下状態が変わったときだけ保持と遷移を更新する
        static void SetMouseButton(std::size_t button, bool held) noexcept;
        // フォーカス・Editor占有・CursorLockModeに応じてOSのカーソル制限を掛け直す
        static void ApplyCursorClip() noexcept;
        // 自分が掛けたカーソル制限だけを解除する
        static void ReleaseCursorClip() noexcept;
        // カーソルがクライアント領域上にあれば、表示状態を即時に反映する
        static void UpdateCursorVisibility() noexcept;
        // フォーカス中でEditorが占有せず、非表示設定かLockedならtrue
        static bool IsCursorHidden() noexcept;

        // 以下はInputAPIテーブルへ渡すGame向けの実装
        static bool KeyHold(Key key) noexcept;
        static bool KeyDown(Key key) noexcept;
        static bool KeyRelease(Key key) noexcept;
        static bool MouseHold(MouseButton button) noexcept;
        static bool MouseDown(MouseButton button) noexcept;
        static bool MouseRelease(MouseButton button) noexcept;
        static Vector2 MousePosition() noexcept;
        static Vector2 DeltaPosition() noexcept;
        static Vector2 DeltaScroll() noexcept;
        static void SetCursorLockMode(CursorLockMode mode) noexcept;
        static CursorLockMode GetCursorLockMode() noexcept;
        static void SetCursorVisible(bool visible) noexcept;
        static bool GetCursorVisible() noexcept;

        // 仮想キーコードをindexとする押下状態と、当フレームの遷移
        struct KeyboardState
        {
            std::bitset<256> held;
            std::bitset<256> down;      // EndFrameでクリアする
            std::bitset<256> released;  // EndFrameでクリアする
        };

        static constexpr std::size_t MOUSE_BUTTON_COUNT = static_cast<std::size_t>(MouseButton::MouseButtonCount);

        struct MouseState
        {
            std::bitset<MOUSE_BUTTON_COUNT> held;
            std::bitset<MOUSE_BUTTON_COUNT> down;
            std::bitset<MOUSE_BUTTON_COUNT> released;
            Vector2 deltaPosition;  // Raw Inputの相対移動量の当フレーム合計
            Vector2 deltaScroll;    // WHEEL_DELTAを1とした当フレームのスクロール量
        };

        static KeyboardState s_keyboard;
        static MouseState s_mouse;
        static HWND s_window;               // 非所有。Raw Input登録先で、Windowなし構成ではnullptr
        static CursorLockMode s_cursorMode; // フォーカス喪失中も保持し、復帰時に再適用する
        static bool s_cursorVisible;        // Gameの設定値。実際の表示はIsCursorHiddenで決まる
        static bool s_hasFocus;
        static bool s_cursorClipped;        // このSystemがClipCursorを適用中か
        static bool s_editorCapturesMouse;
        static bool s_editorCapturesKeyboard;
    };
}

#endif // _INPUT_SYSTEM_H_
