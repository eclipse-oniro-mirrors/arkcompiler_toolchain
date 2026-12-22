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

#include <climits>
#include <fstream>
#include <optional>
#include <queue>
#include <thread>
#include <unistd.h>

#include "gtest/gtest.h"
#include "tooling/dynamic/client/utils/cli_command.h"
#include "tooling/dynamic/client/tcpServer/tcp_server.h"
#include "tooling/dynamic/client/manager/message_manager.h"
#include "websocket/server/websocket_server.h"

namespace OHOS::ArkCompiler::Toolchain {
namespace {
using RemoteObject = panda::ecmascript::tooling::RemoteObject;
using Location = panda::ecmascript::tooling::Location;

TEST(ClientStateTest, IntegerConversionChecksWholeInputAndBounds)
{
    int32_t number = 42;
    std::optional<int32_t> optional;
    for (auto text : {"", "1a", "2147483648", "-2147483649", " "}) {
        EXPECT_FALSE(Utils::StrToInt32(text, number));
        EXPECT_FALSE(Utils::StrToInt32(text, optional));
        EXPECT_EQ(number, 42);
        EXPECT_FALSE(optional);
    }
    for (auto value : {INT_MIN, 0, INT_MAX}) {
        EXPECT_TRUE(Utils::StrToInt32(std::to_string(value), number));
        EXPECT_TRUE(Utils::StrToInt32(std::to_string(value), optional));
        EXPECT_EQ(number, value);
        EXPECT_EQ(optional, value);
    }
    uint32_t id = 0;
    EXPECT_FALSE(Utils::StrToUInt("", &id));
    EXPECT_FALSE(Utils::StrToUInt("1.2", &id));
    EXPECT_TRUE(Utils::StrToUInt("003", &id));
    EXPECT_EQ(id, 3U);
    EXPECT_TRUE(Utils::IsNumber("000123456789"));
    EXPECT_FALSE(Utils::IsNumber("1234567890"));
    EXPECT_FALSE(Utils::IsNumber("12x"));
    EXPECT_EQ(Utils::SplitString("a::b:c:", ":"), (std::vector<std::string> {"a", "b", "c"}));
    EXPECT_TRUE(Utils::SplitString("", ":").empty());
}

TEST(ClientStateTest, TimeAndPathBoundaries)
{
    EXPECT_TRUE(Utils::SplitString(" leading", " ").empty());
    char date[16] {};
    char time[16] {};
    EXPECT_FALSE(Utils::GetCurrentTime(date, time, 1));
    ASSERT_TRUE(Utils::GetCurrentTime(date, time, sizeof(date)));
    EXPECT_EQ(std::string(date).size(), 8U);
    EXPECT_EQ(std::string(time).size(), 6U);
    std::string resolved;
    EXPECT_FALSE(Utils::RealPath("", resolved));
    EXPECT_FALSE(Utils::RealPath(std::string(PATH_MAX + 1, 'a'), resolved));
    EXPECT_TRUE(Utils::RealPath(".", resolved));
#if defined(PANDA_TARGET_UNIX)
    auto missing = "missing-arkdb-" + std::to_string(getpid()) + "/source";
    EXPECT_FALSE(Utils::RealPath(missing, resolved));
    EXPECT_TRUE(Utils::RealPath(missing, resolved, false));
    EXPECT_EQ(resolved, missing);
#endif
}

TEST(ClientStateTest, InvalidPortsDoNotLeaveSessions)
{
    auto &manager = SessionManager::getInstance();
    ASSERT_EQ(manager.GetCurrentSession(), nullptr);
    for (std::string port : {"0", "65535", "65536"}) {
        Session session(0, port);
        EXPECT_EQ(session.Start(), -1);
        session.SocketMessageLoop();
        EXPECT_EQ(session.GetSocketStateString(), "closed");
        EXPECT_FALSE(session.ClientSendReq("{}"));
        EXPECT_EQ(manager.CreateNewSession(port), -1);
        EXPECT_EQ(manager.GetSessionById(0), nullptr);
    }
    EXPECT_EQ(manager.SessionSwitch(MAX_SESSION_NUM), -1);
    EXPECT_EQ(manager.DelSessionById(MAX_SESSION_NUM), -1);
    EXPECT_EQ(manager.GetSessionById(MAX_SESSION_NUM), nullptr);
}

TEST(ClientStateTest, DomainRepliesConsumeOnlyMatchingRequests)
{
    DomainManager manager(MAX_SESSION_NUM);
    manager.SetDomainById(2, "Profiler");
    for (std::string bad : {"not json", "[]", "{}", R"({"method":""})", R"({"method":".x"})",
                            R"({"method":"Debugger."})", R"({"method":"missingDot"})", R"({"id":3})"}) {
        manager.DispatcherReply(bad.data());
        EXPECT_EQ(manager.GetDomainById(2), "Profiler");
    }
    for (std::string domain : {"HeapProfiler", "Profiler", "Debugger", "Runtime", "Unknown"}) {
        manager.SetDomainById(1, domain);
        std::string reply = R"({"id":1,"result":{}})";
        manager.DispatcherReply(reply.data());
        EXPECT_TRUE(manager.GetDomainById(1).empty());
        std::string event = R"({"method":")" + domain + R"(.unknown","params":{}})";
        manager.DispatcherReply(event.data());
    }
    manager.RemoveDomainById(2);
    EXPECT_TRUE(manager.GetDomainById(2).empty());
}

TEST(ClientStateTest, MissingSessionRejectsCommands)
{
    DomainManager manager(MAX_SESSION_NUM);
    auto &debugger = manager.GetDebuggerClient();
    EXPECT_FALSE(debugger.DispatcherCmd("unknown"));
    for (auto command : {"break", "backtrack", "disable", "enable", "delete", "step-over", "step-into",
                         "step-out", "resume", "enable-launch-accelerate", "enable-simplified-mode",
                         "setAsyncStackDepth", "removeBreakpointsByUrl", "setSymbolicBreakpoints",
                         "removeSymbolicBreakpoints", "saveAllPossibleBreakpoints"}) {
        EXPECT_TRUE(debugger.DispatcherCmd(command));
    }
    EXPECT_EQ(debugger.EnableCommand(), -1);
    auto &runtime = manager.GetRuntimeClient();
    EXPECT_FALSE(runtime.DispatcherCmd("unknown"));
    EXPECT_EQ(runtime.GetPropertiesCommand2(), -1);
    for (auto command : {"runtime-enable", "runtime-disable", "heapusage", "run", "print"}) {
        EXPECT_TRUE(runtime.DispatcherCmd(command));
    }
    EXPECT_TRUE(runtime.GetMethodById(1).empty());
    auto &profiler = manager.GetProfilerClient();
    EXPECT_FALSE(profiler.DispatcherCmd("unknown"));
    for (auto command : {"cpuprofile-enable", "cpuprofile-disable", "cpuprofile", "cpuprofile-stop",
                         "cpuprofile-setSamplingInterval"}) {
        EXPECT_TRUE(profiler.DispatcherCmd(command));
    }
    auto &heap = manager.GetHeapProfilerClient();
    EXPECT_FALSE(heap.DispatcherCmd("unknown", ""));
    for (auto command : {"heapprofiler-enable", "heapprofiler-disable", "heapdump", "allocationtrack",
                         "allocationtrack-stop", "sampling", "sampling-stop", "collectgarbage"}) {
        EXPECT_TRUE(heap.DispatcherCmd(command, ""));
    }
    EXPECT_FALSE(manager.GetTestClient().DispatcherCmd("unknown"));
    EXPECT_EQ(manager.GetTestClient().FailCommand(), -1);
    EXPECT_EQ(manager.GetTestClient().SuccessCommand(), -1);
}

TEST(ClientStateTest, CommandsRequireExistingSession)
{
    const std::vector<std::vector<std::string>> commands {
        {"b", "main.ets", "4"}, {"delete", "1"}, {"list", "1"}, {"infosource"}, {"cp"}, {"hd"},
        {"setSymbolicBreakpoints", "foo"}, {"removeBreakpointsByUrl", "main.ets"}, {"print"}, {"watch", "x"},
        {"step"}, {"enable"}, {"runtime-enable"}, {"display"}, {"showstack"}, {"success"}, {"fail"},
        {"removeSymbolicBreakpoints", "foo"}
    };
    ASSERT_EQ(SessionManager::getInstance().GetSessionById(MAX_SESSION_NUM), nullptr);
    for (const auto &args : commands) {
        SCOPED_TRACE(testing::PrintToString(args));
        EXPECT_EQ(CliCommand(args, MAX_SESSION_NUM).ExecCommand(), ErrCode::ERR_FAIL);
    }
}

TEST(ClientStateTest, BreakpointsAndMalformedSourceReplies)
{
    BreakPointManager points(0);
    SourceManager sources(MAX_SESSION_NUM);
    points.Createbreaklocation(nullptr);
    sources.EnableReply(nullptr);
    for (auto text : {"[]", "{}", R"({"result":{}})", R"({"params":{}})", R"({"params":{"scriptId":"1"}})"}) {
        points.Createbreaklocation(PtJson::Parse(text));
        sources.EnableReply(PtJson::Parse(text));
    }
    EXPECT_TRUE(points.Getbreaklist().empty());
    points.Createbreaklocation(PtJson::Parse(R"({"result":{"breakpointId":"id:9:3:main.ets"}})"));
    auto list = points.Getbreaklist();
    ASSERT_EQ(list.size(), 1U);
    EXPECT_EQ(list.front().url, "main.ets");
    EXPECT_EQ(list.front().lineNumber, "9");
    EXPECT_EQ(list.front().columnNumber, "3");
    points.Show();
    points.Deletebreaklist(1);
    EXPECT_TRUE(points.Getbreaklist().empty());
    sources.SendRequeSource(42);
    sources.SetFileSource(42, "ignored");
    EXPECT_TRUE(sources.GetFileSource(42).empty());
    for (auto frame : {"{}", R"({"functionName":"fn"})", R"({"functionName":"fn","location":{}})",
                       R"({"functionName":"fn","location":{"scriptId":"42"}})",
                       R"({"functionName":"fn","location":{"scriptId":"42","lineNumber":0}})"}) {
        sources.GetDebugSources(PtJson::Parse(frame));
    }
    sources.GetListSource("", "");
    sources.GetListSource("1", "");
    sources.GetListSource("1", "3");
}

TEST(ClientStateTest, WatchResultsRequireMappedIdAndMatchingShape)
{
    WatchManager watches(MAX_SESSION_NUM);
    watches.DebugTrueState();
    EXPECT_TRUE(watches.GetDebugState());
    watches.AddWatchInfo("x");
    watches.SetWatchInfoMap(5, 0);
    EXPECT_EQ(watches.GetWatchInfoSize(), 1);
    EXPECT_FALSE(watches.HandleWatchResult(PtJson::Parse("{}"), 5));
    EXPECT_FALSE(watches.HandleWatchResult(PtJson::Parse(R"({"result":{}})"), 5));
    EXPECT_FALSE(watches.ShowWatchResult(PtJson::Parse("{}"), 5));
    EXPECT_FALSE(watches.ShowWatchResult(PtJson::Parse(R"({"type":"object"})"), 5));
    EXPECT_FALSE(watches.ShowWatchResult(PtJson::Parse(R"({"type":"number"})"), 5));
    for (auto text : {R"({"type":"undefined"})", R"({"type":"object","objectId":"1"})",
                      R"({"type":"number","description":"3"})"}) {
        EXPECT_FALSE(watches.ShowWatchResult(PtJson::Parse(text), 6));
        watches.SetWatchInfoMap(5, 0);
        EXPECT_TRUE(watches.ShowWatchResult(PtJson::Parse(text), 5));
    }
    watches.DebugFalseState();
    EXPECT_FALSE(watches.GetDebugState());
}

TEST(ClientStateTest, StackAndVariableTreeRetainScopeOwnership)
{
    StackManager stack(0);
    std::map<int32_t, std::unique_ptr<CallFrame>> frames;
    for (int id : {0, 1}) {
        auto frame = std::make_unique<CallFrame>();
        auto scope = std::make_unique<Scope>();
        auto obj = std::make_unique<RemoteObject>();
        obj->SetType("object").SetObjectId(id);
        scope->SetType("local").SetObject(std::move(obj));
        std::vector<std::unique_ptr<Scope>> scopes;
        scopes.push_back(std::move(scope));
        auto location = std::make_unique<Location>();
        location->SetLine(id);
        frame->SetCallFrameId(id).SetUrl("main.ets").SetFunctionName(id == 0 ? "" : "foo");
        frame->SetScopeChain(std::move(scopes)).SetLocation(std::move(location));
        frames.emplace(id, std::move(frame));
    }
    stack.SetCallFrames(std::move(frames));
    stack.ShowCallFrames();
    auto scopes = stack.GetScopeChainInfo();
    stack.PrintScopeChainInfo(scopes);
    EXPECT_EQ(scopes[0][0], "local");
    EXPECT_EQ(scopes[1][1], "local");
    VariableManager variables(0);
    variables.InitializeTree(scopes);
    auto *parent = variables.FindNodeObjectZero();
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(variables.FindNodeWithObjectId(0), parent);
    EXPECT_EQ(variables.FindNodeWithObjectId(1), nullptr);
    auto child = std::make_unique<PropertyDescriptor>();
    auto value = std::make_unique<RemoteObject>();
    value->SetType("object").SetObjectId(7);
    child->SetName("child").SetValue(std::move(value));
    variables.AddVariableInfo(parent, std::move(child));
    EXPECT_NE(variables.FindNodeWithObjectId(7), nullptr);
    EXPECT_EQ(variables.FindObjectIdWithIndex(2), 7);
    EXPECT_EQ(variables.FindObjectIdWithIndex(3), 0);
    variables.Printinfo();
    variables.ClearVariableInfo();
    EXPECT_EQ(variables.FindNodeObjectZero(), nullptr);
    EXPECT_EQ(variables.FindNodeWithObjectId(7), nullptr);
    stack.ClearCallFrame();
    EXPECT_TRUE(stack.GetScopeChainInfo().empty());
}

TEST(ClientStateTest, MissingScopesAndIncompleteDescriptors)
{
    Tree tree({}, 2);
    auto *root = tree.GetRoot();
    ASSERT_NE(root, nullptr);
    EXPECT_TRUE(root->children.empty());
    tree.AddVariableNode(nullptr, nullptr);
    tree.AddObjectNode(nullptr, nullptr);
    EXPECT_TRUE(root->children.empty());
    tree.AddVariableNode(root, nullptr);
    tree.AddVariableNode(root, std::make_unique<PropertyDescriptor>());
    tree.AddObjectNode(root, nullptr);
    tree.AddObjectNode(root, std::make_unique<PropertyDescriptor>());
    std::map<int32_t, std::map<int32_t, std::string>> scopes {{3, {}}, {4, {{8, "closure"}}}};
    root->AddChild(std::make_unique<TreeNode>(scopes));
    tree.PrintRootAndImmediateChildren();
    tree.Print();
    EXPECT_EQ(tree.FindNodeWithCondition(), nullptr);
    EXPECT_EQ(tree.FindNodeWithObjectId(9), nullptr);
    for (int index : {1, 2, 3}) {
        EXPECT_EQ(tree.FindObjectByIndex(index), 0);
    }
    EXPECT_EQ(tree.FindObjectByIndex(4), 8);
    tree.Clear();
    tree.Clear();
    tree.Print();
    EXPECT_EQ(tree.FindObjectByIndex(1), 0);
}

TEST(ClientStateTest, QueuedMessagesKeepSessionAndOrder)
{
    auto &queue = MessageManager::getInstance();
    std::string first = "paused";
    std::string second = "resumed";
    std::string value;
    uint32_t id = 0;
    ASSERT_FALSE(queue.MessagePop(id, value));
    queue.MessagePush(1, first);
    queue.MessagePush(0, second);
    ASSERT_TRUE(queue.MessagePop(id, value));
    EXPECT_EQ(id, 1U);
    EXPECT_EQ(value, first);
    ASSERT_TRUE(queue.MessagePop(id, value));
    EXPECT_EQ(id, 0U);
    EXPECT_EQ(value, second);
    EXPECT_FALSE(queue.MessagePop(id, value));
}

TEST(ClientStateTest, LateRepliesAfterDisconnect)
{
    DomainManager domains(MAX_SESSION_NUM);
    auto &runtime = domains.GetRuntimeClient();
    runtime.HandleGetProperties(PtJson::Parse(R"({"result":{"result":[]}})"), 1);
    runtime.HandleHeapUsage(PtJson::Parse(R"({"result":{"usedSize":1,"totalSize":8}})"));
    auto &debugger = domains.GetDebuggerClient();
    debugger.HandleResponse(PtJson::Parse("{}"));
    debugger.PausedReply(PtJson::Parse(R"({"params":{"callFrames":[]}})"));
    domains.GetProfilerClient().RecvProfilerResult(PtJson::Parse(R"({"result":{"profile":{}}})"));
    EXPECT_TRUE(domains.GetDomainById(1).empty());
    EXPECT_EQ(SessionManager::getInstance().GetSessionById(MAX_SESSION_NUM), nullptr);
}

TEST(ClientStateTest, TcpServerIgnoresEventsWithoutPendingCommand)
{
    auto &server = TcpServer::getInstance();
    ASSERT_FALSE(server.IsServerActive());
    server.TcpServerWrite();
    server.TcpServerWrite("InputOnMessage");
    server.TcpServerWrite("SocketOnMessage");
    EXPECT_FALSE(server.IsServerActive());
}

#if defined(OHOS_PLATFORM) || defined(LINUX_PLATFORM)
// Record the real worker so it can be joined before the session is deleted.
thread_local std::optional<uv_thread_t> *g_createdWorker = nullptr;
extern "C" int RealWorker(uv_thread_t *, uv_thread_cb, void *) __asm__("__real_uv_thread_create");
extern "C" int WrapWorker(uv_thread_t *, uv_thread_cb, void *) __asm__("__wrap_uv_thread_create");
extern "C" int WrapWorker(uv_thread_t *id, uv_thread_cb entry, void *arg)
{
    int status = RealWorker(id, entry, arg);
    if (status == 0 && g_createdWorker != nullptr) {
        *g_createdWorker = *id;
    }
    return status;
}

class ClientSessionTest : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_EQ(manager_.GetSessionById(0), nullptr);
        std::string name = "arkdb-client-test-" + std::to_string(getpid());
        ASSERT_TRUE(server_.InitUnixWebSocket(name));
        bool accepted = false;
        std::thread listener([this, &accepted]() { accepted = server_.AcceptNewConnection(); });
        int status = manager_.CreateTestSession(name);
        listener.join();
        session_ = manager_.GetSessionById(0);
        ASSERT_EQ(status, 0);
        ASSERT_TRUE(accepted);
        ASSERT_NE(session_, nullptr);
    }

    void TearDown() override
    {
        if (session_ != nullptr) {
            EXPECT_EQ(manager_.DelSessionById(0), 0);
        }
    }

    void CheckRequest(const std::string &method, const std::string &owner = {})
    {
        SCOPED_TRACE(method);
        auto domain = owner.empty() ? method.substr(0, method.find('.')) : owner;
        ASSERT_EQ(session_->GetDomainManager().GetDomainById(nextId_), domain);
        auto request = PtJson::Parse(server_.Decode());
        ASSERT_NE(request, nullptr);
        std::string actual;
        int32_t id = 0;
        ASSERT_EQ(request->GetString("method", &actual), Result::SUCCESS);
        EXPECT_EQ(actual, method);
        ASSERT_EQ(request->GetInt("id", &id), Result::SUCCESS);
        EXPECT_EQ(id, nextId_++);
        request->ReleaseRoot();
    }

    SessionManager &manager_ = SessionManager::getInstance();
    WebSocketServer server_;
    Session *session_ {nullptr};
    int32_t nextId_ {1};
};

TEST_F(ClientSessionTest, SecondarySessionQueuesMessagesWithoutAnActiveSignal)
{
    std::string name = "arkdb-worker-" + std::to_string(getpid());
    WebSocketServer peer;
    ASSERT_TRUE(peer.InitUnixWebSocket(name));
    uv_loop_t loop {};
    uv_async_t signal {};
    ASSERT_EQ(uv_loop_init(&loop), 0);
    ASSERT_EQ(uv_async_init(&loop, &signal, [](uv_async_t *) {}), 0);
    uv_close(reinterpret_cast<uv_handle_t *>(&signal), nullptr);
    ASSERT_EQ(uv_run(&loop, UV_RUN_DEFAULT), 0);
    auto previous = g_socketSignal;
    g_socketSignal = &signal;
    bool accepted = false;
    std::thread listener([&peer, &accepted]() { accepted = peer.AcceptNewConnection(); });
    std::optional<uv_thread_t> worker;
    g_createdWorker = &worker;
    int status = manager_.CreateNewSession(name);
    g_createdWorker = nullptr;
    if (status != 0) {
        peer.Close();
    }
    listener.join();
    EXPECT_TRUE(accepted);
    EXPECT_EQ(status, 0);
    EXPECT_TRUE(worker.has_value());
    if (worker) {
        EXPECT_TRUE(peer.SendReply("secondary"));
        EXPECT_TRUE(peer.SendReply("", FrameType::CLOSE));
        EXPECT_EQ(uv_thread_join(&*worker), 0);
    }
    g_socketSignal = previous;
    EXPECT_EQ(uv_loop_close(&loop), 0);
    EXPECT_EQ(manager_.SessionList(), 0);
    EXPECT_EQ(manager_.DelSessionById(1), 0);
    EXPECT_EQ(manager_.GetCurrentSession(), session_);
    uint32_t id = 0;
    std::string message;
    auto &queue = MessageManager::getInstance();
    ASSERT_TRUE(queue.MessagePop(id, message));
    EXPECT_EQ(id, 1U);
    EXPECT_EQ(message, "secondary");
    while (queue.MessagePop(id, message)) {
        EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(message));
    }
}

TEST_F(ClientSessionTest, SourceReplyIsRoutedOnceAndSplitByLine)
{
    EXPECT_EQ(manager_.SessionSwitch(0), 0);
    EXPECT_EQ(manager_.GetCurrentSession(), session_);
    EXPECT_EQ(manager_.CreateNewSession(session_->GetSockInfo()), -1);
    std::vector<uint32_t> ids;
    manager_.CmdForAllSessions([&ids](uint32_t id) { ids.push_back(id); });
    EXPECT_EQ(ids, std::vector<uint32_t> {0});
    EXPECT_EQ(manager_.SessionList(), 0);
    auto &sources = session_->GetSourceManager();
    char parsed[] = R"({"method":"Debugger.scriptParsed","params":{"scriptId":"7","url":"main.ets"}})";
    session_->ProcSocketMsg(parsed);
    CheckRequest("Debugger.getScriptSource");
    char reply[] = R"({"id":1,"result":{"scriptSource":"first\r\nsecond\r\nthird"}})";
    session_->ProcSocketMsg(reply);
    EXPECT_TRUE(session_->GetDomainManager().GetDomainById(1).empty());
    sources.SetFileSource(1, "duplicate");
    constexpr int scriptId = 7;
    ASSERT_EQ(sources.GetFileSource(scriptId), (std::vector<std::string> {"first", "second", "third"}));
    sources.GetFileName();
    sources.GetDebugSources(PtJson::Parse(R"({"functionName":"fn","location":{"scriptId":"7","lineNumber":2}})"));
    for (auto start : {"-1", "0", "1", "6", "99"}) {
        sources.GetListSource(start, "");
        sources.GetListSource(start, "3");
    }
    sources.GetListSource("1", "99");
    auto &watches = session_->GetWatchManager();
    watches.DebugTrueState();
    char resumed[] = R"({"method":"Debugger.resumed"})";
    session_->ProcSocketMsg(resumed);
    EXPECT_FALSE(watches.GetDebugState());
}

TEST_F(ClientSessionTest, SourceWindowsAtStartAndMiddleOfScript)
{
    auto &sources = session_->GetSourceManager();
    constexpr int scriptId = 8;
    char parsed[] = R"({"method":"Debugger.scriptParsed","params":{"scriptId":"8","url":"window.ets"}})";
    session_->ProcSocketMsg(parsed);
    CheckRequest("Debugger.getScriptSource");
    sources.SetFileSource(1, "a\r\nb\r\nc\r\nd\r\ne\r\nf\r\ng\r\nh\r\ni\r\nj\r\nk\r\nl\r\nm\r\nn");
    ASSERT_EQ(sources.GetFileSource(scriptId).size(), 14U);
    for (auto line : {0, 7}) {
        auto frame = R"({"functionName":"f","location":{"scriptId":"8","lineNumber":)" + std::to_string(line) + "}}";
        sources.GetDebugSources(PtJson::Parse(frame));
        sources.GetListSource("", "");
    }
    sources.GetListSource("6", "");
    sources.GetListSource("", "3");
    EXPECT_EQ(sources.GetFileSource(scriptId).front(), "a");
    EXPECT_EQ(sources.GetFileSource(scriptId).back(), "n");
}

TEST_F(ClientSessionTest, InvalidCliArgumentsDoNotAllocateRequestIds)
{
    const std::vector<std::vector<std::string>> commands {
        {"unknown"}, {"cpupro"}, {"session-add"}, {"session-del"}, {"step", "extra"}, {"showstack", "extra"},
        {"display", "extra"}, {"enable", "extra"}, {"runtime-enable", "extra"}, {"p", "1", "0", "2", "3"},
        {"b"}, {"b", "main.ets", "bad"}, {"d", "bad"}, {"d", "1"}, {"si", "extra"},
        {"setSymbolicBreakpoints", "1"}, {"setSymbolicBreakpoints"}, {"removeSymbolicBreakpoints", "42"},
        {"removeSymbolicBreakpoints"}, {"removeBreakpointsByUrl", "1"}, {"removeBreakpointsByUrl"},
        {"infos", "bad"}, {"infos", "1", "2"}, {"list"}, {"wa"}, {"p", "abc"}, {"p", "id", "bad"},
        {"p", "1", "bad", "2"}, {"p", "1", "2", "bad"}, {"cp", "extra"}, {"cp-ssi"}, {"at", "extra"},
        {"sampling", "extra"}, {"hd", "bad-path"}, {"hd", "two", "paths"}, {"session", "x"},
        {"session", "99"}, {"session-remove", "99"}, {"session-new", "65536"}, {"session-list", "x"}
    };
    for (const auto &args : commands) {
        SCOPED_TRACE(testing::PrintToString(args));
        EXPECT_EQ(CliCommand(args, 0).ExecCommand(), ErrCode::ERR_FAIL);
    }
    EXPECT_EQ(session_->GetMessageId(), 1U);
}

TEST_F(ClientSessionTest, CliAliasesSendExpectedProtocolMethods)
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> commands {
        {{"rt-enable"}, "Runtime.enable"}, {{"r"}, "Runtime.runIfWaitingForDebugger"},
        {{"enable-acc"}, "Debugger.enable"}, {{"enable-simplified"}, "Debugger.enable"},
        {{"b", "main.ets", "4"}, "Debugger.setBreakpointByUrl"}, {{"si"}, "Debugger.stepInto"},
        {{"so"}, "Debugger.stepOut"}, {{"sov"}, "Debugger.stepOver"}, {{"c"}, "Debugger.resume"},
        {{"setSymbolicBreakpoints", "foo"}, "Debugger.setSymbolicBreakpoints"},
        {{"removeSymbolicBreakpoints", "foo"}, "Debugger.removeSymbolicBreakpoints"},
        {{"removeBreakpointsByUrl", "main.ets"}, "Debugger.removeBreakpointsByUrl"},
        {{"cp-ssi", "250"}, "Profiler.setSamplingInterval"}, {{"cp"}, "Profiler.start"},
        {{"gc"}, "HeapProfiler.collectGarbage"}, {{"p", "id", "7"}, "Runtime.getProperties"},
        {{"p", "7", "1", "2"}, "Runtime.getProperties"}, {{"rt-disable"}, "Runtime.disable"}
    };
    for (const auto &[args, method] : commands) {
        SCOPED_TRACE(testing::PrintToString(args));
        ASSERT_EQ(CliCommand(args, 0).ExecCommand(), ErrCode::ERR_OK);
        CheckRequest(method);
    }
}

TEST_F(ClientSessionTest, WatchObjectTriggersNestedRequest)
{
    auto &watch = session_->GetWatchManager();
    watch.AddWatchInfo("obj");
    watch.RequestWatchInfo(PtJson::Parse("{}"));
    watch.RequestWatchInfo(PtJson::Parse(R"({"callFrameId":"3"})"));
    EXPECT_EQ(watch.GetCallFrameId(), "3");
    CheckRequest("Debugger.evaluateOnCallFrame");
    auto object = PtJson::Parse(R"({"result":{"result":{"type":"object","objectId":"42"}}})");
    ASSERT_TRUE(watch.HandleWatchResult(object, 1));
    // The debugger owns the follow-up even though the properties are queried from Runtime.
    CheckRequest("Runtime.getProperties", "Debugger");
    auto fields = PtJson::Parse(R"({"result": {"result": [)"
                                R"({}, {"name": "x"}, {"name": "y", "value": {}}, )"
                                R"({"name": "first", "value": {"description": "1"}}, )"
                                R"({"name": "last", "value": {"description": "2"}}]}})");
    constexpr int propertiesRequestId = 2;
    EXPECT_TRUE(watch.ShowWatchResult2(propertiesRequestId, fields));
    EXPECT_FALSE(watch.ShowWatchResult2(propertiesRequestId, fields));
    EXPECT_TRUE(watch.GetDebugState());
    ASSERT_EQ(CliCommand({"wa", "counter"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("Debugger.evaluateOnCallFrame");
    constexpr int nextWatchRequestId = 3;
    constexpr int expectedWatchCount = 2;
    auto missing = PtJson::Parse(R"({"result":{"result":{"type":"undefined"}}})");
    EXPECT_TRUE(watch.HandleWatchResult(missing, nextWatchRequestId));
    EXPECT_EQ(watch.GetWatchInfoSize(), expectedWatchCount);
}

TEST_F(ClientSessionTest, ClosedSocketDoesNotRegisterRequests)
{
    session_->Stop();
    ASSERT_EQ(session_->GetSocketStateString(), "closed");
    auto &domains = session_->GetDomainManager();
    auto &debugger = domains.GetDebuggerClient();
    debugger.AddBreakPointInfo("test.ets", 1, 1);
    debugger.AddSymbolicBreakpointInfo("fn");
    debugger.AddUrl("test.ets");
    for (auto cmd : {"enable", "disable", "resume", "break", "step-into", "step-out", "step-over", "backtrack",
                     "setAsyncStackDepth", "saveAllPossibleBreakpoints", "setSymbolicBreakpoints",
                     "removeSymbolicBreakpoints", "removeBreakpointsByUrl"}) {
        EXPECT_TRUE(debugger.DispatcherCmd(cmd));
    }
    auto &runtime = domains.GetRuntimeClient();
    runtime.SetStartIndex(0);
    for (auto cmd : {"heapusage", "runtime-enable", "runtime-disable", "run", "print"}) {
        EXPECT_TRUE(runtime.DispatcherCmd(cmd));
    }
    runtime.GetPropertiesCommand2();
    for (auto cmd : {"cpuprofile", "cpuprofile-stop", "cpuprofile-enable", "cpuprofile-disable",
                     "cpuprofile-setSamplingInterval"}) {
        EXPECT_TRUE(domains.GetProfilerClient().DispatcherCmd(cmd));
    }
    for (auto cmd : {"heapdump", "allocationtrack", "allocationtrack-stop", "sampling", "sampling-stop",
                     "heapprofiler-enable", "heapprofiler-disable", "collectgarbage"}) {
        EXPECT_TRUE(domains.GetHeapProfilerClient().DispatcherCmd(cmd, ""));
    }
    session_->GetSourceManager().SendRequeSource(1);
    const auto end = session_->GetMessageId();
    ASSERT_GT(end, 1U);
    for (uint32_t id = 1; id < end; ++id) {
        EXPECT_TRUE(domains.GetDomainById(id).empty()) << id;
    }
}

TEST_F(ClientSessionTest, MalformedNotificationsLeaveSessionIdle)
{
    auto &domains = session_->GetDomainManager();
    auto &debugger = domains.GetDebuggerClient();
    auto &runtime = domains.GetRuntimeClient();
    for (const char *input : {"[]", "{}", R"({"params":{}})", R"({"params":{"callFrames":[{}]}})"}) {
        debugger.RecvReply(PtJson::Parse(input));
        debugger.PausedReply(PtJson::Parse(input));
        runtime.RecvReply(PtJson::Parse(input));
        runtime.HandleGetProperties(PtJson::Parse(input), 1);
        runtime.HandleHeapUsage(PtJson::Parse(input));
        domains.GetProfilerClient().RecvProfilerResult(PtJson::Parse(input));
        domains.GetHeapProfilerClient().RecvReply(PtJson::Parse(input));
    }
    debugger.HandleResponse(PtJson::Parse(R"({"result":{}})"));
    debugger.HandleResponse(PtJson::Parse("{}"));
    debugger.RecvReply(nullptr);
    debugger.PausedReply(nullptr);
    runtime.RecvReply(nullptr);
    runtime.HandleGetProperties(nullptr, 1);
    runtime.HandleHeapUsage(nullptr);
    runtime.HandleGetProperties(PtJson::Parse(R"({"result":{}})"), 1);
    domains.GetProfilerClient().RecvProfilerResult(nullptr);
    domains.GetHeapProfilerClient().RecvReply(nullptr);
    EXPECT_FALSE(session_->GetWatchManager().GetDebugState());
    EXPECT_EQ(session_->GetMessageId(), 1U);
}

TEST_F(ClientSessionTest, PropertyRepliesUseOriginalObjectId)
{
    auto &runtime = session_->GetDomainManager().GetRuntimeClient();
    runtime.SetIsInitializeTree(false);
    constexpr int objectId = 42;
    for (auto object : {"bad", "42"}) {
        runtime.SetObjectId(object);
        const auto id = nextId_;
        ASSERT_EQ(runtime.GetPropertiesCommand(), 0);
        CheckRequest("Runtime.getProperties");
        const auto reply = R"({"result":{"result":[]},"id":)" + std::to_string(id) + "}";
        runtime.RecvReply(PtJson::Parse(reply));
        EXPECT_EQ(runtime.GetRequestObjectIdById(id), object);
        EXPECT_EQ(session_->GetVariableManager().FindNodeWithObjectId(objectId), nullptr);
    }
}

TEST_F(ClientSessionTest, BreakpointIdentityUsesBothUrlAndLine)
{
    auto &points = session_->GetBreakPointManager();
    points.Createbreaklocation(PtJson::Parse(R"({"result":{"breakpointId":"id:9:3:main.ets"}})"));
    ASSERT_EQ(points.Getbreaklist().size(), 1U);
    EXPECT_EQ(CliCommand({"b", "main.ets", "10"}, 0).ExecCommand(), ErrCode::ERR_FAIL);
    EXPECT_EQ(CliCommand({"delete"}, 0).ExecCommand(), ErrCode::ERR_FAIL);
    EXPECT_EQ(CliCommand({"delete", "0"}, 0).ExecCommand(), ErrCode::ERR_FAIL);
    ASSERT_EQ(CliCommand({"b", "other.ets", "10"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("Debugger.setBreakpointByUrl");
    ASSERT_EQ(CliCommand({"b", "main.ets", "11"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("Debugger.setBreakpointByUrl");
    ASSERT_EQ(CliCommand({"delete", "1"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("Debugger.removeBreakpoint");
    EXPECT_TRUE(points.Getbreaklist().empty());
}

TEST_F(ClientSessionTest, LocalCommandsDoNotSendRequests)
{
    const std::vector<std::vector<std::string>> invalid {
        {"session"}, {"session-remove"}, {"session-remove", "x"}, {"session-new"}, {"watch", "counter"},
        {"p", "bad", "0", "1"}, {"hd", "/missing-arkdb/"}, {"cp-stop", "bad-path"}, {"cp-stop", "/missing-arkdb/"}
    };
    for (const auto &args : invalid) {
        SCOPED_TRACE(testing::PrintToString(args));
        EXPECT_EQ(CliCommand(args, 0).ExecCommand(), ErrCode::ERR_FAIL);
    }
    session_->GetWatchManager().DebugTrueState();
    const std::vector<std::vector<std::string>> invalidLists {
        {"list", "x"}, {"list", "x", "1"}, {"list", "1", "x"}, {"list", "1", "2", "3"}
    };
    for (const auto &args : invalidLists) {
        EXPECT_EQ(CliCommand(args, 0).ExecCommand(), ErrCode::ERR_FAIL);
    }
    const std::vector<std::vector<std::string>> valid {
        {"list"}, {"list", "1"}, {"list", "1", "2"}, {"infos"}, {"infos", "1"}, {"display"}, {"showstack"},
        {"session-list"}, {"session", "0"}, {"session-remove", "0"}, {"cp-show"}
    };
    for (const auto &args : valid) {
        SCOPED_TRACE(testing::PrintToString(args));
        EXPECT_EQ(CliCommand(args, 0).ExecCommand(), ErrCode::ERR_OK);
    }
    EXPECT_EQ(manager_.GetCurrentSessionId(), 0U);
    EXPECT_EQ(session_->GetMessageId(), 1U);
}

TEST_F(ClientSessionTest, ProfilePathsMustBeSingleDirectoryArguments)
{
    for (auto cmd : {"hd", "cp-stop"}) {
        EXPECT_EQ(CliCommand({cmd, "./"}, 0).ExecCommand(), ErrCode::ERR_FAIL);
    }
    EXPECT_EQ(CliCommand({"hd", "/", "extra"}, 0).ExecCommand(), ErrCode::ERR_FAIL);
    ASSERT_EQ(CliCommand({"hd", "/"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("HeapProfiler.takeHeapSnapshot");
    ASSERT_EQ(CliCommand({"cp-stop", "/"}, 0).ExecCommand(), ErrCode::ERR_OK);
    CheckRequest("Profiler.stop");
}

TEST_F(ClientSessionTest, IncomingMessagesAreQueuedUntilDisconnect)
{
    auto &queue = MessageManager::getInstance();
    uint32_t id = MAX_SESSION_NUM;
    std::string message;
    ASSERT_FALSE(queue.MessagePop(id, message));
    ASSERT_TRUE(server_.SendReply(""));
    ASSERT_TRUE(server_.SendReply("paused"));
    ASSERT_TRUE(server_.SendReply("resumed"));
    ASSERT_TRUE(server_.SendReply("", FrameType::CLOSE));
    uv_loop_t loop {};
    uv_async_t signal {};
    ASSERT_EQ(uv_loop_init(&loop), 0);
    ASSERT_EQ(uv_async_init(&loop, &signal, [](uv_async_t *) {}), 0);
    auto previous = g_socketSignal;
    g_socketSignal = &signal;
    session_->SocketMessageLoop();
    g_socketSignal = previous;
    uv_close(reinterpret_cast<uv_handle_t *>(&signal), nullptr);
    uv_run(&loop, UV_RUN_DEFAULT);
    EXPECT_EQ(uv_loop_close(&loop), 0);
    EXPECT_EQ(session_->GetSocketStateString(), "closed");
    for (auto expected : {"paused", "resumed"}) {
        EXPECT_TRUE(queue.MessagePop(id, message));
        EXPECT_EQ(id, 0U);
        EXPECT_EQ(message, expected);
    }
    while (queue.MessagePop(id, message)) {
        EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(message));
    }
}

TEST(ClientStateTest, RejectedUpgradeDoesNotLeaveConnectedSession)
{
    std::string name = "arkdb-reject-" + std::to_string(getpid());
    WebSocketServer server;
    ASSERT_TRUE(server.InitUnixWebSocket(name));
    bool validated = false;
    server.SetValidateConnectionCallback([&validated](const HttpRequest &) {
        validated = true;
        return false;
    });
    bool accepted = false;
    std::thread listener([&server, &accepted]() { accepted = server.AcceptNewConnection(); });
    auto &manager = SessionManager::getInstance();
    int status = manager.CreateTestSession(name);
    server.Close();
    listener.join();
    EXPECT_TRUE(validated);
    EXPECT_FALSE(accepted);
    EXPECT_EQ(status, -1);
    EXPECT_EQ(manager.GetSessionById(0), nullptr);
}

TEST(ClientStateTest, ConnectionFailureReleasesSessionSlot)
{
    auto &manager = SessionManager::getInstance();
    std::string name = "absent-arkdb-" + std::to_string(getpid());
    ASSERT_EQ(manager.GetSessionById(0), nullptr);
    EXPECT_EQ(manager.CreateTestSession(name), -1);
    EXPECT_EQ(manager.CreateDefaultSession(name), -1);
    EXPECT_EQ(manager.GetSessionById(0), nullptr);
}

TEST_F(ClientSessionTest, ProfileFileModesAndInvalidDestinations)
{
    auto &domains = session_->GetDomainManager();
    auto &cpu = domains.GetProfilerClient();
    auto &heap = domains.GetHeapProfilerClient();
    for (auto path : {"", "."}) {
        EXPECT_FALSE(cpu.WriteCpuProfileForFile(path, "cpu"));
        EXPECT_FALSE(heap.WriteHeapProfilerForFile(path, "heap"));
    }
    char path[] = DEBUGGER_ABC_DIR "arkdb-profile-XXXXXX";
    int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    close(fd);
    EXPECT_TRUE(cpu.WriteCpuProfileForFile(path, "first"));
    EXPECT_TRUE(cpu.WriteCpuProfileForFile(path, "second"));
    EXPECT_TRUE(heap.WriteHeapProfilerForFile(path, "-third"));
    std::ifstream input(path);
    std::string contents;
    std::getline(input, contents);
    EXPECT_EQ(contents, "second-third");
    ProfilerClient disconnected(MAX_SESSION_NUM);
    EXPECT_FALSE(disconnected.WriteCpuProfileForFile(path, "last"));
    EXPECT_EQ(unlink(path), 0);
}

TEST_F(ClientSessionTest, ProfileNotificationsAfterDestinationDisappears)
{
    auto &domains = session_->GetDomainManager();
    auto &cpu = domains.GetProfilerClient();
    auto &heap = domains.GetHeapProfilerClient();
    const std::string missing = "/dev/null/";
    session_->GetProfilerSingleton().SetAddress(missing);
    cpu.RecvProfilerResult(PtJson::Parse(R"({"result":{"profile":{"nodes":[]}}})"));
    EXPECT_EQ(session_->GetProfilerSingleton().GetAddress(), missing);
    ASSERT_EQ(CliCommand({"cp-show"}, 0).ExecCommand(), ErrCode::ERR_OK);
    ASSERT_TRUE(heap.DispatcherCmd("heapdump", missing));
    CheckRequest("HeapProfiler.takeHeapSnapshot");
    for (auto method : {"", "unknown", ".event", "HeapProfiler.", "HeapProfiler.lastSeenObjectId"}) {
        heap.RecvReply(PtJson::Parse(std::string(R"({"method":")") + method + R"("})"));
    }
    heap.RecvReply(PtJson::Parse(
        R"({"method":"HeapProfiler.addHeapSnapshotChunk","params":{"chunk":"{\"snapshot\":\n"}})"));
    heap.SaveHeapSnapshotAndAllocationTrackData("[]\n}\n");
    heap.SaveHeapSnapshotAndAllocationTrackData("{\"snapshot\":\n");
    heap.RecvReply(PtJson::Parse(R"({"result":{"profile":{"head":{}}}})"));
    EXPECT_EQ(session_->GetMessageId(), static_cast<uint32_t>(nextId_));
}

TEST_F(ClientSessionTest, HeapUsageRepliesConsumeEachId)
{
    auto &domains = session_->GetDomainManager();
    for (std::string payload : {"null", "{}", R"({"usedSize":"x"})", R"({"usedSize":10,"totalSize":64})"}) {
        ASSERT_EQ(CliCommand({"hu"}, 0).ExecCommand(), ErrCode::ERR_OK);
        int id = nextId_;
        CheckRequest("Runtime.getHeapUsage");
        std::string reply = R"({"id":)" + std::to_string(id) + R"(,"result":)" + payload + "}";
        session_->ProcSocketMsg(reply.data());
        EXPECT_TRUE(domains.GetDomainById(id).empty());
    }
}

TEST_F(ClientSessionTest, DebuggerAndRuntimeRequestMethods)
{
    auto &domains = session_->GetDomainManager();
    auto &debugger = domains.GetDebuggerClient();
    constexpr int breakpointLine = 2;
    debugger.AddBreakPointInfo("test.ets", breakpointLine, 1);
    debugger.AddSymbolicBreakpointInfo("fn");
    debugger.AddUrl("test.ets");
    const std::map<std::string, std::string> commands {
        {"enable", "enable"}, {"disable", "disable"}, {"resume", "resume"}, {"break", "setBreakpointByUrl"},
        {"step-into", "stepInto"}, {"step-out", "stepOut"}, {"step-over", "stepOver"}, {"backtrack", "dropFrame"},
        {"setAsyncStackDepth", "setAsyncCallStackDepth"}, {"enable-launch-accelerate", "enable"},
        {"enable-simplified-mode", "enable"}, {"saveAllPossibleBreakpoints", "saveAllPossibleBreakpoints"},
        {"setSymbolicBreakpoints", "setSymbolicBreakpoints"},
        {"removeSymbolicBreakpoints", "removeSymbolicBreakpoints"},
        {"removeBreakpointsByUrl", "removeBreakpointsByUrl"}
    };
    for (const auto &[cmd, method] : commands) {
        ASSERT_TRUE(debugger.DispatcherCmd(cmd));
        CheckRequest("Debugger." + method);
    }
    auto &runtime = domains.GetRuntimeClient();
    runtime.SetObjectId("9");
    ASSERT_EQ(runtime.GetPropertiesCommand(), 0);
    EXPECT_EQ(runtime.GetMethodById(nextId_), "getProperties");
    EXPECT_EQ(runtime.GetRequestObjectIdById(nextId_), "9");
    CheckRequest("Runtime.getProperties");
    runtime.SetStartIndex(1);
    constexpr int pageSize = 2;
    runtime.SetGroupCount(pageSize);
    ASSERT_EQ(runtime.GetPropertiesCommand(), 0);
    CheckRequest("Runtime.getProperties");
    ASSERT_EQ(runtime.GetPropertiesCommand2(), 0);
    CheckRequest("Runtime.getProperties");
    ASSERT_TRUE(runtime.DispatcherCmd("heapusage"));
    CheckRequest("Runtime.getHeapUsage");
    ASSERT_TRUE(runtime.DispatcherCmd("runtime-enable"));
    CheckRequest("Runtime.enable");
    ASSERT_TRUE(runtime.DispatcherCmd("runtime-disable"));
    CheckRequest("Runtime.disable");
    ASSERT_TRUE(runtime.DispatcherCmd("run"));
    CheckRequest("Runtime.runIfWaitingForDebugger");
}

TEST_F(ClientSessionTest, ProfilingCommandsAreRoutedToTheirOwnDomains)
{
    auto &domains = session_->GetDomainManager();
    constexpr int samplingInterval = 500;
    domains.GetProfilerClient().SetSamplingInterval(samplingInterval);
    const std::map<std::string, std::string> cpu {
        {"cpuprofile", "start"}, {"cpuprofile-stop", "stop"}, {"cpuprofile-enable", "enable"},
        {"cpuprofile-disable", "disable"}, {"cpuprofile-setSamplingInterval", "setSamplingInterval"}
    };
    for (const auto &[cmd, method] : cpu) {
        ASSERT_TRUE(domains.GetProfilerClient().DispatcherCmd(cmd));
        CheckRequest("Profiler." + method);
    }
    const std::map<std::string, std::string> heap {
        {"heapdump", "takeHeapSnapshot"}, {"allocationtrack", "startTrackingHeapObjects"},
        {"allocationtrack-stop", "stopTrackingHeapObjects"}, {"heapprofiler-enable", "enable"},
        {"heapprofiler-disable", "disable"}, {"sampling", "startSampling"}, {"sampling-stop", "stopSampling"},
        {"collectgarbage", "collectGarbage"}
    };
    for (const auto &[cmd, method] : heap) {
        ASSERT_TRUE(domains.GetHeapProfilerClient().DispatcherCmd(cmd, ""));
        CheckRequest("HeapProfiler." + method);
    }
    ASSERT_TRUE(domains.GetTestClient().DispatcherCmd("success"));
    CheckRequest("Test.success");
    ASSERT_TRUE(domains.GetTestClient().DispatcherCmd("fail"));
    CheckRequest("Test.fail");
}
#endif
}  // namespace
}  // namespace OHOS::ArkCompiler::Toolchain
