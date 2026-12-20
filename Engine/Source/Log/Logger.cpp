/*=============================================================================

 File   : Logger.cpp
 Desc   : 時刻・位置・本文を所有する記録を生成し、保持先へ配送する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Log/Logger.h"
#include "Log/LogStorage.h"

#if !HESTIA_TEST
#include <limits>
#include "Utility/Include/WindowsHeaders.h"
#endif

namespace Hestia
{
#if !HESTIA_TEST
    namespace
    {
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
    }
#endif

    Logger* Logger::s_instance = nullptr;

    void Logger::Log(std::string_view message, const std::source_location& source)
    {
        if (s_instance != nullptr)
            s_instance->Write(LogLevel::Log, message, source);
    }

    void Logger::Warning(std::string_view message, const std::source_location& source)
    {
        if (s_instance != nullptr)
            s_instance->Write(LogLevel::Warning, message, source);
    }

    void Logger::Error(std::string_view message, const std::source_location& source)
    {
        if (s_instance != nullptr)
            s_instance->Write(LogLevel::Error, message, source);
    }

    void Logger::Fatal(std::string_view message, const std::source_location& source)
    {
        if (s_instance != nullptr)
            s_instance->Write(LogLevel::Fatal, message, source);

#if !HESTIA_TEST
        // 非テスト構成では通知ダイアログだけを表示し、終了判断は呼び出し元へ委ねる
        const std::wstring wideMessage = ToFatalDialogText(message);
        MessageBoxW(nullptr, wideMessage.c_str(), L"Fatal Error", MB_OK | MB_ICONERROR);
#endif
    }

    bool Logger::Initialize(LogStorage* storage)
    {
        if (storage == nullptr || m_storage != nullptr || s_instance != nullptr)
            return false;

        m_storage = storage;
        s_instance = this;
        return true;
    }

    void Logger::Finalize()
    {
        if (s_instance == this)
            s_instance = nullptr;

        m_storage = nullptr;
    }

    void Logger::Write(LogLevel level, std::string_view message,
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
        m_storage->Push(std::move(entry));
    }
}
