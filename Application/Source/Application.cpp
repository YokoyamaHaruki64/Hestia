/*=============================================================================

 File   : Application.cpp
 Desc   : Application の初期化、メインループ、Engine連携を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/05
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Application.h"

#include <cstdlib>
#include <string>

namespace
{
    // Engine.dll を読み込む前の初期化の失敗を、Fatal と同じくダイアログで伝えて後始末をせずに終了する
    [[noreturn]] void FailStartup(const std::wstring& reason)
    {
        const DWORD error = GetLastError();
        const std::wstring message = reason + L" (Win32 " + std::to_wstring(error) + L")";
        MessageBoxW(nullptr, message.c_str(), L"Fatal Error", MB_OK | MB_ICONERROR);
        TerminateProcess(GetCurrentProcess(), 1);
        std::abort();
    }
}

void Application::Initialize(int nCmdShow)
{
    // Windowの初期化
    if (!m_window.Initialize(nCmdShow, WindowProc, L"Hestia Application", 1600, 900))
        FailStartup(L"Could not create the main window");

    // Waitable Timer作成
    m_frameTimer = CreateWaitableTimerEx(
        nullptr,
        nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_ALL_ACCESS
    );
    if (m_frameTimer == nullptr)
        FailStartup(L"Could not create the frame timer");

    LoadEngine();

    // 起動処理の時間を最初のフレームへ持ち込まないよう、計測をここから始める
    m_accumulatedTime = 0.0;
    m_lastFrameTime = Clock::now();
    m_running = true;

    s_instance = this;
}

int Application::Run()
{

    while (m_running)
    {
        ProcessMessages();

        if (!m_running) break;

        // メニューコマンドの処理時間を除いた時刻差を使う
        const auto currentTime = Clock::now();
        double deltaTime =
            std::chrono::duration_cast<std::chrono::duration<double>>(currentTime - m_lastFrameTime).count();

        m_accumulatedTime += deltaTime;
        m_lastFrameTime = currentTime;

        // 蓄積した時間を固定刻みで消化する
        while (m_accumulatedTime >= m_fixedDeltaTime)
        {
            // Engineの固定更新処理
            m_engineAPI->FixedUpdate(m_engine, static_cast<float>(m_fixedDeltaTime));

            m_accumulatedTime -= m_fixedDeltaTime;
        }

        // Engineの更新処理
        m_engineAPI->FrameExecute(m_engine, static_cast<float>(deltaTime));

        // フレームレート制御
        if (!m_unlimitedFrameRate)
        {
            Clock::time_point targetTime = m_lastFrameTime + ToDuration(m_targetFrameTime);
            WaitUntil(targetTime);
        }

    }

    return m_exitCode;
}

void Application::Finalize()
{
    // Engine が Game と Graphics を終了するまで Window を維持する
    m_running = false;
    UnloadEngine();
    if (m_frameTimer != nullptr)
    {
        CloseHandle(m_frameTimer);
        m_frameTimer = nullptr;
    }

    if (s_instance == this)
        s_instance = nullptr;
    m_window.Finalize();
}

void Application::ProcessMessages()
{
    MSG msg;

    // WM_QUIT を受けても、同じ呼び出しで取り出せる残りのメッセージは処理する
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
    {
        if (msg.message == WM_QUIT)
        {
            m_exitCode = static_cast<int>(msg.wParam);
            m_running = false;
        }

        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

void Application::WaitUntil(Clock::time_point target)
{
    // 直前までWaitableTimerで待機し、残り時間がSPIN_WAIT_THRESHOLD以下になったらSpinWaitする
    auto spinTarget = target - ToDuration(SPIN_WAIT_THRESHOLD);
    auto now = Clock::now();

    // すでにtargetを過ぎている場合は即座に戻る
    if (now >= target)
        return;

    while (true)
    {
        // すでにspinTargetを過ぎている場合はSpinWaitに移行する
        if (now >= spinTarget)
            break;

        LARGE_INTEGER dueTime;
        // dueTimeは100ナノ秒単位で指定する必要があるため、std::chrono::microsecondsに変換してから100ナノ秒単位に変換する
        // 負値は相対時間を表す
        dueTime.QuadPart =
            -std::chrono::duration_cast<std::chrono::microseconds>(spinTarget - now).count() * 10; // 100ナノ秒単位に変換するために10を掛ける

        // WaitableTimerをセットする
        SetWaitableTimer(
            m_frameTimer,
            &dueTime,
            0,
            nullptr,
            nullptr,
            FALSE
        );

        // spinTargetまではWaitableTimer
        // Timer または Window Message のどちらかで起床
        DWORD result = MsgWaitForMultipleObjectsEx(
            1,
            &m_frameTimer,
            INFINITE,
            QS_ALLINPUT,
            MWMO_INPUTAVAILABLE
        );

        // Window Messageで起床した場合はメッセージ処理してループ継続
        if (result == WAIT_OBJECT_0 + 1)
        {
            ProcessMessages();
            now = Clock::now();

            continue;
        }

        break;
    }

    // targetまでSpinWait
    while (Clock::now() < target)
    {
    }

}

void Application::RequestQuit()
{
    PostQuitMessage(0);
}

LRESULT Application::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // App のメニュー操作は Window が登録したコマンドへ配送する
    if (msg == WM_COMMAND && HIWORD(wParam) == 0 && lParam == 0 && s_instance &&
        s_instance->m_window.GetHandle() == hwnd)
    {
        // コマンドがモーダル表示で待機しても、次のフレームで待機分を進めない
        const auto startedAt = Clock::now();
        if (s_instance->m_window.ExecuteMenuCommand(LOWORD(wParam)))
        {
            s_instance->m_lastFrameTime += Clock::now() - startedAt;
            return 0;
        }
    }

    // Engine が処理済みのメッセージは、その結果を WindowProc から返す
    if (s_instance && s_instance->m_engineAPI && s_instance->m_engine)
    {
        const auto result = s_instance->m_engineAPI->ProcessMessage(s_instance->m_engine, hwnd, msg, wParam, lParam);
        if (result.handled)
            return result.value;
    }

    switch (msg)
    {
    case WM_CLOSE:
        // Engine の終了後に Finalize が Window を破棄する
        PostQuitMessage(0);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        break;
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

void Application::LoadEngine()
{
    // Dllロード
    m_engineModule = LoadLibraryW(L"Engine.dll");
    if (!m_engineModule)
        FailStartup(L"Could not load Engine.dll");

    // GetEngineAPI関数の取得
    auto getEngineAPIFunc = reinterpret_cast<const Hestia::EngineAPI*(*)()>(
        GetProcAddress(m_engineModule, "GetEngineAPI")
    );
    if (!getEngineAPIFunc)
        FailStartup(L"Engine.dll does not export GetEngineAPI");

    // Engineを初期化して作成。初期化の失敗はEngine内のFatalで終了するため、戻ったHandleは有効
    m_engineAPI = getEngineAPIFunc();
    Hestia::ApplicationAPI appAPI = CreateApplicationAPI();
    m_engine = m_engineAPI->Create(&appAPI);
}

void Application::UnloadEngine()
{
    // メニューは Engine.dll の関数を借用しているため、先に解除する
    m_window.ClearMenuCommands();
    if (m_engine)
    {
        if (m_engineAPI)
            m_engineAPI->Destroy(m_engine);
        m_engine = nullptr;
    }

    // Engine.dll 内のテーブルを参照しなくなってから解放する
    m_engineAPI = nullptr;

    if (m_engineModule)
    {
        FreeLibrary(m_engineModule);
        m_engineModule = nullptr;
    }
}
