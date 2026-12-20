/*=============================================================================

 File   : Logger.h
 Desc   : 呼び出し情報をコピーしてLogSystemへ渡す記録窓口を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LOGGER_H_
#define _LOGGER_H_

#include <source_location>
#include <string_view>

#include "Log/LogData.h"

namespace Hestia
{
    class LogSystem;

    /// @brief ログの static 記録窓口。static の接続先は Engine.dll に置き、LogSystem が接続する
    /// @note 接続は記録元が停止している間だけ変更する。未接続の Log／Warning／Error は何もしない
    class Logger
    {
    public:
        Logger() = delete;

        /// @brief Log の重要度で記録する
        /// @param message UTF-8 の本文(コピー)
        /// @param source 呼び出し元で取得した位置
        static void Log(std::string_view message,
            const std::source_location& source = std::source_location::current());

        /// @brief Warning の重要度で記録する
        /// @param message UTF-8 の本文(コピー)
        /// @param source 呼び出し元で取得した位置
        static void Warning(std::string_view message,
            const std::source_location& source = std::source_location::current());

        /// @brief Error の重要度で記録する
        /// @param message UTF-8 の本文(コピー)
        /// @param source 呼び出し元で取得した位置
        static void Error(std::string_view message,
            const std::source_location& source = std::source_location::current());

        /// @brief Fatal の重要度で記録をファイルへ書き終えてから、エラーダイアログを出してプロセスを終了する
        /// @param message UTF-8 の本文(コピー)
        /// @param source 呼び出し元で取得した位置
        /// @note 戻らない。デストラクターやDLLの終了処理は走らせない。デバッガーが接続されていれば終了前に停止する。
        /// Test 構成ではダイアログの代わりに本文を標準エラーへ出す
        [[noreturn]] static void Fatal(std::string_view message,
            const std::source_location& source = std::source_location::current());

        /// @brief 記録の転送先を設定する
        /// @param system 記録を受け取る LogSystem。nullptr で切り離す
        /// @pre 接続中に別の LogSystem を接続しない
        static void Connect(LogSystem* system);

    private:
        // 指定のLevelで、本文と呼び出し情報をコピーしたLogEntryを作る
        static LogEntry MakeEntry(LogLevel level, std::string_view message,
            const std::source_location& source);

        static LogSystem* s_system;     // 非所有。未接続ならnullptr
    };
}

#endif // _LOGGER_H_
