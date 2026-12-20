/*=============================================================================

 File   : LogSystem.cpp
 Desc   : LogSystem の受付キュー、書き出しスレッド、ログ出力先を管理する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Log/LogSystem.h"

#include <ctime>
#include <iomanip>
#include <sstream>

#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    namespace
    {
        // Fatalが書き出しスレッドを待つ上限。書き出しが止まっていても終了できるようにする
        constexpr auto FATAL_WRITE_TIMEOUT = std::chrono::seconds(1);

        // 既定の書き出し待ちの上限
        constexpr std::size_t DEFAULT_QUEUE_CAPACITY = 4096;

#if HESTIA_DEVELOPMENT
        // ../Logsに時刻から一意のログファイルを作り、そのパスを返す
        std::filesystem::path CreateLogFile()
        {
            // Logsフォルダを作成する。存在してもエラーにならない
            const std::filesystem::path logDirectory = "../Logs";
            std::error_code directoryError;
            std::filesystem::create_directories(logDirectory, directoryError);
            if (directoryError)
                Logger::Fatal("Could not create the log directory: " + directoryError.message());

            // 同じ時刻のファイルがあれば、時刻を100μs進めて作り直す
            auto timestamp = std::chrono::system_clock::now();
            for (int attempt = 0; attempt < 10000; ++attempt)
            {
                // 時刻の秒と100μs単位のサブ秒からファイル名を作る
                const auto seconds = std::chrono::floor<std::chrono::seconds>(timestamp);
                const auto subsecond = std::chrono::duration_cast<std::chrono::microseconds>(
                    timestamp - seconds).count();
                const auto tick = subsecond / 100;
                const std::time_t time = std::chrono::system_clock::to_time_t(seconds);

                std::tm localTime = {};
                if (localtime_s(&localTime, &time) != 0)
                    Logger::Fatal("Could not convert the time for the log file name");

                std::ostringstream fileName;
                fileName << std::put_time(&localTime, "%Y%m%d_%H%M%S_")
                    << std::setfill('0') << std::setw(4) << tick << ".txt";
                const auto filePath = logDirectory / fileName.str();
                const HANDLE file = CreateFileW(filePath.c_str(), GENERIC_WRITE, 0, nullptr,
                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(file);
                    return filePath;
                }

                // 既存ファイルとの衝突だけを再試行し、その他のエラーでは終了する
                const DWORD error = GetLastError();
                if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
                    Logger::Fatal("Could not create the log file (Win32 " + std::to_string(error) + ")");
                timestamp += std::chrono::microseconds(100);
            }

            Logger::Fatal("Could not find an unused log file name");
        }
#endif
    }

    void LogSystem::Initialize()
    {
#if HESTIA_DEVELOPMENT
        // 開発用構成ではファイルログの出力先を用意する
        Initialize(LogSettings{ CreateLogFile(), DEFAULT_QUEUE_CAPACITY });
#endif
    }

    void LogSystem::Initialize(const LogSettings& settings)
    {
        assert(!m_thread.joinable());
        assert(!settings.filePath.empty() && settings.queueCapacity > 0);

        // Loggerを接続する前のため、出力先を開けない場合はFatalのダイアログだけで伝わる
        if (!m_process.Initialize(settings.filePath))
            Logger::Fatal("Could not open the log file: " + PathToUtf8(settings.filePath));

        // 受付を開いてから書き出しスレッドを始め、最後にLoggerを接続する
        m_capacity = settings.queueCapacity;
        m_pushedCount = 0;
        m_writtenCount = 0;
        m_accepting = true;
        m_thread = std::thread(&LogSystem::Run, this);
        Logger::Connect(this);
    }

    void LogSystem::Finalize()
    {
        if (!m_thread.joinable())
            return;

        // 記録元を切り離して受付を閉じ、書き出しスレッドが残りを出し切って終わるのを待つ
        Logger::Connect(nullptr);
        {
            std::lock_guard lock(m_mutex);
            m_accepting = false;
        }
        m_pushed.notify_one();
        m_thread.join();

        // 出力先を閉じ、再初期化できる状態へ戻す
        m_process.Finalize();
    }

    void LogSystem::Push(LogEntry entry)
    {
        {
            std::lock_guard lock(m_mutex);

            // 容量を超えた記録は重要度に関係なく捨てる。捨てた件数は保持しない
            if (!m_accepting || m_queue.size() >= m_capacity)
                return;

            m_queue.push_back(std::move(entry));
            ++m_pushedCount;
        }
        m_pushed.notify_one();
    }

    void LogSystem::PushAndWait(LogEntry entry)
    {
        // 書き出しスレッドは自分を待っても進まないため、その場で書く。ファイルへ書くスレッドは変わらない
        if (std::this_thread::get_id() == m_thread.get_id())
        {
            m_process.Process({ &entry, 1 });
            return;
        }

        // 容量を超えていても積み、書き出しスレッドがこの記録まで書き終えるのを待つ
        std::unique_lock lock(m_mutex);
        if (!m_accepting)
            return;

        m_queue.push_back(std::move(entry));
        const auto sequence = ++m_pushedCount;
        m_pushed.notify_one();
        m_written.wait_for(lock, FATAL_WRITE_TIMEOUT, [&] { return m_writtenCount >= sequence; });
    }

    void LogSystem::Run()
    {
        // ログ処理のスレッドを識別できるようにする
        SetThreadDescription(GetCurrentThread(), L"Log");

        std::vector<LogEntry> entries;
        for (;;)
        {
            // 積まれるか閉じるまで眠り、キューを丸ごと取り出す
            {
                std::unique_lock lock(m_mutex);
                m_pushed.wait(lock, [this] { return !m_queue.empty() || !m_accepting; });

                // 閉じていて空なら、受付済みの記録はすべて書き終えている
                if (m_queue.empty())
                    return;

                entries.swap(m_queue);
            }

            // ロックの外でファイルへ書き、待っているFatalへ書き終えた件数を知らせる
            m_process.Process(entries);
            {
                std::lock_guard lock(m_mutex);
                m_writtenCount += entries.size();
            }
            m_written.notify_all();
            entries.clear();
        }
    }
}
