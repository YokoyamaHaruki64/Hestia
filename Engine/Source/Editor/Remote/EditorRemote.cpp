/*=============================================================================

 File   : EditorRemote.cpp
 Desc   : 外部のプロセスからの命令を Named Pipe で受け取り、Editor の UI と同じ入口で実行する。

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Remote/EditorRemote.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sddl.h>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Asset/AssetDB.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Editor.h"
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Log/Logger.h"
#include "Profiler/Profiler.h"
#include "Scene/SceneSystem.h"
#include "Serialize/YamlFile.h"
#include "Utility/Include/RapidYamlIO.h"

namespace Hestia
{
    namespace
    {
        constexpr std::size_t MAX_REQUEST_BYTES = 1024 * 1024;     // 改行のないまま超えた接続は切る
        constexpr DWORD PIPE_BUFFER_BYTES = 64 * 1024;

        // Profiler のグラフと同じ見出しで、分類ごとの時間を出す
        constexpr std::array<const char*, static_cast<std::size_t>(MainBreakdownCategory::Count)> MAIN_CATEGORIES = {
            "Fixed Update", "ECS", "Script", "Editor UI", "Frame End", "Others", "Render Wait" };
        constexpr std::array<const char*, static_cast<std::size_t>(RenderBreakdownCategory::Count)> RENDER_CATEGORIES = {
            "Frame Setup", "Own Pass", "Submit", "Overlay Render", "Others", "Pass Wait", "GPU Wait" };
        constexpr std::array<const char*, static_cast<std::size_t>(RenderPassStage::Count)> RENDER_PASS_STAGES = {
            "Build", "Sort", "Record" };
        constexpr std::array<const char*, static_cast<std::size_t>(GpuBreakdownCategory::Count)> GPU_CATEGORIES = {
            "Shadow", "GBuffer", "Pre Lighting", "Lighting", "Forward Opaque", "Background", "Forward Transparent",
            "Post Process", "UI", "Overlay", "Others" };

        // 起動したユーザーだけに接続を許すセキュリティ記述子を作る。失敗は nullptr
        PSECURITY_DESCRIPTOR CreateUserOnlyDescriptor()
        {
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
                return nullptr;

            // トークンからユーザーの SID を取り出し、そのユーザーだけに全権を与える DACL を組む
            DWORD size = 0;
            GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            std::vector<std::byte> buffer(size);
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            LPWSTR sid = nullptr;
            if (size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size) &&
                ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &sid))
            {
                const std::wstring sddl = L"D:P(A;;GA;;;" + std::wstring(sid) + L")";
                if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
                    descriptor = nullptr;
                LocalFree(sid);
            }
            CloseHandle(token);
            return descriptor;
        }

        // ScopeEvent の区間を ms で返す
        double ScopeMs(const ScopeEvent& scope)
        {
            return std::chrono::duration<double, std::milli>(scope.end - scope.start).count();
        }

        // JSON の文字列値を書き込む。引用符を付け、数値や真偽値の表記と区別する
        void WriteString(ryml::NodeRef node, std::string_view value)
        {
            node.save(ryml::csubstr(value.data(), value.size()), ryml::VAL_DQUO);
        }

        // JSON の object に名前付きの子を足す。名前は Tree の Arena へ複製する
        ryml::NodeRef AppendChild(ryml::NodeRef parent, std::string_view key)
        {
            auto child = parent.append_child();
            child.save_key(ryml::csubstr(key.data(), key.size()), ryml::KEY_DQUO);
            return child;
        }

        // 1 フレーム分の Scope を、origin からの µs で区間の配列へ足す。全スレッドが同じ時計なので並べて比べられる
        void AppendTimelineScopes(ryml::NodeRef scopes, std::uint64_t frameId, std::span<const ScopeEvent> events,
            ProfileClock::time_point origin)
        {
            for (const auto& event : events)
            {
                auto item = scopes.append_child();
                item |= ryml::MAP;
                AppendChild(item, "frame") << frameId;
                AppendChild(item, "depth") << event.depth;
                AppendChild(item, "start") << std::chrono::duration<double, std::micro>(event.start - origin).count();
                AppendChild(item, "end") << std::chrono::duration<double, std::micro>(event.end - origin).count();
                WriteString(AppendChild(item, "name"), event.name);
            }
        }

        // 応答の Tree を 1 行の JSON にする
        std::string EmitLine(const ryml::Tree& tree)
        {
            auto text = ryml::emitrs_json<std::string>(tree);
            std::erase(text, '\n');
            return text;
        }

        // 失敗の応答を作る
        std::string ErrorResponse(ryml::ConstNodeRef id, std::string_view message)
        {
            ryml::Tree tree;
            auto root = tree.rootref();
            root |= ryml::MAP;
            if (id.readable() && id.has_val())
                AppendChild(root, "id").save(id.val());
            AppendChild(root, "ok").save("false");
            WriteString(AppendChild(root, "error"), message);
            return EmitLine(tree);
        }

        // 引数の文字列を取り出す。ないか文字列でなければ nullopt
        std::optional<std::string> ReadStringArgument(ryml::ConstNodeRef args, std::string_view name)
        {
            if (!args.readable() || !args.is_map())
                return std::nullopt;
            const auto node = args.find_child(ryml::csubstr(name.data(), name.size()));
            if (!node.readable() || !node.has_val())
                return std::nullopt;
            return std::string(YamlView(node.val()));
        }

        // 名前が一致する生存中の Entity を集める
        std::vector<EntityHandle> FindEntitiesByName(std::string_view name)
        {
            std::vector<EntityHandle> roots;
            std::vector<EntityHandle> entities;
            EntityHierarchy::CollectRoots(roots, &entities);
            std::erase_if(entities, [&](EntityHandle entity)
            {
                const auto* component = ECSSystem::GetComponent<const Name>(entity);
                return component == nullptr || component->value != name;
            });
            return entities;
        }
    }

    void EditorRemote::Start()
    {
        // プロセスIDを名前に含め、複数の Editor を同時に起動しても受け口がぶつからないようにする
        const auto name = L"\\\\.\\pipe\\Hestia.Editor." + std::to_wstring(GetCurrentProcessId());
        const auto descriptor = CreateUserOnlyDescriptor();
        if (!descriptor)
        {
            Logger::Warning("EditorRemote: could not create the security descriptor (Win32 " + std::to_string(GetLastError()) + ")");
            return;
        }
        SECURITY_ATTRIBUTES attributes{ sizeof(attributes), descriptor, FALSE };
        m_pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
            PIPE_BUFFER_BYTES, PIPE_BUFFER_BYTES, 0, &attributes);
        LocalFree(descriptor);
        m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (m_pipe == INVALID_HANDLE_VALUE || !m_stopEvent)
        {
            Logger::Warning("EditorRemote: could not create the pipe (Win32 " + std::to_string(GetLastError()) + ")");
            Stop();
            return;
        }

        m_thread = std::thread([this] { Run(); });
        Logger::Log("EditorRemote: listening on \\\\.\\pipe\\Hestia.Editor." + std::to_string(GetCurrentProcessId()));
    }

    void EditorRemote::Stop()
    {
        // 待機中の I/O と応答待ちを解いてから合流する
        if (m_stopEvent)
            SetEvent(m_stopEvent);
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
        }
        m_responded.notify_all();
        if (m_thread.joinable())
            m_thread.join();

        if (m_pipe != INVALID_HANDLE_VALUE)
            CloseHandle(std::exchange(m_pipe, INVALID_HANDLE_VALUE));
        if (m_stopEvent)
            CloseHandle(std::exchange(m_stopEvent, nullptr));
    }

    void EditorRemote::Process(Editor& editor)
    {
        CollectSample(editor);

        // 受信用スレッドが積んだ要求を取り出し、UI と同じ位置で実行する
        std::string request;
        {
            std::lock_guard lock(m_mutex);
            if (!m_request)
                return;
            request = std::move(*m_request);
            m_request.reset();
        }
        auto response = Execute(editor, request);
        {
            std::lock_guard lock(m_mutex);
            m_response = std::move(response);
        }
        m_responded.notify_one();
    }

    void EditorRemote::Run()
    {
        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent)
            return;

        while (WaitForSingleObject(m_stopEvent, 0) != WAIT_OBJECT_0)
        {
            // 接続を待つ。待つ前に接続済みなら ERROR_PIPE_CONNECTED で返る
            DWORD bytes = 0;
            ResetEvent(overlapped.hEvent);
            const BOOL connected = ConnectNamedPipe(m_pipe, &overlapped);
            if (!connected && GetLastError() != ERROR_PIPE_CONNECTED && !WaitIo(connected, overlapped, bytes))
            {
                DisconnectNamedPipe(m_pipe);
                continue;
            }

            // 切断されるまで、改行で区切った要求を 1 件ずつ渡して応答を書き戻す
            std::string received;
            bool open = true;
            while (open)
            {
                std::array<char, 4096> chunk;
                ResetEvent(overlapped.hEvent);
                if (!WaitIo(ReadFile(m_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), nullptr, &overlapped), overlapped, bytes))
                    break;
                received.append(chunk.data(), bytes);
                if (received.size() > MAX_REQUEST_BYTES)
                {
                    Logger::Warning("EditorRemote: dropped a client that sent a line over 1 MB");
                    break;
                }

                for (auto end = received.find('\n'); open && end != std::string::npos; end = received.find('\n'))
                {
                    auto line = received.substr(0, end);
                    received.erase(0, end + 1);
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();
                    if (line.empty())
                        continue;

                    auto response = Exchange(std::move(line));
                    if (!response)
                    {
                        CloseHandle(overlapped.hEvent);
                        return;
                    }
                    response->push_back('\n');
                    ResetEvent(overlapped.hEvent);
                    open = WaitIo(WriteFile(m_pipe, response->data(), static_cast<DWORD>(response->size()), nullptr, &overlapped),
                        overlapped, bytes);
                }
            }
            DisconnectNamedPipe(m_pipe);
        }
        CloseHandle(overlapped.hEvent);
    }

    bool EditorRemote::WaitIo(BOOL started, OVERLAPPED& overlapped, DWORD& bytes)
    {
        if (!started && GetLastError() != ERROR_IO_PENDING)
            return false;

        // 完了と停止のどちらか早い方を待ち、停止なら I/O を取り消して完了を見届ける
        const HANDLE handles[] = { overlapped.hEvent, m_stopEvent };
        if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0)
        {
            CancelIoEx(m_pipe, &overlapped);
            GetOverlappedResult(m_pipe, &overlapped, &bytes, TRUE);
            return false;
        }
        return GetOverlappedResult(m_pipe, &overlapped, &bytes, FALSE) != FALSE;
    }

    std::optional<std::string> EditorRemote::Exchange(std::string request)
    {
        // メインスレッドは 1 件ずつ処理するため、前の応答を受け取ってから次を渡す
        std::unique_lock lock(m_mutex);
        m_request = std::move(request);
        m_responded.wait(lock, [this] { return m_stopping || m_response.has_value(); });
        if (m_stopping)
            return std::nullopt;
        return std::exchange(m_response, std::nullopt);
    }

    std::string EditorRemote::Execute(Editor& editor, const std::string& request)
    {
        // 要求の形を確かめる。解析できない行も接続は切らずに理由を返す
        ryml::Tree input;
        std::string parseError;
        if (!ParseYaml(request, input, parseError, true) || !input.rootref().is_map())
            return ErrorResponse({}, parseError.empty() ? "Request must be a JSON object" : parseError);
        const auto root = input.crootref();
        const auto id = root.find_child("id");
        const auto args = root.find_child("args");
        const auto command = ReadStringArgument(root, "command");
        if (!command)
            return ErrorResponse(id, "Missing command");

        // 成功の応答の骨組みを作り、命令ごとに result を埋める
        ryml::Tree output;
        auto response = output.rootref();
        response |= ryml::MAP;
        if (id.readable() && id.has_val())
            AppendChild(response, "id").save(id.val());
        AppendChild(response, "ok").save("true");
        auto result = AppendChild(response, "result");
        result |= ryml::MAP;

        if (*command == "state")
        {
            // ツールバーと同じ確定状態と、計測の条件になる値を返す
            const auto state = editor.m_state;
            WriteString(AppendChild(result, "state"),
                state == EditorState::Edit ? "Edit" : state == EditorState::Play ? "Play" : "Pause");
            AppendChild(result, "building").save(editor.m_building ? "true" : "false");
            WriteString(AppendChild(result, "scene"), SceneSystem::GetCurrentScenePath());
            AppendChild(result, "sceneDirty").save(editor.m_files.IsSceneDirty() ? "true" : "false");
            const Profiler::ReadHistory history;
            AppendChild(result, "frame") << history.GetNewestFrameId();
            AppendChild(result, "workers") << history.GetJobSystemInfo().workerCount;
            const auto game = editor.GetGameScreenSize();
            auto gameView = AppendChild(result, "gameView");
            gameView |= ryml::SEQ;
            gameView.append_child() << game.x;
            gameView.append_child() << game.y;
            const auto scene = editor.m_sceneTarget.GetSize();
            auto sceneView = AppendChild(result, "sceneView");
            sceneView |= ryml::SEQ;
            sceneView.append_child() << scene.x;
            sceneView.append_child() << scene.y;
            AppendChild(result, "sampling").save(m_sample.status == RemoteSampleResult::Status::Pending ? "true" : "false");
            return EmitLine(output);
        }

        if (*command == "scene.open")
        {
            // 未保存の変更があると確認のダイアログで止まるため、リモートからは開かない
            const auto path = ReadStringArgument(args, "path");
            if (!path)
                return ErrorResponse(id, "scene.open requires args.path");
            if (!editor.CanEditScene())
                return ErrorResponse(id, "Scene can be opened only in Edit while not building");
            if (editor.m_files.IsSceneDirty())
                return ErrorResponse(id, "The current Scene has unsaved changes");
            const auto* database = editor.m_files.GetDatabase();
            const auto* info = database ? database->FindByPath(*path) : nullptr;
            if (!info || info->type != AssetType::Scene)
                return ErrorResponse(id, "Scene not found: " + *path);
            editor.OpenScene(*path);
            return EmitLine(output);
        }

        if (*command == "play")
        {
            // ツールバーのボタンと同じ要求を出す。確定は state で確かめる
            const auto mode = ReadStringArgument(args, "mode");
            if (mode == "play")
                editor.RequestAction(EditorState::Play);
            else if (mode == "stop")
                editor.RequestAction(EditorState::Edit);
            else if (mode == "pause")
                editor.RequestAction(EditorState::Pause);
            else
                return ErrorResponse(id, "play requires args.mode: play, stop or pause");
            return EmitLine(output);
        }

        if (*command == "script.set")
        {
            // Inspector と同じ編集コマンドを積む。値の型の確認と書き込みは実行時に Game 側が行う
            const auto entityName = ReadStringArgument(args, "entity");
            const auto scriptPath = ReadStringArgument(args, "script");
            const auto field = ReadStringArgument(args, "field");
            const auto valueNode = args.readable() && args.is_map() ? args.find_child("value") : ryml::ConstNodeRef{};
            const auto value = valueNode.readable() ? ReadYamlValue(valueNode) : std::nullopt;
            if (!entityName || !scriptPath || !field || !value)
                return ErrorResponse(id, "script.set requires args.entity, args.script, args.field and args.value");
            if (editor.m_building || !editor.m_scriptAPI || !editor.m_scriptRuntime)
                return ErrorResponse(id, "Scripts cannot be edited while building or without Game.dll");

            const auto* database = editor.m_files.GetDatabase();
            const auto* info = database ? database->FindByPath(*scriptPath) : nullptr;
            if (!info || info->type != AssetType::Script)
                return ErrorResponse(id, "Script not found: " + *scriptPath);
            const auto entities = FindEntitiesByName(*entityName);
            if (entities.size() != 1)
                return ErrorResponse(id, "Expected one Entity named '" + *entityName + "', found " + std::to_string(entities.size()));

            editor.m_commands.EnqueueSceneEdit(std::make_unique<SetScriptFieldCmd>(*editor.m_scriptAPI, editor.m_scriptRuntime,
                entities.front(), info->guid, *field, *value), *field);
            return EmitLine(output);
        }

        if (*command == "profiler.sample")
        {
            // 受け付けた次のフレームから数え、計測の条件も記録しておく
            const auto framesNode = args.readable() && args.is_map() ? args.find_child("frames") : ryml::ConstNodeRef{};
            std::uint32_t frames = 0;
            if (!ReadYamlNumber(framesNode, frames) || frames == 0)
                return ErrorResponse(id, "profiler.sample requires args.frames > 0");
            if (editor.m_state != EditorState::Play)
                return ErrorResponse(id, "profiler.sample requires Play");

            const Profiler::ReadHistory history;
            const auto info = history.GetJobSystemInfo();
            const auto game = editor.GetGameScreenSize();
            const auto scene = editor.m_sceneTarget.GetSize();
            m_sample = {};
            m_sample.status = RemoteSampleResult::Status::Pending;
            m_sample.requestedFrames = frames;
            m_sample.firstFrameId = Profiler::GetCurrentFrame().frameId + 1;
            m_sample.nextFrameId = m_sample.firstFrameId;
            m_sample.scene = SceneSystem::GetCurrentScenePath();
            m_sample.workers = info.workerCount;
            m_sample.physicalCores = info.physicalCores;
            m_sample.logicalCores = info.logicalCores;
            m_sample.gameView[0] = game.x;
            m_sample.gameView[1] = game.y;
            m_sample.sceneView[0] = scene.x;
            m_sample.sceneView[1] = scene.y;
            return EmitLine(output);
        }

        if (*command == "profiler.result")
        {
            // 集計中・失敗は状態だけを返し、完了なら条件と値を返す
            using Status = RemoteSampleResult::Status;
            const auto& sample = m_sample;
            WriteString(AppendChild(result, "status"), sample.status == Status::None ? "none" :
                sample.status == Status::Pending ? "pending" : sample.status == Status::Done ? "done" : "failed");
            AppendChild(result, "frames") << sample.frames;
            if (sample.status == Status::Failed)
                WriteString(AppendChild(result, "error"), sample.error);
            if (sample.status != Status::Done)
                return EmitLine(output);

            auto conditions = AppendChild(result, "conditions");
            conditions |= ryml::MAP;
            WriteString(AppendChild(conditions, "configuration"), "Editor");
            WriteString(AppendChild(conditions, "scene"), sample.scene);
            AppendChild(conditions, "workers") << sample.workers;
            AppendChild(conditions, "physicalCores") << sample.physicalCores;
            AppendChild(conditions, "logicalCores") << sample.logicalCores;
            auto gameView = AppendChild(conditions, "gameView");
            gameView |= ryml::SEQ;
            gameView.append_child() << sample.gameView[0];
            gameView.append_child() << sample.gameView[1];
            auto sceneView = AppendChild(conditions, "sceneView");
            sceneView |= ryml::SEQ;
            sceneView.append_child() << sample.sceneView[0];
            sceneView.append_child() << sample.sceneView[1];
            AppendChild(conditions, "firstFrame") << sample.firstFrameId;
            AppendChild(conditions, "lastFrame") << sample.nextFrameId - 1;

            // Timeline に載せる代表として、Frame Time が平均にいちばん近いフレームを選ぶ
            const double meanFrameTime = sample.times.at("Frame Time").sum / sample.frames;
            const auto representative = std::ranges::min_element(sample.frameTimes, {},
                [meanFrameTime](const auto& entry) { return std::abs(entry.second - meanFrameTime); });
            AppendChild(result, "representativeFrame") << representative->first;

            auto times = AppendChild(result, "times");
            times |= ryml::MAP;
            for (const auto& [name, stat] : sample.times)
            {
                auto item = AppendChild(times, name);
                item |= ryml::MAP;
                AppendChild(item, "avg") << stat.sum / sample.frames;
                AppendChild(item, "max") << stat.max;
            }
            auto counters = AppendChild(result, "counters");
            counters |= ryml::MAP;
            for (const auto& [name, stat] : sample.counters)
            {
                auto item = AppendChild(counters, name);
                item |= ryml::MAP;
                AppendChild(item, "min") << stat.min;
                AppendChild(item, "max") << stat.max;
            }
            return EmitLine(output);
        }

        if (*command == "profiler.timeline")
        {
            // 指定フレームと前後のフレームの Scope を、Profiler の履歴にあるうちに取り出す
            std::uint64_t center = 0;
            std::uint32_t before = 1;
            std::uint32_t after = 1;
            const auto readArgument = [&args](const char* name, auto& value)
            {
                const auto node = args.readable() && args.is_map() ? args.find_child(ryml::to_csubstr(name)) : ryml::ConstNodeRef{};
                return !node.readable() || ReadYamlNumber(node, value);
            };
            if (!readArgument("frame", center) || center == 0)
                return ErrorResponse(id, "profiler.timeline requires args.frame > 0");
            if (!readArgument("before", before) || !readArgument("after", after))
                return ErrorResponse(id, "profiler.timeline requires numeric args.before and args.after");

            const Profiler::ReadHistory history;
            const auto* centerFrame = history.Find(center);
            if (!centerFrame || !centerFrame->IsComplete())
                return ErrorResponse(id, "The frame is not in the Profiler history");

            // 時刻の原点は指定フレームの Main の開始。前後のフレームは届いている分だけ載せる
            const auto origin = centerFrame->main.start;
            const auto threadCount = centerFrame->workers.size() + 2;
            AppendChild(result, "frame") << center;
            auto frames = AppendChild(result, "frames");
            frames |= ryml::SEQ;
            auto threads = AppendChild(result, "threads");
            threads |= ryml::SEQ;
            std::vector<ryml::NodeRef> threadScopes;
            threadScopes.reserve(threadCount);
            for (std::size_t index = 0; index < threadCount; ++index)
            {
                auto thread = threads.append_child();
                thread |= ryml::MAP;
                WriteString(AppendChild(thread, "name"), index == 0 ? std::string("Main") : index == 1 ? std::string("Render") :
                    "Worker " + std::to_string(index - 1));
                auto scopes = AppendChild(thread, "scopes");
                scopes |= ryml::SEQ;
                threadScopes.push_back(scopes);
            }

            // GPU の区間はフレームごとの GPU の時計なので、CPU の行と分けて出す
            auto gpu = AppendChild(result, "gpu");
            gpu |= ryml::SEQ;
            const auto first = center > before ? center - before : 1;
            for (auto frameId = first; frameId <= center + after; ++frameId)
            {
                const auto* frame = history.Find(frameId);
                if (!frame || !frame->IsComplete())
                    continue;

                frames.append_child() << frameId;
                AppendTimelineScopes(threadScopes[0], frameId, frame->main.scopes, origin);
                AppendTimelineScopes(threadScopes[1], frameId, frame->render.scopes, origin);
                for (std::size_t worker = 0; worker < frame->workers.size() && worker + 2 < threadCount; ++worker)
                    AppendTimelineScopes(threadScopes[worker + 2], frameId, frame->workers[worker].scopes, origin);

                if (!frame->HasGpu())
                    continue;
                for (const auto& scope : frame->gpu.scopes)
                {
                    auto item = gpu.append_child();
                    item |= ryml::MAP;
                    AppendChild(item, "frame") << frameId;
                    AppendChild(item, "depth") << scope.depth;
                    AppendChild(item, "start") << scope.startMs * 1000.0;
                    AppendChild(item, "end") << scope.endMs * 1000.0;
                    WriteString(AppendChild(item, "name"), scope.name);
                }
            }
            return EmitLine(output);
        }

        return ErrorResponse(id, "Unknown command: " + *command);
    }

    void EditorRemote::CollectSample(const Editor& editor)
    {
        if (m_sample.status != RemoteSampleResult::Status::Pending)
            return;

        // Stop で Play のフレームが途切れた計測は続けられない
        if (editor.m_state == EditorState::Edit)
        {
            m_sample.status = RemoteSampleResult::Status::Failed;
            m_sample.error = "Play stopped before the sample completed";
            return;
        }

        // GPU の値は数フレーム遅れて届くため、そろったフレームだけを番号順に取り込む
        const Profiler::ReadHistory history;
        while (m_sample.frames < m_sample.requestedFrames)
        {
            const auto* frame = history.Find(m_sample.nextFrameId);
            if (!frame)
            {
                if (m_sample.nextFrameId < history.GetOldestFrameId())
                {
                    m_sample.status = RemoteSampleResult::Status::Failed;
                    m_sample.error = "Frames left the Profiler history before they were collected";
                }
                return;
            }
            if (!frame->IsComplete() || !frame->HasGpu())
                return;

            AddSampleFrame(*frame);
            ++m_sample.nextFrameId;
            ++m_sample.frames;
        }
        m_sample.status = RemoteSampleResult::Status::Done;
    }

    void EditorRemote::AddSampleFrame(const FrameRecord& frame)
    {
        // 時間は 1 フレームの合計を名前ごとにまとめてから、平均と最大に加える
        m_sample.frameTimes.emplace_back(frame.frameId, frame.frameTimeMs);
        std::unordered_map<std::string, double> times;
        times["Frame Time"] = frame.frameTimeMs;
        times["Main Work"] = frame.main.workMs;
        times["Render Work"] = frame.render.workMs;
        times["GPU Work"] = frame.gpu.workMs;
        times["Main Job Wait"] = frame.jobs.mainJobWaitMs;
        for (std::size_t index = 0; index < MAIN_CATEGORIES.size(); ++index)
            times[std::string("Main/") + MAIN_CATEGORIES[index]] = frame.main.breakdown[index];
        for (std::size_t index = 0; index < RENDER_CATEGORIES.size(); ++index)
            times[std::string("Render/") + RENDER_CATEGORIES[index]] = frame.render.breakdown[index];
        for (std::size_t index = 0; index < RENDER_PASS_STAGES.size(); ++index)
            times[std::string("Render Passes/") + RENDER_PASS_STAGES[index]] = frame.renderPasses[index];
        for (std::size_t index = 0; index < GPU_CATEGORIES.size(); ++index)
            times[std::string("GPU/") + GPU_CATEGORIES[index]] = frame.gpu.breakdown[index];

        // Scope はスレッドごとに名前で合計する。現れないフレームは 0 として平均に入る。
        // 並列の処理は、待つ間に手伝ったジョブが同じ名前で入れ子になるため、二重に数えないよう外側だけを足す
        const auto addScopes = [&times](const std::string& prefix, const auto& scopes, const auto& durationMs)
        {
            for (const auto& scope : scopes)
            {
                auto ancestor = scope.parentIndex;
                while (ancestor != NO_PARENT_SCOPE && std::string_view(scopes[ancestor].name) != scope.name)
                    ancestor = scopes[ancestor].parentIndex;
                if (ancestor == NO_PARENT_SCOPE)
                    times[prefix + scope.name] += durationMs(scope);
            }
        };
        addScopes("Main Scope/", frame.main.scopes, ScopeMs);
        addScopes("Render Scope/", frame.render.scopes, ScopeMs);
        addScopes("GPU Scope/", frame.gpu.scopes, [](const GpuScopeEvent& scope) { return scope.endMs - scope.startMs; });
        double busyMs = 0.0;
        for (const auto& worker : frame.workers)
        {
            busyMs += worker.busyMs;
            addScopes("Worker Scope/", worker.scopes, ScopeMs);
        }

        // Worker Utilization は Profiler のグラフと同じ式で、ワーカーがいる場合だけ出す
        if (!frame.workers.empty() && frame.frameTimeMs > 0.0f)
            times["Worker Utilization %"] = std::min(100.0,
                100.0 * busyMs / (static_cast<double>(frame.workers.size()) * frame.frameTimeMs));

        for (const auto& [name, value] : times)
        {
            auto& stat = m_sample.times[name];
            stat.sum += value;
            stat.max = std::max(stat.max, value);
        }

        // 件数は変更の前後の一致を確かめるため、最小と最大を残す
        std::uint64_t shadowDrawCalls = 0;
        for (const auto& item : frame.renderStats)
        {
            if (item.kind == RenderStatsKind::LightShadow && item.parentIndex != NO_RENDER_STATS &&
                frame.renderStats[item.parentIndex].kind == RenderStatsKind::Camera)
                shadowDrawCalls += item.render.drawCalls;
        }
        const std::pair<const char*, double> counters[] = {
            { "Draw Calls", static_cast<double>(frame.renderTotal.drawCalls) },
            { "Batches", static_cast<double>(frame.renderTotal.batches) },
            { "Instances", static_cast<double>(frame.renderTotal.instances) },
            { "Triangles", static_cast<double>(frame.renderTotal.triangles) },
            { "Shadow Draw Calls", static_cast<double>(shadowDrawCalls) },
            { "Static Candidates", static_cast<double>(frame.cullingTotal.staticCandidates) },
            { "Static Visible", static_cast<double>(frame.cullingTotal.staticVisible) },
            { "Dynamic Candidates", static_cast<double>(frame.cullingTotal.dynamicCandidates) },
            { "Dynamic Visible", static_cast<double>(frame.cullingTotal.dynamicVisible) },
            { "Jobs", static_cast<double>(frame.jobs.jobCount) },
        };
        for (const auto& [name, value] : counters)
        {
            const auto [entry, added] = m_sample.counters.try_emplace(name, RemoteSampleResult::CountStat{ value, value });
            entry->second.min = std::min(entry->second.min, value);
            entry->second.max = std::max(entry->second.max, value);
        }
    }
}
