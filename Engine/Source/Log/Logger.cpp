/*=============================================================================

 File   : Logger.cpp
 Desc   : 時刻・位置・本文を所有する記録を生成し、LogSystemへ渡す。Fatalの終了を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Log/Logger.h"
#include "Log/LogSystem.h"

#include <cstdio>
#include <cstdlib>

namespace Hestia
{
    namespace
    {
        // Fatalで終了するときのプロセスの終了コード
        constexpr UINT FATAL_EXIT_CODE = 1;

#if !HESTIA_TEST
        // Fatalダイアログに表示するUTF-16本文を作る
        std::wstring ToFatalDialogText(std::string_view message)
        {
            constexpr const wchar_t* fallback = L"A fatal error occurred.";
            if (message.empty() || message.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
                return fallback;

            // Win32 ダイアログ用に UTF-8 本文を UTF-16 へ変換し、不正文字列は既定文言へフォールバックする
            const int byteCount = static_cast<int>(message.size());
            const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), byteCount, nullptr, 0);
            if (length <= 0)
                return fallback;

            std::wstring wide(static_cast<std::size_t>(length), L'\0');
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), byteCount, wide.data(), length) == 0)
                return fallback;

            return wide;
        }
#endif
    }

    LogSystem* Logger::s_system = nullptr;

    void Logger::Log(std::string_view message, const std::source_location& source)
    {
        if (s_system != nullptr)
            s_system->Push(MakeEntry(LogLevel::Log, message, source));
    }

    void Logger::Warning(std::string_view message, const std::source_location& source)
    {
        if (s_system != nullptr)
            s_system->Push(MakeEntry(LogLevel::Warning, message, source));
    }

    void Logger::Error(std::string_view message, const std::source_location& source)
    {
        if (s_system != nullptr)
            s_system->Push(MakeEntry(LogLevel::Error, message, source));
    }

    void Logger::Fatal(std::string_view message, const std::source_location& source)
    {
        // プロセスを止める前に、記録をファイルへ書き終える
        if (s_system != nullptr)
            s_system->PushAndWait(MakeEntry(LogLevel::Fatal, message, source));

        // 呼び出したスレッドで通知する。Test構成はダイアログで止めず、death testが照合できる標準エラーへ出す
#if HESTIA_TEST
        std::fprintf(stderr, "Fatal: %.*s\n", static_cast<int>(message.size()), message.data());
        std::fflush(stderr);
#else
        const std::wstring wideMessage = ToFatalDialogText(message);
        MessageBoxW(nullptr, wideMessage.c_str(), L"Fatal Error", MB_OK | MB_ICONERROR);
#endif

        // デバッガーでは終了前の状態を調べられるよう止める
        if (IsDebuggerPresent())
            __debugbreak();

        // 動作中のレンダースレッドや壊れたD3Dオブジェクトのデストラクター・DLLの終了処理を走らせないよう、後始末をせずに終了する
        TerminateProcess(GetCurrentProcess(), FATAL_EXIT_CODE);

        // 自プロセスのTerminateProcessは戻らないが、戻った場合も呼び出し元へは返さない
        std::abort();
    }

    void Logger::Connect(LogSystem* system)
    {
        assert(system == nullptr || s_system == nullptr);
        s_system = system;
    }

    LogEntry Logger::MakeEntry(LogLevel level, std::string_view message,
        const std::source_location& source)
    {
        LogEntry entry;
        entry.level = level;
        entry.timestamp = std::chrono::system_clock::now();
        entry.threadId = std::this_thread::get_id();

        entry.message = std::string(message);
        entry.fileName = source.file_name();
        entry.functionName = source.function_name();
        entry.line = source.line();
        return entry;
    }
}
