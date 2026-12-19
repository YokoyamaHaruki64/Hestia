/*=============================================================================

 File   : LogData.h
 Desc   : LogSystem が共有する設定とログ記録データを定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LOG_DATA_H_
#define _LOG_DATA_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>

namespace Hestia
{
    /// @brief ログ記録の重要度
    enum class LogLevel
    {
        Log,
        Warning,
        Error,
        Fatal
    };

    /// @brief LogSystem の初期化設定
    struct LogSettings
    {
        std::filesystem::path filePath;
        std::size_t storageCapacity = 0;
        std::size_t drainCount = 0;
    };

    /// @brief 受付時の本文・呼び出し情報を所有するログ記録
    /// @note source_location や呼び出し元の文字列への参照を保持しない。
    struct LogEntry
    {
        LogLevel level = LogLevel::Log;
        std::string message;
        std::chrono::system_clock::time_point timestamp;
        std::string fileName;
        std::string functionName;
        std::uint_least32_t line = 0;
        std::thread::id threadId;
    };
}

#endif // _LOG_DATA_H_
