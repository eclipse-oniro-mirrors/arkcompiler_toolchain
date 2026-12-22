/**
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>
#if defined(PANDA_TARGET_UNIX)
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "gtest/gtest.h"
#include "assembly-emitter.h"
#include "assembly-parser.h"
#include "connection/server_endpoint_base.h"
#include "connection/ohos_ws/ohos_ws_server.h"
#include "debugger/breakpoint_storage.h"
#include "debugger/debuggable_thread.h"
#include "error.h"
#include "include/runtime.h"
#include "include/runtime_options.h"
#include "include/thread_scopes.h"
#include "init.h"
#include "inspector.h"
#include "libarkbase/utils/json_parser.h"
#include "libarkbase/utils/logger.h"
#include "source_manager.h"
#include "types/location.h"

namespace ark::tooling::inspector::test {
namespace {
class RecordingEndpoint final : public ServerEndpointBase {
public:
    using EndpointBase::OnResult;
    using EndpointBase::Call;
    using ServerEndpointBase::Call;

    bool ParseMessage(const std::string &msg) override
    {
        HandleMessage(msg);
        return true;
    }

    void SendMessage(const std::string &msg) override
    {
        if (IsSyncMode()) {
            SetSyncResponse(msg);
        } else {
            std::lock_guard<std::mutex> lock(messageMutex);
            messages.push_back(msg);
            if (onPaused && msg.find("Debugger.paused") != std::string::npos) {
                onPaused();
            }
        }
    }

    void Connect(bool accepted)
    {
        onValidate_();
        if (accepted) {
            onOpen_();
        } else {
            onFail_();
        }
    }

    std::vector<std::string> messages;
    std::function<void()> onPaused;

private:
    std::mutex messageMutex;
};

class DebuggerStateTest : public testing::Test {
protected:
    void SetUp() override
    {
        RuntimeOptions options;
        options.SetShouldInitializeIntrinsics(false);
        options.SetShouldLoadBootPandaFiles(false);
        ASSERT_TRUE(Runtime::Create(options));
        Runtime::GetCurrent()->SetDebugMode(true);
    }

    void TearDown() override
    {
        Runtime::Destroy();
    }
};

TEST_F(DebuggerStateTest, OnlyAttachedThreadsPublishConsoleEvents)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto *managedThread = ManagedThread::GetCurrent();
    PtThread thread(managedThread);
    ScopedManagedCodeThread managed(managedThread);
    PtLocation location("test.abc", panda_file::File::EntityId(1), 0, 1);
    inspector.ConsoleCall(thread, ConsoleCallType::INFO, 1, {});
    inspector.FramePop(thread, nullptr, false);
    inspector.Exception(thread, nullptr, location, nullptr, nullptr, location);
    EXPECT_TRUE(endpoint.messages.empty());

    inspector.ThreadStart(thread);
    endpoint.messages.clear();
    inspector.FramePop(thread, nullptr, false);
    inspector.Exception(thread, nullptr, location, nullptr, nullptr, location);
    inspector.NativeMethodCall(thread, nullptr);
    EXPECT_TRUE(endpoint.messages.empty());
    constexpr int timestamp = 23;
    const std::pair<ConsoleCallType, std::string> levels[] = {
        {ConsoleCallType::LOG, "log"}, {ConsoleCallType::DEBUG, "debug"}, {ConsoleCallType::INFO, "info"},
        {ConsoleCallType::ERROR, "error"}, {ConsoleCallType::WARNING, "warning"}};
    for (const auto &[type, label] : levels) {
        endpoint.messages.clear();
        inspector.ConsoleCall(thread, type, timestamp, {TypedValue::I32(42)});
        ASSERT_EQ(endpoint.messages.size(), 1U);
        const auto &event = endpoint.messages.front();
        EXPECT_NE(event.find("Runtime.consoleAPICalled"), std::string::npos);
        EXPECT_NE(event.find(R"("type":")" + label + '"'), std::string::npos);
        EXPECT_NE(event.find(R"("timestamp":23)"), std::string::npos);
        EXPECT_NE(event.find(R"("value":42)"), std::string::npos);
    }
    inspector.ThreadEnd(thread);
    endpoint.messages.clear();
    inspector.ConsoleCall(thread, ConsoleCallType::WARNING, timestamp + 1, {});
    EXPECT_TRUE(endpoint.messages.empty());
}

TEST_F(DebuggerStateTest, StaticFramesReflectThreadRegistration)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto *managedThread = ManagedThread::GetCurrent();
    PtThread thread(managedThread);
    ScopedManagedCodeThread managed(managedThread);
    EXPECT_EQ(inspector.GetStaticCallFrames().response, nullptr);
    inspector.ThreadStart(thread);
    auto response = inspector.GetStaticCallFrames();
    std::unique_ptr<char, decltype(&free)> buffer(response.response, &free);
    ASSERT_NE(buffer, nullptr);
    std::string message(buffer.get(), response.size);
    EXPECT_NE(message.find("Debugger.mixedStack"), std::string::npos);
    EXPECT_NE(message.find(R"("nativePointer":[])"), std::string::npos);
    EXPECT_NE(message.find(R"("callFrames":[])"), std::string::npos);
    inspector.ThreadEnd(thread);
    EXPECT_EQ(inspector.GetStaticCallFrames().response, nullptr);
}

TEST_F(DebuggerStateTest, MissingDebugInfoIsHandledWithAndWithoutDiagnostics)
{
    const bool initialized = Logger::IsInitialized();
    if (!initialized) {
        Logger::InitializeDummyLogging();
    }
    auto originalLevel = Logger::GetLevel();
    Logger::SetLevel(Logger::Level::ERROR);
    bool enabled = Logger::IsLoggingOn(Logger::Level::ERROR, Logger::Component::DEBUGGER);
    Logger::EnableComponent(Logger::Component::DEBUGGER);
    for (auto level : {Logger::Level::ERROR, Logger::Level::FATAL}) {
        Logger::SetLevel(level);
        EXPECT_FALSE(HandleError(Error(Error::Type::FRAME_NOT_FOUND, "missing frame")));
        SourceManager sources;
        EXPECT_TRUE(sources.GetSourceFileName(0).empty());
        DebugInfoCache cache;
        SourceFileSet files;
        std::unordered_multimap<PtLocation, BreakpointId, HashLocation> locations;
        Breakpoint breakpoint(1, [](auto, auto) { return true; }, 1, true);
        EXPECT_FALSE(breakpoint.SetLocations(files, cache, locations));
        EXPECT_TRUE(locations.empty());
    }
    if (!enabled) {
        Logger::DisableComponent(Logger::Component::DEBUGGER);
    }
    Logger::SetLevel(originalLevel);
    if (!initialized) {
        Logger::Destroy();
    }
}

TEST_F(DebuggerStateTest, StaticInspectorCanBeStoppedAndStartedAgain)
{
    EXPECT_TRUE(IsStaticRuntimeOnCurrentThread());
    EXPECT_EQ(StopDebugger(), 1);
    StopInspector();
    WaitForDebugger();
    EXPECT_EQ(GetStaticCallFrames().response, nullptr);
    EXPECT_EQ(OperateJsDebugMessageForStatic("{}").response, nullptr);

    ASSERT_EQ(StartDebugger(0), 0);
    EXPECT_EQ(StartDebugger(0), 1);
    EXPECT_EQ(OperateJsDebugMessageForStatic(nullptr).response, nullptr);
    EXPECT_EQ(GetStaticCallFrames().response, nullptr);
    EXPECT_EQ(StopDebugger(), 0);

    InitializeInspector(nullptr);
    EXPECT_EQ(StartDebugger(0), 1);
    StopInspector();
    EXPECT_EQ(StopDebugger(), 1);
}

#if defined(PANDA_TARGET_UNIX)
TEST_F(DebuggerStateTest, WebSocketServerDispatchesAfterHandshake)
{
    OhosWsServer server;
    EXPECT_TRUE(server.Start());
    server.InitEndPoint(nullptr);
    EXPECT_FALSE(server.ParseMessage("{}"));
    auto socket = std::make_shared<OHOS::ArkCompiler::Toolchain::WebSocketServer>();
    server.InitEndPoint(socket);
    EXPECT_FALSE(server.StartForSocketpair(-1));
    int pair[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    ASSERT_TRUE(server.StartForSocketpair(pair[0]));
    constexpr char request[] = "GET / HTTP/1.1\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
                               "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    constexpr auto size = sizeof(request) - 1;
    ASSERT_EQ(write(pair[1], request, size), static_cast<ssize_t>(size));
    EXPECT_TRUE(server.ParseMessage(R"({"id":1,"method":"Missing.event"})"));
    ASSERT_TRUE(socket->IsConnected());
    auto reply = server.RunSync(R"({"id":2,"method":"Missing.request"})");
    EXPECT_NE(reply.find(R"("id":2)"), std::string::npos);
    EXPECT_NE(reply.find("-32601"), std::string::npos);
    EXPECT_TRUE(server.Stop());
    socket->Close();
    close(pair[1]);
}
#endif

TEST_F(DebuggerStateTest, UnsupportedAndMalformedMessages)
{
    RecordingEndpoint endpoint;
    for (auto input : {"not json", "{}", R"({"method":"a","result":{}})", R"({"result":{}})",
                       R"({"id":42,"result":{}})"}) {
        endpoint.ParseMessage(input);
    }
    EXPECT_TRUE(endpoint.messages.empty());
    endpoint.ParseMessage(R"({"method":"Unknown.event"})");
    endpoint.ParseMessage(R"({"id":7,"method":"Unknown.request"})");
    ASSERT_EQ(endpoint.messages.size(), 2U);
    EXPECT_EQ(endpoint.messages[0].find(R"("id":)"), std::string::npos);
    EXPECT_NE(endpoint.messages[1].find(R"("id":7)"), std::string::npos);
    EXPECT_NE(endpoint.messages[1].find("Unsupported method: Unknown.request"), std::string::npos);
    EXPECT_NE(endpoint.messages[1].find("-32601"), std::string::npos);
}

TEST_F(DebuggerStateTest, RegisteredCallsReturnTypedEmptyAndErrorResponses)
{
    RecordingEndpoint endpoint;
    endpoint.OnCallImpl("Test.loc", [](const auto &session, const JsonObject &params) -> Server::MethodResponse {
        EXPECT_EQ(session, "42");
        auto *line = params.GetValue<JsonObject::NumT>("line");
        EXPECT_NE(line, nullptr);
        constexpr int sourceLine = 2;
        constexpr int sourceColumn = 5;
        return std::unique_ptr<JsonSerializable>(std::make_unique<Location>(sourceLine, sourceColumn));
    });
    endpoint.OnCallImpl("Test.empty", [](const auto &, const auto &) -> Server::MethodResponse {
        return std::unique_ptr<JsonSerializable> {};
    });
    endpoint.OnCallImpl("Test.error", [](const auto &, const auto &) -> Server::MethodResponse {
        return Unexpected(JRPCError(std::string("bad params"), ErrorCode::INVALID_PARAMS));
    });
    endpoint.ParseMessage(R"({"method":"Test.empty"})");
    EXPECT_TRUE(endpoint.messages.empty());
    endpoint.ParseMessage(R"({"id":0,"sessionId":"42","method":"Test.loc","params":{"line":4}})");
    ASSERT_EQ(endpoint.messages.size(), 1U);
    EXPECT_NE(endpoint.messages.back().find(R"("sessionId":"42")"), std::string::npos);
    EXPECT_NE(endpoint.messages.back().find(R"("lineNumber":4)"), std::string::npos);
    EXPECT_EQ(endpoint.RunSync(R"({"id":3,"method":"Test.empty"})"), R"({"id":3,"result":{}})");
    auto error = endpoint.RunSync(R"({"id":4,"method":"Test.error","sessionId":"7"})");
    EXPECT_NE(error.find("-32602"), std::string::npos);
    EXPECT_NE(error.find("bad params"), std::string::npos);
    EXPECT_NE(error.find(R"("sessionId":"7")"), std::string::npos);
}

TEST_F(DebuggerStateTest, OutgoingRequestsAndOneShotResults)
{
    RecordingEndpoint endpoint;
    int calls = 0;
    endpoint.OnResult(8, [&calls](const JsonObject &result) {
        ++calls;
        EXPECT_NE(result.GetValue<JsonObject::BoolT>("ok"), nullptr);
    });
    endpoint.ParseMessage(R"({"id":7,"result":{}})");
    EXPECT_EQ(calls, 0);
    endpoint.ParseMessage(R"({"id":8,"result":{"ok":true}})");
    endpoint.ParseMessage(R"({"id":8,"result":{}})");
    EXPECT_EQ(calls, 1);
    constexpr int attachRequestId = 8;
    endpoint.Call("s", attachRequestId, "Target.attachedToTarget");
    endpoint.Call("Target.detachedFromTarget");
    ASSERT_EQ(endpoint.messages.size(), 2U);
    EXPECT_NE(endpoint.messages.front().find(R"("id":8)"), std::string::npos);
    EXPECT_NE(endpoint.messages.front().find(R"("sessionId":"s")"), std::string::npos);
    EXPECT_EQ(endpoint.messages.back().find("sessionId"), std::string::npos);
    EXPECT_EQ(endpoint.messages.back().find(R"("id":)"), std::string::npos);
}

TEST_F(DebuggerStateTest, RunningThreadRejectsRepositoryRequests)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    auto *thread = ManagedThread::GetCurrent();
    ASSERT_NE(thread, nullptr);
    ScopedManagedCodeThread managed(thread);
    BreakpointStorage storage;
    DebuggableThread target(thread, &session->GetDebugger(), {}, storage);
    std::thread server([&target]() {
        target.Reset();
        EXPECT_FALSE(target.IsPaused());
        EXPECT_FALSE(target.IsPausedByBreakPoint());
        EXPECT_FALSE(target.IsPausedByBreakOnStart());
        EXPECT_FALSE(target.RequestToObjectRepository([](ObjectRepository &) { ADD_FAILURE(); }));
        target.SetSkipAllPauses(true);
        target.SetPauseOnExceptions(PauseOnExceptionsState::NONE);
        target.Touch();
        target.Pause();
        EXPECT_FALSE(target.IsPaused());
        target.SetSkipAllPauses(false);
        target.BreakOnStart();
        target.Reset();
        EXPECT_FALSE(target.IsStepInto());
    });
    server.join();
    EXPECT_EQ(target.GetObjectRepository(), nullptr);
    target.ResetObjectRepository();
    EXPECT_NE(target.GetObjectRepository(), nullptr);
    target.OnException(false);
    EXPECT_TRUE(target.OnConsoleCall({}).empty());
}

TEST_F(DebuggerStateTest, ExceptionPauseServesRepositoryRequestsOnApplicationThread)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    auto *thread = ManagedThread::GetCurrent();
    ASSERT_NE(thread, nullptr);
    ScopedManagedCodeThread managed(thread);
    BreakpointStorage storage;
    std::thread server;
    DebuggableThread *paused = nullptr;
    auto onSuspend = [&paused, &server, thread](auto &, const auto &hits, auto *, PauseReason reason) {
        EXPECT_TRUE(hits.empty());
        EXPECT_EQ(reason, PauseReason::EXCEPTION);
        server = std::thread([target = paused, thread]() {
            EXPECT_TRUE(target->IsPaused());
            EXPECT_FALSE(target->IsPausedByBreakPoint());
            EXPECT_TRUE(target->RequestToObjectRepository([thread](ObjectRepository &objects) {
                EXPECT_EQ(ManagedThread::GetCurrent(), thread);
                EXPECT_TRUE(objects.GetProperties(1, true).empty());
            }));
            auto result = target->EvaluateExpression(1, "");
            EXPECT_FALSE(result);
            target->Continue();
        });
    };
    bool resumed = false;
    DebuggableThread::SuspensionCallbacks callbacks {
        [](auto &, const auto &, auto) {}, onSuspend, []() {}, []() {}, []() {}, [&resumed]() { resumed = true; }};
    DebuggableThread target(thread, &session->GetDebugger(), std::move(callbacks), storage);
    paused = &target;
    target.SetPauseOnExceptions(PauseOnExceptionsState::UNCAUGHT);
    target.OnException(false);
    if (server.joinable()) {
        server.join();
        FAIL() << "Caught exception unexpectedly suspended the thread";
    }
    target.OnException(true);
    ASSERT_TRUE(server.joinable());
    server.join();
    EXPECT_TRUE(resumed);
    EXPECT_FALSE(target.IsPaused());
    EXPECT_FALSE(target.IsEvaluating());
}

TEST_F(DebuggerStateTest, InspectorProcessesRequestsDuringExceptionPause)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto *managedThread = ManagedThread::GetCurrent();
    ScopedManagedCodeThread managed(managedThread);
    PtThread thread(managedThread);
    inspector.ThreadStart(thread);
    auto enable = R"({"id":1,"method":"Debugger.setPauseOnExceptions","params":{"state":"all"}})";
    std::thread setup([&endpoint, enable]() {
        EXPECT_EQ(endpoint.RunSync(enable), R"({"id":1,"result":{}})");
    });
    setup.join();
    endpoint.messages.clear();
    std::thread server;
    endpoint.onPaused = [&server, &endpoint]() {
        server = std::thread([&endpoint]() {
            auto properties = R"({"id":2,"method":"Runtime.getProperties","params":{"objectId":"17"}})";
            EXPECT_NE(endpoint.RunSync(properties).find(R"("result":[])"), std::string::npos);
            auto evaluate = R"({"id":3,"method":"Debugger.evaluateOnCallFrame",)"
                            R"("params":{"callFrameId":"42","expression":"eA=="}})";
            auto response = endpoint.RunSync(evaluate);
            EXPECT_NE(response.find(R"("code":1)"), std::string::npos) << response;
            EXPECT_NE(response.find("frameDepth=42"), std::string::npos) << response;
            endpoint.ParseMessage(R"({"id":4,"method":"Debugger.resume","params":{}})");
        });
    };
    PtLocation location("test.abc", panda_file::File::EntityId(1), 0, 1);
    inspector.Exception(thread, nullptr, location, nullptr, nullptr, location);
    ASSERT_TRUE(server.joinable());
    server.join();
    ASSERT_EQ(endpoint.messages.size(), 3U);
    EXPECT_NE(endpoint.messages.front().find(R"("reason":"exception")"), std::string::npos);
    EXPECT_TRUE(endpoint.messages[1].find("Debugger.resumed") != std::string::npos ||
                endpoint.messages.back().find("Debugger.resumed") != std::string::npos);
    inspector.ThreadEnd(thread);
}

TEST_F(DebuggerStateTest, DetachedThreadAndDeadVmHandleSourceAndPauseRequests)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    PtThread thread(ManagedThread::GetCurrent());
    inspector.ThreadStart(thread);
    auto request = [&endpoint](const std::string &method, const std::string &params) {
        return endpoint.RunSync(R"({"id":1,"method":")" + method + R"(","params":)" + params + "}");
    };
    auto verify = [&request]() {
        constexpr auto ok = R"({"id":1,"result":{}})";
        EXPECT_EQ(request("Runtime.runIfWaitingForDebugger", "{}"), ok);
        EXPECT_EQ(request("Debugger.setBreakpointsActive", R"({"active":false})"), ok);
        EXPECT_EQ(request("Debugger.setSkipAllPauses", R"({"skip":true})"), ok);
        EXPECT_EQ(request("Debugger.setPauseOnExceptions", R"({"state":"all"})"), ok);
        EXPECT_EQ(request("Debugger.setMixedDebugEnabled", R"({"enabled":true})"), ok);
        EXPECT_EQ(request("Debugger.continueToLocation", R"({"location":{"scriptId":"1","lineNumber":0}})"), ok);
        auto props = request("Runtime.getProperties", R"({"objectId":"1"})");
        EXPECT_NE(props.find(R"("result":[])"), std::string::npos) << props;
        auto lines = request("Debugger.getPossibleBreakpoints", R"({"start":{"scriptId":"1","lineNumber":0}})");
        EXPECT_NE(lines.find(R"("locations":[])"), std::string::npos) << lines;
    };
    constexpr auto enabled = R"({"id":1,"result":{}})";
    EXPECT_EQ(request("Runtime.enable", "{}"), enabled);
    inspector.ThreadEnd(thread);
    verify();
    inspector.VmDeath();
    EXPECT_EQ(request("Runtime.enable", "{}"), enabled);
    verify();
    auto source = request("Debugger.getScriptSource", R"({"scriptId":"1"})");
    EXPECT_NE(source.find(R"("scriptSource":"")"), std::string::npos) << source;
}

TEST_F(DebuggerStateTest, UrlFilterNormalizesFilePrefixAndSeparatorsOnly)
{
    RecordingEndpoint endpoint;
    InspectorServer server(endpoint);
    size_t calls = 0;
    server.OnCallDebuggerRemoveBreakpointsByUrl([&calls](PtThread, const char *url, SourceFileFilter filter) {
        ++calls;
        ASSERT_NE(url, nullptr);
        EXPECT_TRUE(filter("dir/main.ets", ""));
        EXPECT_TRUE(filter("dir\\main.ets", "archive.abc"));
        EXPECT_FALSE(filter("dirXmain.ets", ""));
        EXPECT_FALSE(filter("dir/Main.ets", ""));
        EXPECT_FALSE(filter("main.ets", ""));
        EXPECT_FALSE(filter("dir/main.ets.bak", ""));
    });
    for (std::string url : {"file://dir/main.ets", "dir/main.ets", R"(dir\\main.ets)"}) {
        auto request = R"({"id":1,"method":"Debugger.removeBreakpointsByUrl","params":{"url":")" + url + R"("}})";
        EXPECT_EQ(endpoint.RunSync(request), R"({"id":1,"result":{}})");
    }
    auto missing = endpoint.RunSync(R"({"id":2,"method":"Debugger.removeBreakpointsByUrl","params":{}})");
    EXPECT_NE(missing.find("No 'url'"), std::string::npos);
    EXPECT_EQ(calls, 3U);
}

TEST_F(DebuggerStateTest, EvaluationRoutesFrameIdsAndReturnsTypedValues)
{
    RecordingEndpoint endpoint;
    InspectorServer server(endpoint);
    size_t calls = 0;
    auto evaluate = [&calls](PtThread, const std::string &expression, size_t frame)
        -> Expected<EvaluationResult, std::string> {
        ++calls;
        EXPECT_EQ(expression, "eA==");
        EXPECT_EQ(frame, 7U);
        return EvaluationResult(RemoteObject::Number(42), std::nullopt);
    };
    server.OnCallDebuggerEvaluateOnCallFrame(evaluate);
    server.OnCallDebuggerCallFunctionOn(evaluate);
    server.OnCallRuntimeEvaluate([&calls](PtThread, const std::string &expression)
        -> Expected<EvaluationResult, std::string> {
        ++calls;
        EXPECT_EQ(expression, "eA==");
        return EvaluationResult(RemoteObject::Boolean(true), std::nullopt);
    });
    auto request = [&endpoint](const std::string &method, const std::string &params) {
        return endpoint.RunSync(R"({"id":2,"method":")" + method + R"(","params":)" + params + "}");
    };
    for (auto params : {"{}", R"({"expression":""})", R"({"expression":false})"}) {
        EXPECT_NE(request("Runtime.evaluate", params).find("absent or empty"), std::string::npos);
    }
    EXPECT_EQ(calls, 0U);
    auto runtime = request("Runtime.evaluate", R"({"expression":"eA=="})");
    EXPECT_NE(runtime.find(R"("value":true)"), std::string::npos) << runtime;
    auto frame = request("Debugger.evaluateOnCallFrame", R"({"callFrameId":"7","expression":"eA=="})");
    EXPECT_NE(frame.find(R"("value":42)"), std::string::npos) << frame;
    auto function = request("Debugger.callFunctionOn", R"({"callFrameId":"7","functionDeclaration":"eA=="})");
    EXPECT_NE(function.find(R"("value":42)"), std::string::npos) << function;
    EXPECT_EQ(calls, 3U);
}

TEST_F(DebuggerStateTest, SnapshotFailureAndMissingTargetProduceDistinctErrors)
{
    RecordingEndpoint endpoint;
    InspectorServer server(endpoint);
    bool available = false;
    server.OnCallDumpHeapSnapshot([&available](PtThread) -> Expected<bool, std::string> {
        if (!available) {
            return Unexpected(std::string("not ready"));
        }
        return true;
    });
    server.OnCallTargetAttachToTarget();
    auto request = R"({"id":1,"method":"DumpHeapSnapshot.start","params":{}})";
    auto failure = endpoint.RunSync(request);
    EXPECT_NE(failure.find("DumpHeapSnapshot failed: not ready"), std::string::npos) << failure;
    available = true;
    EXPECT_EQ(endpoint.RunSync(request), R"({"id":1,"result":{}})");
    auto missing = endpoint.RunSync(R"({"id":2,"method":"Target.attachToTarget","params":{}})");
    EXPECT_NE(missing.find("No 'targetId'"), std::string::npos) << missing;
}

TEST_F(DebuggerStateTest, EvaluationFailureRestoresState)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    auto *thread = ManagedThread::GetCurrent();
    ASSERT_NE(thread, nullptr);
    ScopedManagedCodeThread managed(thread);
    PtThreadEvaluationEngine evaluator(&session->GetDebugger(), thread);
    Method *method = nullptr;
    EXPECT_FALSE(evaluator.IsEvaluating());
    auto result = evaluator.EvaluateExpression(42, "", &method);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.Error().GetType(), Error::Type::FRAME_NOT_FOUND);
    EXPECT_FALSE(HandleError(result.Error()));
    EXPECT_TRUE(HandleError(std::nullopt));
    EXPECT_EQ(method, nullptr);
    EXPECT_FALSE(evaluator.IsEvaluating());
}

TEST_F(DebuggerStateTest, InspectorRoutesRequestsAcrossThreadAndVmLifetime)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto empty = inspector.OperateJsDebugMessageForStatic(nullptr);
    EXPECT_EQ(empty.response, nullptr);
    EXPECT_EQ(empty.size, 0U);
    auto dispatch = [&inspector](const std::string &method, const std::string &params) {
        auto request = R"({"id":12,"method":")" + method + R"(","params":)" + params + "}";
        auto response = inspector.OperateJsDebugMessageForStatic(request.c_str());
        std::unique_ptr<char, decltype(&free)> buffer(response.response, &free);
        EXPECT_NE(buffer, nullptr) << method;
        return buffer ? std::string(buffer.get(), response.size) : std::string();
    };
    PtThread thread(ManagedThread::GetCurrent());
    inspector.ThreadStart(thread);
    std::thread server([&dispatch]() {
        constexpr auto ok = R"({"id":12,"result":{}})";
        for (auto method : {"Runtime.enable", "Runtime.runIfWaitingForDebugger", "Debugger.setBlackboxPatterns",
                            "Debugger.setNativeRange", "Debugger.clientDisconnect"}) {
            EXPECT_EQ(dispatch(method, "{}"), ok) << method;
        }
        EXPECT_EQ(dispatch("Debugger.setBreakpointsActive", R"({"active":false})"), ok);
        EXPECT_EQ(dispatch("Debugger.setBreakpointsActive", R"({"active":true})"), ok);
        EXPECT_EQ(dispatch("Debugger.setSkipAllPauses", R"({"skip":true})"), ok);
        EXPECT_EQ(dispatch("Debugger.setSkipAllPauses", R"({"skip":false})"), ok);
        EXPECT_EQ(dispatch("Debugger.setMixedDebugEnabled", R"({"enabled":false})"), ok);
        for (std::string state : {"caught", "uncaught", "all", "none"}) {
            EXPECT_EQ(dispatch("Debugger.setPauseOnExceptions", R"({"state":")" + state + R"("})"), ok);
        }
        auto properties = dispatch("Runtime.getProperties", R"({"objectId":"7","generatePreview":true})");
        EXPECT_NE(properties.find(R"("result":[])"), std::string::npos);
        for (auto method : {"Runtime.evaluate", "Debugger.evaluateOnCallFrame", "Debugger.callFunctionOn"}) {
            auto reply = dispatch(method, R"({"expression":"eA==","functionDeclaration":"eA==","callFrameId":"0"})");
            EXPECT_NE(reply.find("only on pause"), std::string::npos) << reply;
        }
    });
    server.join();
    inspector.ThreadEnd(thread);
    auto params = R"({"expression":"eA=="})";
    EXPECT_NE(dispatch("Runtime.evaluate", params).find("No thread found"), std::string::npos);
    inspector.VmDeath();
    ASSERT_FALSE(endpoint.messages.empty());
    EXPECT_NE(endpoint.messages.back().find("Runtime.executionContextsCleared"), std::string::npos);
    EXPECT_NE(dispatch("Runtime.evaluate", params).find("VM is dead"), std::string::npos);
}

TEST_F(DebuggerStateTest, RunningThreadAndVmDeathHandleControlRequests)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto call = [&endpoint](const std::string &method, const std::string &params = "{}") {
        return endpoint.RunSync(R"({"id":1,"method":")" + method + R"(","params":)" + params + "}");
    };
    PtThread thread(ManagedThread::GetCurrent());
    inspector.ThreadStart(thread);
    auto controls = [&call]() {
        constexpr auto ok = R"({"id":1,"result":{}})";
        for (auto method : {"Debugger.pause", "Debugger.stepInto", "Debugger.stepOver", "Debugger.stepOut",
                            "Debugger.smartStepInto", "Debugger.dropFrame", "Debugger.resume", "Debugger.disable"}) {
            EXPECT_EQ(call(method), ok) << method;
        }
        EXPECT_EQ(call("Debugger.restartFrame", R"({"callFrameId":"0"})"), R"({"id":1,"result":{"callFrames":[]}})");
        EXPECT_EQ(call("Debugger.replyNativeCalling", R"({"userCode":false})"), ok);
        EXPECT_EQ(call("Debugger.replyNativeCalling", R"({"userCode":true})"), ok);
        EXPECT_EQ(call("Debugger.removeBreakpoint", R"({"breakpointId":"1"})"), ok);
        EXPECT_EQ(call("Debugger.removeBreakpointsByUrl", R"({"url":"missing.ets"})"), ok);
        EXPECT_EQ(call("Profiler.setSamplingInterval", R"({"interval":1000})"), ok);
    };
    std::thread server([&call, &controls]() {
        EXPECT_NE(call("Debugger.enable").find("debuggerId"), std::string::npos);
        EXPECT_EQ(call("Debugger.setAsyncCallStackDepth", R"({"maxDepth":0})"), R"({"id":1,"result":{}})");
        EXPECT_EQ(call("Profiler.enable"), R"({"id":1,"result":{}})");
        controls();
        EXPECT_EQ(call("Profiler.disable"), R"({"id":1,"result":{}})");
    });
    server.join();
    inspector.ThreadEnd(thread);
    inspector.VmDeath();
    controls();
    for (auto method : {"Profiler.start", "Profiler.stop"}) {
        EXPECT_NE(call(method).find("VM is dead"), std::string::npos);
    }
}

void LoadSampleMethod(Method *&method)
{
    constexpr auto source = R"(
        .record Sample {}
        .function i32 Sample.value() {
            ldai 42
            return
        }
    )";
    pandasm::Parser parser;
    auto parsed = parser.Parse(source, "sample.ets");
    ASSERT_TRUE(parsed.HasValue());
    for (auto &entry : parsed.Value().functionStaticTable) {
        entry.second.sourceCode = source;
        uint32_t line = 4;
        for (auto &instruction : entry.second.ins) {
            instruction.insDebug.SetLineNumber(line++);
        }
    }
    auto file = pandasm::AsmEmitter::Emit(parsed.Value());
    ASSERT_NE(file, nullptr);
    auto *linker = Runtime::GetCurrent()->GetClassLinker();
    linker->AddPandaFile(std::move(file));
    auto *extension = linker->GetExtension(panda_file::SourceLang::PANDA_ASSEMBLY);
    auto *klass = extension->GetClass(utf::CStringAsMutf8("LSample;"), true, extension->GetBootContext());
    ASSERT_NE(klass, nullptr);
    ASSERT_EQ(klass->GetMethods().size(), 1U);
    method = &klass->GetMethods()[0];
}

TEST_F(DebuggerStateTest, CachedEvaluationMethodReturnsTypedResult)
{
    auto *thread = ManagedThread::GetCurrent();
    ScopedManagedCodeThread managed(thread);
    Method *method = nullptr;
    ASSERT_NO_FATAL_FAILURE(LoadSampleMethod(method));
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    PtThreadEvaluationEngine evaluator(&session->GetDebugger(), thread);
    auto result = evaluator.EvaluateExpression(0, "", &method);
    EXPECT_FALSE(evaluator.IsEvaluating());
    ASSERT_TRUE(result);
    const auto &[value, exception, message] = result.Value();
    constexpr int32_t expectedResult = 42;
    EXPECT_EQ(value.GetAsI32(), expectedResult);
    EXPECT_EQ(exception, nullptr);
    EXPECT_TRUE(message.empty());
}

TEST_F(DebuggerStateTest, LoadedModuleResolvesSourceAndLineBreakpoints)
{
    auto *managedThread = ManagedThread::GetCurrent();
    ScopedManagedCodeThread managed(managedThread);
    Method *method = nullptr;
    ASSERT_NO_FATAL_FAILURE(LoadSampleMethod(method));
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    PtThread thread(managedThread);
    inspector.ThreadStart(thread);
    const auto &name = method->GetPandaFile()->GetFilename();
    PtLocation location(name.c_str(), method->GetFileId(), 0);
    inspector.SingleStep(thread, method, location);
    inspector.LoadModule(name);
    inspector.SingleStep(thread, method, location);
    auto request = [&endpoint](const std::string &methodName, const std::string &params) {
        return endpoint.RunSync(R"({"id":1,"method":"Debugger.)" + methodName + R"(","params":)" + params + "}");
    };
    std::thread server;
    endpoint.onPaused = [&server, &endpoint]() {
        server = std::thread([&endpoint]() {
            endpoint.ParseMessage(R"({"id":4,"method":"Debugger.resume","params":{}})");
        });
    };
    inspector.MethodEntry(thread, method);
    endpoint.messages.clear();
    inspector.SingleStep(thread, method, location);
    ASSERT_TRUE(server.joinable());
    server.join();
    ASSERT_FALSE(endpoint.messages.empty());
    EXPECT_NE(endpoint.messages.front().find("Break on start"), std::string::npos);
    auto set = request("setBreakpointByUrl", R"({"url":"sample.ets","lineNumber":3,"condition":""})");
    ASSERT_NE(set.find(R"("lineNumber":3)"), std::string::npos) << set;
    auto code = request("getScriptSource", R"({"scriptId":"0"})");
    EXPECT_NE(code.find("ldai 42"), std::string::npos) << code;
    auto lines = request("getPossibleBreakpoints", R"({"start":{"scriptId":"0","lineNumber":0}})");
    EXPECT_NE(lines.find(R"("lineNumber":3)"), std::string::npos) << lines;
    endpoint.messages.clear();
    inspector.MethodEntry(thread, method);
    inspector.SingleStep(thread, method, location);
    ASSERT_TRUE(server.joinable());
    server.join();
    ASSERT_FALSE(endpoint.messages.empty());
    EXPECT_NE(endpoint.messages.front().find(R"("hitBreakpoints":[")"), std::string::npos);
    auto removed = request("removeBreakpointsByUrl", R"({"url":"sample.ets"})");
    EXPECT_EQ(removed, R"({"id":1,"result":{}})");
    inspector.ThreadEnd(thread);
}

TEST_F(DebuggerStateTest, BreakpointRequestsWithoutLoadedScripts)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    auto call = [&endpoint](const std::string &params) {
        return endpoint.RunSync(R"({"id":2,"method":"Debugger.getPossibleAndSetBreakpointByUrl","params":)" +
                                params + "}");
    };
    for (auto params : {R"({"locations":false})", R"({"locations":[0]})", R"({"locations":[{}]})"}) {
        EXPECT_NE(call(params).find(R"("error":)"), std::string::npos) << params;
    }
    for (auto params : {R"({"locations":[]})", R"({"locations":[{"url":"a.ets","lineNumber":2}]})"}) {
        EXPECT_NE(call(params).find(R"("result":)"), std::string::npos) << params;
    }
    auto request = R"({"id":3,"method":"Debugger.getPossibleBreakpoints","params":)";
    auto start = std::string(request) + R"({"start":{"scriptId":"2","lineNumber":1})";
    auto mismatch = endpoint.RunSync(start + R"(,"end":{"scriptId":"3","lineNumber":2}}})");
    EXPECT_NE(mismatch.find("Script ids don't match"), std::string::npos);
    auto empty = endpoint.RunSync(start + R"(,"restrictToFunction":true}})");
    EXPECT_NE(empty.find(R"("locations":[])"), std::string::npos);
}

TEST_F(DebuggerStateTest, InvalidParametersAreRejectedBeforeAccessingThread)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    for (auto method : {"Debugger.setBreakpointsActive", "Debugger.setSkipAllPauses", "Debugger.setPauseOnExceptions",
                        "Debugger.setMixedDebugEnabled", "Debugger.setAsyncCallStackDepth",
                        "Debugger.evaluateOnCallFrame",
                        "Debugger.callFunctionOn", "Runtime.evaluate", "Runtime.getProperties",
                        "Debugger.getPossibleBreakpoints", "Debugger.getScriptSource", "Debugger.removeBreakpoint",
                        "Debugger.removeBreakpointsByUrl", "Debugger.restartFrame", "Debugger.setBreakpoint",
                        "Debugger.replyNativeCalling", "Profiler.setSamplingInterval"}) {
        auto request = std::string(R"({"id":1,"method":")") + method + R"(","params":{}})";
        EXPECT_NE(endpoint.RunSync(request).find(R"("error":)"), std::string::npos) << method;
    }
    for (std::string depth : {"-1", "0.25", "4294967296"}) {
        auto request = R"({"id":2,"method":"Debugger.setAsyncCallStackDepth","params":{"maxDepth":)" + depth + "}}";
        EXPECT_NE(endpoint.RunSync(request).find("Invalid 'maxDepth'"), std::string::npos);
    }
}

TEST_F(DebuggerStateTest, InspectorConnectionCanRecoverFromRejectedValidation)
{
    auto session = Runtime::GetCurrent()->StartDebugSession();
    ASSERT_NE(session, nullptr);
    RecordingEndpoint endpoint;
    Inspector inspector(endpoint, session->GetDebugger());
    endpoint.Connect(false);
    endpoint.Connect(true);
    endpoint.messages.clear();
    endpoint.ParseMessage(R"({"id":9,"method":"Debugger.setBreakpointByUrl","params":{}})");
    ASSERT_EQ(endpoint.messages.size(), 1U);
    EXPECT_NE(endpoint.messages.front().find(R"("error":)"), std::string::npos);
    EXPECT_NE(endpoint.messages.front().find(R"("id":9)"), std::string::npos);
}
}  // namespace
}  // namespace ark::tooling::inspector::test
