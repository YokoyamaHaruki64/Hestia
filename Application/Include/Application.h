/*=============================================================================

 File   : Application.h
 Desc   : Application クラスと実行時設定のインターフェースを宣言する。

------------------------------------------------------------------------------

 Date   : 2026/10/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _APPLICATION_H_
#define _APPLICATION_H_

#include <cstdint>
#include <chrono>

#include "Application/Include/API/ApplicationAPI.h"
#include "Window.h"

#include "Engine/Include/API/EngineAPI.h"

class Application
{
    static constexpr double SPIN_WAIT_THRESHOLD = 0.002; // 2ms

    inline static Application* s_instance = nullptr;   // WindowProc から参照する。Initialize の完了から Finalize まで有効

    using Clock = std::chrono::steady_clock;
    Window m_window;
    int m_exitCode = 0;                                 // WM_QUIT の wParam

    HMODULE m_engineModule = nullptr;                   // Engine.dll。m_engineAPI と m_engine より後に解放する
    const Hestia::EngineAPI* m_engineAPI = nullptr;     // Engine.dll 内のテーブル。アンロードで無効になる
    Hestia::EngineHandle m_engine = nullptr;

    double m_targetFPS = 120.0;
    double m_targetFrameTime = 1.0 / m_targetFPS;       // m_targetFPS に対応する 1 フレームの秒数

    double m_fixedDeltaTime = 1.0 / 60.0;               // 固定更新の刻み（秒）
    double m_accumulatedTime = 0.0;                     // 固定更新で未消化の経過時間（秒）

    bool m_unlimitedFrameRate = false;
    bool m_running = false;

    Clock::time_point m_lastFrameTime;                  // 前フレームの計測時刻。メニューコマンドの処理時間だけ後ろへずらす

    HANDLE m_frameTimer = nullptr;                      // フレーム待機用の高分解能 Waitable Timer

    // Engine.dll をロードし、Engine を生成する。失敗はダイアログを出して終了する
    void LoadEngine();
    // Engine を破棄してから Engine.dll を解放する
    void UnloadEngine();

    // Engine へ渡す Application 側の操作テーブルを構成する
    Hestia::ApplicationAPI CreateApplicationAPI();

    // 溜まった Window Message を処理し、WM_QUIT で終了を記録する
    void ProcessMessages();
    // 目標時刻まで Waitable Timer で待機し、残りを SpinWait する
    void WaitUntil(Clock::time_point target);
    // 秒数を Clock の duration へ変換する
    Clock::duration ToDuration(double seconds) const
    { 
        return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    }

public:

    /// @brief Window・タイマー・Engine を準備する。失敗からは回復せず、ダイアログを出して終了する
    void Initialize(int nCmdShow);
    int Run();
    void Finalize();

    HWND GetWindowHandle() const { return m_window.GetHandle(); }

    void SetTargetFPS(double fps)
    {
        m_targetFPS = fps;
        m_targetFrameTime = 1.0 / m_targetFPS;
    }

    double GetTargetFPS() const{ return m_targetFPS; }

    void SetUnlimitedFrameRate(bool unlimited) { m_unlimitedFrameRate = unlimited; }
    bool IsUnlimitedFrameRate() const { return m_unlimitedFrameRate; }

    void SetFixedDeltaTime(double deltaTime) { m_fixedDeltaTime = deltaTime; }
    double GetFixedDeltaTime() const { return m_fixedDeltaTime; }

    void RequestQuit();

    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam);

};

#endif // _APPLICATION_H_
