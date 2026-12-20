/*=============================================================================

 File   : GameInput.h
 Desc   : Game Script に入力照会とカーソル設定を公開する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_INPUT_H_
#define _GAME_CORE_GAME_INPUT_H_

#include "Engine/Include/API/InputAPI.h"
#include "GameCore/Include/Facade/EngineConnection.h"

namespace HestiaGame
{
    using Hestia::CursorLockMode;
    using Hestia::Key;
    using Hestia::MouseButton;

    /// @brief GameRuntime と同じスレッドで使う入力 Facade。
    /// @note GameRuntime の生存中に使用する。
    class Input
    {
    public:
        /// @brief 指定キーが現在押されている場合は true。
        static bool KeyHold(Key key) noexcept { return API().KeyHold(key); }
        /// @brief このフレーム中に指定キーを押した場合は true。
        static bool KeyDown(Key key) noexcept { return API().KeyDown(key); }
        /// @brief このフレーム中に指定キーを離した場合は true。
        static bool KeyRelease(Key key) noexcept { return API().KeyRelease(key); }

        /// @brief 指定ボタンが現在押されている場合は true。
        static bool MouseHold(MouseButton button) noexcept { return API().MouseHold(button); }
        /// @brief このフレーム中に指定ボタンを押した場合は true。
        static bool MouseDown(MouseButton button) noexcept { return API().MouseDown(button); }
        /// @brief このフレーム中に指定ボタンを離した場合は true。
        static bool MouseRelease(MouseButton button) noexcept { return API().MouseRelease(button); }

        /// @brief クライアント左上を原点とするカーソル座標をピクセルで返す。
        static Vector2 MousePosition() noexcept { return API().MousePosition(); }
        /// @brief フレーム内の相対移動量を Raw Input のカウントで返す。右・下が正。
        static Vector2 DeltaPosition() noexcept { return API().DeltaPosition(); }
        /// @brief フレーム内のスクロール量を返す。水平右・垂直奥が正で1目盛りが1.0。
        static Vector2 DeltaScroll() noexcept { return API().DeltaScroll(); }

        /// @brief カーソルの移動範囲を設定する。Locked 中は非表示。
        static void SetCursorLockMode(CursorLockMode mode) noexcept { API().SetCursorLockMode(mode); }
        /// @brief 指定されたモードを返す。
        static CursorLockMode GetCursorLockMode() noexcept { return API().GetCursorLockMode(); }

        /// @brief カーソルを表示するか設定する。Locked 中の設定は解除後に反映する。
        static void SetCursorVisible(bool visible) noexcept { API().SetCursorVisible(visible); }
        /// @brief 表示の設定値を返す。初期値は true。
        static bool GetCursorVisible() noexcept { return API().GetCursorVisible(); }

    private:
        // 接続中の Engine の入力テーブル
        static const Hestia::InputAPI& API() noexcept { return *Detail::Engine().input; }
    };
}

#endif // _GAME_CORE_GAME_INPUT_H_