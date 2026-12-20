/*=============================================================================

 File   : GameLogger.h
 Desc   : GameRuntime から Engine のログを利用する Facade を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_LOGGER_H_
#define _GAME_CORE_GAME_LOGGER_H_

#include "Engine/Include/API/LogAPI.h"
#include "GameCore/Include/Facade/EngineConnection.h"

namespace HestiaGame
{
    /// @brief Game の呼び出し位置を添えて Engine のログへ記録する。
    /// @note GameRuntime の生存中に使用する。
    class Logger
    {
    public:
        /// @brief Log レベルで記録する。
        static void Log(std::string_view message,
            const std::source_location& source = std::source_location::current())
        {
            Detail::Engine().log->Log(message, source);
        }

        /// @brief Warning レベルで記録する。
        static void Warning(std::string_view message,
            const std::source_location& source = std::source_location::current())
        {
            Detail::Engine().log->Warning(message, source);
        }

        /// @brief Error レベルで記録する。
        static void Error(std::string_view message,
            const std::source_location& source = std::source_location::current())
        {
            Detail::Engine().log->Error(message, source);
        }
    };
}

#endif // _GAME_CORE_GAME_LOGGER_H_