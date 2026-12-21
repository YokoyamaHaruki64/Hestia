/*=============================================================================

 File   : EditorRemote.h
 Desc   : 外部のプロセスからの命令を Named Pipe で受け取り、Editor の UI と同じ入口で実行する。

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_REMOTE_H_
#define _EDITOR_REMOTE_H_

#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Utility/Include/WindowsHeaders.h"

namespace Hestia
{
    class Editor;
    struct FrameRecord;

    /// @brief Play 中のフレームを集計した結果。時間は ms
    struct RemoteSampleResult
    {
        enum class Status { None, Pending, Done, Failed };

        struct TimeStat
        {
            double sum = 0.0;   // 集計したフレームの合計。平均は frames で割る
            double max = 0.0;
        };

        struct CountStat
        {
            double min = 0.0;
            double max = 0.0;
        };

        Status status = Status::None;
        std::string error;                          // Failed の理由
        std::uint32_t requestedFrames = 0;
        std::uint32_t frames = 0;                   // 集計済みのフレーム数
        std::uint64_t firstFrameId = 0;
        std::uint64_t nextFrameId = 0;              // 次に取り込むフレーム
        std::string scene;
        std::uint32_t workers = 0;
        std::uint32_t physicalCores = 0;
        std::uint32_t logicalCores = 0;
        float gameView[2]{};
        float sceneView[2]{};
        std::map<std::string, TimeStat> times;
        std::map<std::string, CountStat> counters;
        std::vector<std::pair<std::uint64_t, float>> frameTimes;   // 集計したフレームの番号と Frame Time。代表フレームを選ぶのに使う
    };

    /// @brief 実行中の Editor へ外部から命令を送る受け口
    /// @note 受信は専用スレッドで行い、命令の実行は Editor::PrepareFrame から呼ぶ Process でメインスレッドが行う
    class EditorRemote
    {
    public:
        EditorRemote() = default;
        ~EditorRemote() { Stop(); }

        EditorRemote(const EditorRemote&) = delete;
        EditorRemote& operator=(const EditorRemote&) = delete;

        /// @brief \\.\pipe\Hestia.Editor.<プロセスID> を作り、受信用スレッドを始める
        /// @note 失敗は Warning を記録し、リモート操作なしで続ける
        void Start();

        /// @brief 待機中の I/O を止めて受信用スレッドと合流する。開始していなければ何もしない
        void Stop();

        /// @brief 計測中なら届いたフレームを取り込み、届いた要求を実行して応答する
        /// @param editor UI と同じ入口で命令を実行する対象
        void Process(Editor& editor);

    private:
        // 接続を待ち、切断されるまで要求を受けて応答を書き戻す。Stop まで繰り返す
        void Run();
        // 開始した I/O の完了か停止を待つ。停止・失敗なら false
        bool WaitIo(BOOL started, OVERLAPPED& overlapped, DWORD& bytes);
        // 要求をメインスレッドに渡し、応答を待つ。停止なら nullopt
        std::optional<std::string> Exchange(std::string request);
        // 1 行の要求を解析して命令を実行し、応答の JSON を返す
        std::string Execute(Editor& editor, const std::string& request);
        // Play 中のフレームを Profiler の履歴から順に取り込む
        void CollectSample(const Editor& editor);
        // 1 フレームの時間と件数を集計に加える
        void AddSampleFrame(const FrameRecord& frame);

        HANDLE m_pipe = INVALID_HANDLE_VALUE;
        HANDLE m_stopEvent = nullptr;               // Stop で立て、受信用スレッドの待機を解く
        std::thread m_thread;
        std::mutex m_mutex;                         // 以下の受け渡しを保護する
        std::condition_variable m_responded;
        std::optional<std::string> m_request;       // 受信用スレッドが積み、メインスレッドが取り出す
        std::optional<std::string> m_response;      // メインスレッドが積み、受信用スレッドが取り出す
        bool m_stopping = false;
        RemoteSampleResult m_sample;                // メインスレッドだけが読み書きする
    };
}

#endif // _EDITOR_REMOTE_H_
