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
        std::size_t storageCapacity = 0;    // pendingと出力待ちqueueの合計上限
        std::size_t drainCount = 0;         // 処理スレッドが1回に移送・出力する最大件数
    };

    /// @brief 受付時の本文・呼び出し情報を所有するログ記録
    /// @note source_location や呼び出し元の文字列への参照を保持しない。
    struct LogEntry
    {
        LogLevel level = LogLevel::Log;
        std::string message;
        std::chrono::system_clock::time_point timestamp;    // 受付時刻。出力時にUTCへ変換する
        std::string fileName;
        std::string functionName;
        std::uint_least32_t line = 0;
        std::thread::id threadId;                           // 記録したスレッド
    };
}

#endif // _LOG_DATA_H_
