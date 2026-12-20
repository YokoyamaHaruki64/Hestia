/*=============================================================================

 File   : LogSystem.h
 Desc   : ログの受付キューと書き出しスレッドの所有・ライフサイクルを定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LOG_SYSTEM_H_
#define _LOG_SYSTEM_H_

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "Log/LogData.h"
#include "Log/Logger.h"
#include "Log/LogProcess.h"

namespace Hestia
{
    /// @brief ログの受付キューと、ファイルへ書き出す専用スレッドを所有する System
    /// @note Initialize／Finalize は管理スレッドで直列に呼ぶ。Finalize の前に記録元を停止する
    class LogSystem
    {
    public:
        LogSystem() = default;
        LogSystem(const LogSystem&) = delete;
        LogSystem& operator=(const LogSystem&) = delete;

        /// @brief 開発用構成では../Logsに時刻付きのファイルを作って初期化する。それ以外の構成では何もしない
        /// @note 出力先を用意できない場合はFatalで終了する
        void Initialize();

        /// @brief 出力先を開き、書き出しスレッドを開始してLoggerを接続する
        /// @param settings 空でない出力先と1以上の容量
        /// @pre 未初期化。出力先を開けない場合はFatalで終了する
        void Initialize(const LogSettings& settings);

        /// @brief 受付を閉じ、書き出しスレッドが残りを出し切るのを待って出力先を閉じる
        /// @pre 記録元が停止している。未初期化なら何もしない
        void Finalize();

        /// @brief 記録を書き出し待ちに積む。容量を超えた場合と受付の終了後は捨てる
        /// @param entry 積む記録
        void Push(LogEntry entry);

        /// @brief 記録を積み、書き出しスレッドがそこまで書き終えるのを上限時間付きで待つ
        /// @param entry 積む記録。容量を超えていても捨てない
        /// @note Fatalの同期書き出しに使う。書き出しスレッドから呼んだ場合は待たずにその場で書く
        void PushAndWait(LogEntry entry);

    private:
        // 書き出しスレッドの本体。受付が閉じてキューが空になるまで、取り出して書く
        void Run();

        LogProcess m_process;               // 稼働中は書き出しスレッドだけが使う
        std::thread m_thread;
        std::mutex m_mutex;                 // 以下のキューと件数をまとめて守る
        std::condition_variable m_pushed;   // 積まれたか閉じたときに書き出しスレッドを起こす
        std::condition_variable m_written;  // 書き終えた件数が進んだときにPushAndWaitを起こす
        std::vector<LogEntry> m_queue;
        std::size_t m_capacity = 0;         // m_queueの上限
        std::uint64_t m_pushedCount = 0;    // 受け付けた記録の通し番号
        std::uint64_t m_writtenCount = 0;   // ファイルへ書き終えた記録の通し番号
        bool m_accepting = false;
    };
}

#endif // _LOG_SYSTEM_H_
