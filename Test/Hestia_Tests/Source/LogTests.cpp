/*=============================================================================

 File   : LogTests.cpp
 Desc   : ログの書式・順序・並行受付・切り離し・Fatal の終了を、書き出したファイルで検証する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <latch>
#include <source_location>
#include <string>
#include <thread>
#include <vector>

#include "API/LogAPI.h"
#include "Log/Logger.h"
#include "Log/LogSystem.h"

namespace
{
    class LogSystemTest : public ::testing::Test
    {
    protected:
        // death test の子プロセスも同じ場所へ書くよう、テスト名から決まる一時フォルダーを使う
        void SetUp() override
        {
            const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
            m_directory = std::filesystem::temp_directory_path() / "Hestia_Tests" /
                (std::string(info->test_suite_name()) + "." + info->name());
            std::filesystem::remove_all(m_directory);
            std::filesystem::create_directories(m_directory);
        }

        void TearDown() override
        {
            m_system.Finalize();
            std::error_code error;
            std::filesystem::remove_all(m_directory, error);
        }

        Hestia::LogSettings Settings() const
        {
            return { m_directory / "output.log", 4096 };
        }

        static std::string Read(const std::filesystem::path& filePath)
        {
            std::ifstream stream(filePath, std::ios::binary);
            return { std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
        }

        static std::ptrdiff_t CountLines(const std::string& text)
        {
            return std::count(text.begin(), text.end(), '\n');
        }

        std::filesystem::path m_directory;
        Hestia::LogSystem m_system;
    };

    using LogSystemDeathTest = LogSystemTest;

    TEST_F(LogSystemTest, FinalizeSavesAllRecordsInOrderAndAppendsWithoutLosingCallSite)
    {
        RecordProperty("target", "LogAPI source forwarding / LogSystem::Finalize / LogProcess");
        const auto settings = Settings();
        {
            std::ofstream stream(settings.filePath, std::ios::binary);
            stream << "existing-content\n";
        }

        // Game 向けのテーブルから渡した呼び出し位置と、Logger の直接呼び出しを混ぜて記録する
        m_system.Initialize(settings);
        const Hestia::LogAPI api = Hestia::CreateLogAPI();
        const auto source = std::source_location::current();
        std::string message = "日本語\n次の行";
        api.Log(message, source);
        message.assign("changed");
        api.Warning("literal\\ntext", source);
        api.Error("error", source);
        for (int index = 0; index < 100; ++index)
            Hestia::Logger::Log("record-" + std::to_string(index) + "-end", source);
        m_system.Finalize();

        // 既存の内容に追記し、本文の改行は2スペース下げた次行にする
        const auto output = Read(settings.filePath);
        EXPECT_TRUE(output.starts_with("existing-content\n"));
        EXPECT_NE(output.find(")\n  日本語\n  次の行\n"), std::string::npos);
        EXPECT_EQ(output.find("changed"), std::string::npos);
        EXPECT_NE(output.find(")\n  literal\\ntext\n"), std::string::npos);
        EXPECT_NE(output.find("[Warning]"), std::string::npos);
        EXPECT_NE(output.find("[Error]"), std::string::npos);
        EXPECT_NE(output.find(std::to_string(source.line())), std::string::npos);
        EXPECT_NE(output.find("LogTests.cpp"), std::string::npos);
        EXPECT_NE(output.find(source.function_name()), std::string::npos);
        EXPECT_NE(output.find("Z]"), std::string::npos);
        EXPECT_NE(output.find("[thread:"), std::string::npos);

        // 1記録はヘッダー行と本文行。既存1行＋2行の本文1件＋1行の本文102件
        EXPECT_EQ(CountLines(output), 1 + 3 + 2 * 102);

        // 受け付けた順に書き出す
        std::size_t previous = 0;
        for (int index = 0; index < 100; ++index)
        {
            const auto position = output.find("record-" + std::to_string(index) + "-end", previous);
            ASSERT_NE(position, std::string::npos);
            previous = position + 1;
        }
    }

    TEST_F(LogSystemTest, FinalizeAfterConcurrentProducersSavesEveryAcceptedRecord)
    {
        RecordProperty("target", "Logger multi-thread recording / LogSystem::Finalize");
        const auto settings = Settings();
        m_system.Initialize(settings);

        // 4スレッドから同時に記録する
        constexpr int PRODUCER_COUNT = 4;
        constexpr int RECORDS_PER_PRODUCER = 64;
        std::latch start(1);
        std::vector<std::thread> producers;
        for (int producer = 0; producer < PRODUCER_COUNT; ++producer)
        {
            producers.emplace_back([producer, &start]
            {
                start.wait();
                for (int index = 0; index < RECORDS_PER_PRODUCER; ++index)
                {
                    Hestia::Logger::Log("producer-" + std::to_string(producer)
                        + "-record-" + std::to_string(index) + "-end");
                }
            });
        }
        start.count_down();
        for (auto& producer : producers)
            producer.join();
        m_system.Finalize();

        // 全件が残り、スレッドごとの順序も保たれる
        const auto output = Read(settings.filePath);
        EXPECT_EQ(CountLines(output), PRODUCER_COUNT * RECORDS_PER_PRODUCER * 2);
        for (int producer = 0; producer < PRODUCER_COUNT; ++producer)
        {
            std::size_t previous = 0;
            for (int index = 0; index < RECORDS_PER_PRODUCER; ++index)
            {
                const auto position = output.find("producer-" + std::to_string(producer)
                    + "-record-" + std::to_string(index) + "-end", previous);
                ASSERT_NE(position, std::string::npos);
                previous = position + 1;
            }
        }
    }

    TEST_F(LogSystemTest, DisconnectedLoggerIgnoresRecordsAndSystemCanBeReinitialized)
    {
        RecordProperty("target", "Logger detached recording / LogSystem::Finalize / LogSystem::Initialize");
        const auto settings = Settings();

        // 接続前と切り離し後の記録はどこにも書かれない
        Hestia::Logger::Log("before");
        m_system.Initialize(settings);
        Hestia::Logger::Log("owner");
        m_system.Finalize();
        Hestia::Logger::Error("after");
        m_system.Finalize();

        // 同じ System をもう一度初期化すると、記録を再び受け付ける
        m_system.Initialize(settings);
        Hestia::Logger::Log("reinitialized");
        m_system.Finalize();

        const auto output = Read(settings.filePath);
        EXPECT_EQ(output.find("before"), std::string::npos);
        EXPECT_NE(output.find("owner"), std::string::npos);
        EXPECT_EQ(output.find("after"), std::string::npos);
        EXPECT_NE(output.find("reinitialized"), std::string::npos);
    }

    TEST_F(LogSystemDeathTest, FatalWritesTheRecordBeforeTerminating)
    {
        RecordProperty("target", "Logger::Fatal");
        const auto settings = Settings();

        // 子プロセスで Fatal を呼び、標準エラーの本文と終了コードを確かめる
        EXPECT_EXIT(
            {
                m_system.Initialize(settings);
                Hestia::Logger::Fatal("fatal-record");
            },
            ::testing::ExitedWithCode(1), "Fatal: fatal-record");

        // 終了前に記録をファイルへ書き終えている
        const auto output = Read(settings.filePath);
        EXPECT_NE(output.find("[Fatal]"), std::string::npos);
        EXPECT_NE(output.find("fatal-record"), std::string::npos);
    }

    TEST_F(LogSystemDeathTest, OpenFailureIsFatal)
    {
        RecordProperty("target", "LogSystem::Initialize");
        auto settings = Settings();
        settings.filePath = m_directory / "missing" / "output.log";

        EXPECT_EXIT(m_system.Initialize(settings), ::testing::ExitedWithCode(1), "Could not open the log file");
    }
}
