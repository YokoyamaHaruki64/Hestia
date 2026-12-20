/*=============================================================================

 File   : EngineTests.cpp
 Desc   : Engine API の Handle を受け取る関数の契約を検証する。
          Engine の生成には App の Window が要るため、生成から破棄までは smoke で確かめる。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "Utility/Include/WindowsHeaders.h"

#include <gtest/gtest.h>

#include <objbase.h>

#include "API/EngineAPI.h"

namespace
{
    /// @brief テストプロセスのメインスレッドで、App の Editor 構成と同じ STA の COM を1回だけ初期化する
    /// @note Texture の読み込み（DirectXTex の WIC）が使う。テストごとに初期化と解除を繰り返すと、
    /// DirectXTex がプロセス全体で保持する WIC ファクトリが解除後の COM を使って落ちる
    class ComEnvironment : public ::testing::Environment
    {
    public:
        void SetUp() override
        {
            ASSERT_TRUE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)));
        }
    };

    ::testing::Environment* const COM_ENVIRONMENT = ::testing::AddGlobalTestEnvironment(new ComEnvironment);

    TEST(EngineAPI, NullHandleIsIgnoredByNonCreatingFunctions)
    {
        RecordProperty("target", "EngineAPI::ProcessMessage / FixedUpdate / FrameExecute / Destroy");
        const Hestia::EngineAPI* engineAPI = GetEngineAPI();
        ASSERT_NE(engineAPI, nullptr);
        engineAPI->ProcessMessage(nullptr, nullptr, WM_NULL, 0, 0);
        engineAPI->FixedUpdate(nullptr, 0.0f);
        engineAPI->FrameExecute(nullptr, 0.0f);
        engineAPI->Destroy(nullptr);
    }
}
