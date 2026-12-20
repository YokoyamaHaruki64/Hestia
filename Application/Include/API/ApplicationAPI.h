/*=============================================================================

 File   : ApplicationAPI.h
 Desc   : Application が Engine 境界へ公開する共有 API 型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _APPLICATION_API_H_
#define _APPLICATION_API_H_

#include <string_view>

#include "Utility/Include/WindowsHeaders.h"

class Application;

namespace Hestia
{
    /// @brief Engine から Application の限定された機能を呼び出す API。
    /// 
    /// 関数ポインタと Context は Application が構成する。Engine が値としてコピーしても、
    /// Context は非所有参照のため、呼び出し先の Application は Engine の破棄まで有効であること。
    struct ApplicationAPI
    {
        /// @brief Editor ウィンドウに UTF-8 のスラッシュ区切りパスでメニュー項目を登録する。
        /// @param execute App のスレッドで呼ぶ関数。
        /// @param context コールバックの借用先。Engine のアンロード前に登録を解除する。
        /// @return 登録に成功した場合は true。
        bool RegisterMenuItem(std::string_view path, void (*execute)(void*), void* context) const
        {
            return m_registerMenuItem && m_registerMenuItem(m_context, path, execute, context);
        }

        /// @brief 目標フレームレートを設定する。
        /// @param fps 目標フレームレート（frames per second）。
        void SetTargetFPS(double fps) const
        {
            if (m_setTargetFPS)
            {
                m_setTargetFPS(m_context, fps);
            }
        }

        /// @brief 目標フレームレートを取得する。
        /// @return 目標フレームレート（frames per second）。
        double GetTargetFPS() const
        {
            if (m_getTargetFPS)
            {
                return m_getTargetFPS(m_context);
            }

            return 0.0;
        }

        /// @brief フレームレート制限の有効状態を設定する。
        /// @param unlimited true の場合は上限を設けない。
        void SetUnlimitedFrameRate(bool unlimited) const
        {
            if (m_setUnlimitedFrameRate)
            {
                m_setUnlimitedFrameRate(m_context, unlimited);
            }
        }

        /// @brief フレームレート制限を行わない設定かを取得する。
        /// @return 上限を設けない場合は true。
        bool IsUnlimitedFrameRate() const
        {
            if (m_isUnlimitedFrameRate)
            {
                return m_isUnlimitedFrameRate(m_context);
            }
            return false;
        }

        /// @brief 固定更新の時間間隔を秒単位で設定する。
        /// @param deltaTime 固定更新の時間間隔（秒）。
        void SetFixedDeltaTime(double deltaTime) const
        {
            if (m_setFixedDeltaTime)
            {
                m_setFixedDeltaTime(m_context, deltaTime);
            }
        }

        /// @brief 固定更新の時間間隔を秒単位で取得する。
        /// @return 固定更新の時間間隔（秒）。
        double GetFixedDeltaTime() const
        {
            if (m_getFixedDeltaTime)
            {
                return m_getFixedDeltaTime(m_context);
            }
            return 0.0;
        }

        /// @brief Application に終了を要求する。
        void RequestQuit() const
        {
            if (m_requestQuit)
            {
                m_requestQuit(m_context);
            }
        }

        /// @brief Windowのハンドルを取得
        /// @return Windowのハンドル
        HWND GetWindowHandle() const
        {
            if (m_getWindowHandle)
            {
                return m_getWindowHandle(m_context);
            }
            return nullptr;
        }

    private:
        void (*m_setTargetFPS)(void* context, double fps) = nullptr;
        double (*m_getTargetFPS)(void* context) = nullptr;

        void (*m_setUnlimitedFrameRate)(void* context, bool unlimited) = nullptr;
        bool (*m_isUnlimitedFrameRate)(void* context) = nullptr;

        void (*m_setFixedDeltaTime)(void* context, double deltaTime) = nullptr;
        double (*m_getFixedDeltaTime)(void* context) = nullptr;
        void (*m_requestQuit)(void* context) = nullptr;

        HWND(*m_getWindowHandle)(void* context) = nullptr;
        // application には m_context、context にはコールバックの借用先を渡す
        bool (*m_registerMenuItem)(void* application, std::string_view path, void (*execute)(void*), void* context) = nullptr;

        void* m_context = nullptr;      // 各関数へ渡す Application。非所有

        friend class ::Application;
    };
}

#endif // _APPLICATION_API_H_
