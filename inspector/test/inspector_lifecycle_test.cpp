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

#include <cerrno>
#include <vector>
#if defined(OHOS_PLATFORM)
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include "websocket/frame_builder.h"
#endif

#include "gtest/gtest.h"
#include "inspector/connect_inspector.h"
#include "inspector/inspector.h"
#include "inspector/library_loader.h"

#include "inspector_test_state.h"

namespace OHOS::ArkCompiler::Toolchain {
#if defined(OHOS_PLATFORM) || defined(LINUX_PLATFORM)
using ThreadEntry = void *(*)(void *);
extern "C" int RealCreate(pthread_t *, const pthread_attr_t *, ThreadEntry, void *) __asm__("__real_pthread_create");
extern "C" int WrapCreate(pthread_t *, const pthread_attr_t *, ThreadEntry, void *) __asm__("__wrap_pthread_create");

static thread_local bool g_rejectWorker = false;

extern "C" int WrapCreate(pthread_t *id, const pthread_attr_t *attr, ThreadEntry entry, void *arg)
{
    if (g_rejectWorker) {
        g_rejectWorker = false;
        return EAGAIN;
    }
    return RealCreate(id, attr, entry, arg);
}

void RejectNextWorkerCreation()
{
    g_rejectWorker = true;
}

namespace {
constexpr int32_t TEST_INSTANCE_ID = 42;

class InspectorMessageTest : public testing::Test {
protected:
    void SetUp() override
    {
        savedInspector_ = std::move(g_inspector);
        savedCallback_ = std::move(g_setConnectCallBack);
        SetConnectCallback(nullptr);
        OnMessage("");
        OnMessage("connected");
        EXPECT_TRUE(WaitForConnection());
        g_inspector = std::make_unique<ConnectInspector>();
        OnMessage("connected");
        EXPECT_TRUE(WaitForConnection());
        g_inspector->connectServer_ = std::make_unique<ConnectServer>(-1, nullptr);
    }

    void TearDown() override
    {
        g_inspector = std::move(savedInspector_);
        SetConnectCallback(savedCallback_);
    }

private:
    std::unique_ptr<ConnectInspector> savedInspector_;
    std::function<void(bool)> savedCallback_;
};

TEST_F(InspectorMessageTest, RepeatedStartKeepsExistingServerAndStopClearsBuffer)
{
    auto *server = g_inspector->connectServer_.get();
    StoreMessage(TEST_INSTANCE_ID, "buffered");
    ASSERT_TRUE(StartServerForSocketPair(-1));
    EXPECT_EQ(g_inspector->connectServer_.get(), server);
    StopServer("test");
    EXPECT_EQ(g_inspector->connectServer_, nullptr);
    EXPECT_TRUE(g_inspector->infoBuffer_.empty());
    StopServer("test");
    EXPECT_TRUE(WaitForConnection());
}

TEST_F(InspectorMessageTest, MissingServerCanBufferAndRetryAfterWorkerFailure)
{
    g_inspector.reset();
    StopServer("absent");
    EXPECT_EQ(HandleDebugManager(nullptr), nullptr);
    EXPECT_EQ(g_inspector, nullptr);
    RejectNextWorkerCreation();
    EXPECT_FALSE(StartServerForSocketPair(-1));
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_EQ(g_inspector->connectServer_, nullptr);
    g_inspector.reset();
    StoreMessage(TEST_INSTANCE_ID, "queued");
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_EQ(g_inspector->infoBuffer_.at(TEST_INSTANCE_ID), "queued");
    RemoveMessage(TEST_INSTANCE_ID);
    EXPECT_TRUE(g_inspector->infoBuffer_.empty());
}

TEST_F(InspectorMessageTest, FailedWorkerCreationClearsPendingMessages)
{
    g_inspector->connectServer_.reset();
    StoreMessage(TEST_INSTANCE_ID, "pending");
    g_rejectWorker = true;
    bool started = StartServerForSocketPair(-1);
    g_rejectWorker = false;
    EXPECT_FALSE(started);
    EXPECT_EQ(g_inspector->connectServer_, nullptr);
    EXPECT_TRUE(g_inspector->infoBuffer_.empty());
}

TEST_F(InspectorMessageTest, StartingNewComponentResetsBufferedConnection)
{
    StoreMessage(TEST_INSTANCE_ID, "old");
    OnMessage("connected");
    EXPECT_FALSE(WaitForConnection());
    // ARM32 starts a worker here. Exercise its rollback without opening a listener.
    g_rejectWorker = true;
    StartServer("new.component");
    g_rejectWorker = false;
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(WaitForConnection());
    EXPECT_TRUE(g_inspector->infoBuffer_.empty());
    EXPECT_EQ(g_inspector->connectServer_, nullptr);
    StopServer("new.component");
}

TEST_F(InspectorMessageTest, CallbackRegistrationBeforeServerCreation)
{
    g_inspector.reset();
    RemoveMessage(TEST_INSTANCE_ID);
    SendMessage("unavailable");
    SetDebugModeCallBack([]() {});
    EXPECT_EQ(g_inspector, nullptr);

    SetSwitchCallBack([](int32_t) {}, TEST_INSTANCE_ID);
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_EQ(g_inspector->instanceId_, TEST_INSTANCE_ID);
    EXPECT_TRUE(g_inspector->createLayoutInfo_);
    g_inspector.reset();
    SetProfilerCallback([](bool) {});
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(g_inspector->setArkUIStateProfilerStatus_);
    g_inspector.reset();
    SetRecordCallback([]() {}, []() {});
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(g_inspector->startRecord_);
    EXPECT_TRUE(g_inspector->stopRecord_);
    g_inspector.reset();
    SetArkUICallback([](const char *) {});
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(g_inspector->arkUICallback_);
    g_inspector.reset();
    SetWMSCallback([](const char *) {});
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(g_inspector->wMSCallback_);
    g_inspector.reset();
    SetCangjieCallback([](const std::string &, SendMsgCB) {});
    ASSERT_NE(g_inspector, nullptr);
    EXPECT_TRUE(g_inspector->cangjieCallback_);
    EXPECT_TRUE(WaitForConnection());
}

TEST_F(InspectorMessageTest, ConnectionTransitionsAndBufferedMessages)
{
    StoreMessage(TEST_INSTANCE_ID, "first");
    StoreMessage(TEST_INSTANCE_ID, "duplicate");
    EXPECT_EQ(g_inspector->infoBuffer_.at(TEST_INSTANCE_ID), "first");
    SendMessage("before connection");
    std::vector<bool> states;
    SetConnectCallback([&states](bool connected) { states.push_back(connected); });
    OnMessage("connected");
    EXPECT_FALSE(WaitForConnection());
    SendMessage("after connection");
    RemoveMessage(TEST_INSTANCE_ID);
    EXPECT_TRUE(g_inspector->infoBuffer_.empty());
    OnMessage("disconnect");
    OnMessage("connected");
    SetDebugModeCallBack([]() {});
    OnMessage("stopDebugger");
    EXPECT_TRUE(WaitForConnection());
    EXPECT_EQ(states, (std::vector<bool> {true, false, true, false}));
}

TEST_F(InspectorMessageTest, DomainMessagesDoNotTriggerLayoutRequests)
{
    std::vector<std::string> messages;
    int32_t instance = -1;
    SetSwitchCallBack([&instance](int32_t id) { instance = id; }, TEST_INSTANCE_ID);
    SetArkUICallback([&messages](const char *msg) { messages.emplace_back(msg); });
    SetWMSCallback([&messages](const char *msg) { messages.emplace_back(msg); });
    SetCangjieCallback([&messages](const std::string &msg, SendMsgCB send) {
        messages.push_back(msg);
        send("ack");
    });
    const std::vector<std::string> requests {
        R"({"method":"ArkUI.tree"})", R"({"method":"WMS.tree"})", "cangjie profiler tree"
    };
    OnMessage(R"({"method":"unknown.test"})");
    for (const auto &request : requests) {
        OnMessage(request);
    }
    EXPECT_EQ(messages, requests);
    EXPECT_EQ(instance, -1);
    OnMessage("tree");
    EXPECT_EQ(instance, TEST_INSTANCE_ID);
}

TEST_F(InspectorMessageTest, RecordingTransitionsAreIdempotent)
{
    std::vector<bool> recording;
    std::vector<bool> profiler;
    SetRecordCallback([&recording]() { recording.push_back(true); }, [&recording]() { recording.push_back(false); });
    SetProfilerCallback([&profiler](bool enabled) { profiler.push_back(enabled); });
    OnMessage("ArkUIStateProfilerOpen");
    OnMessage("rsNodeStartRecord");
    OnMessage("rsNodeStartRecord");
    OnMessage("rsNodeStopRecord");
    OnMessage("rsNodeStopRecord");
    OnMessage("ArkUIStateProfilerClose");
    EXPECT_EQ(recording, (std::vector<bool> {true, false}));
    EXPECT_EQ(profiler, (std::vector<bool> {true, false}));
}

TEST_F(InspectorMessageTest, MissingCallbacksPreserveRecordingState)
{
    for (auto message : {"ArkUIStateProfilerOpen", "ArkUIStateProfilerClose", "rsNodeStartRecord", "rsNodeStopRecord",
                         "tree", "stopDebugger", "cangjie profiler", R"({"method":"ArkUI.test"})",
                         R"({"method":"WMS.test"})", "disconnect"}) {
        OnMessage(message);
        EXPECT_FALSE(g_inspector->isRecording_) << message;
        EXPECT_TRUE(WaitForConnection()) << message;
    }
    OnMessage("connected");
    EXPECT_FALSE(WaitForConnection());
}
}  // namespace
#endif

namespace {
TEST(InspectorLifecycleTest, MissingVmCannotStartSocketDebugger)
{
    constexpr int invalidThreadId = -1;
    EXPECT_FALSE(StartDebugForSocketpair(invalidThreadId, -1));
    EXPECT_FALSE(StartDebugForSocketpair(invalidThreadId, -1, true));
    StopOldDebug(invalidThreadId, "missing");
    StopDebug(nullptr);
    auto response = OperateJsDebugMessageV1(nullptr);
    EXPECT_EQ(response.response, nullptr);
    EXPECT_EQ(response.size, 0U);
}

TEST(InspectorLifecycleTest, BufferOperationsBeforeConnectionPreserveWaitState)
{
    constexpr int instanceId = -13;
    bool waiting = WaitForConnection();
    StoreMessage(instanceId, "one");
    StoreMessage(instanceId, "duplicate");
    SendMessage("before connect");
    RemoveMessage(instanceId);
    RemoveMessage(instanceId);
    EXPECT_EQ(WaitForConnection(), waiting);
}

#if defined(OHOS_PLATFORM)
class InspectorTransportTest : public testing::Test {
protected:
    void SetUp() override
    {
        int sockets[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
        serverFd_ = sockets[0];
        peer_ = sockets[1];
        constexpr int timeoutSeconds = 5;
        timeval timeout {timeoutSeconds, 0};
        ASSERT_EQ(setsockopt(peer_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)), 0);
    }

    void TearDown() override
    {
        if (peer_ >= 0) {
            close(peer_);
        }
        if (serverFd_ >= 0) {
            close(serverFd_);
        }
    }

    void ExchangeFrames(bool sendClose)
    {
        const std::string upgrade = "GET / HTTP/1.1\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        ASSERT_EQ(send(peer_, upgrade.data(), upgrade.size(), MSG_NOSIGNAL), static_cast<ssize_t>(upgrade.size()));
        std::string response;
        while (response.find("\r\n\r\n") == std::string::npos) {
            char buffer[256];
            auto bytes = recv(peer_, buffer, sizeof(buffer), 0);
            ASSERT_GT(bytes, 0);
            response.append(buffer, bytes);
        }
        ASSERT_NE(response.find("101 Switching Protocols"), std::string::npos);
        ClientFrameBuilder frame(true, FrameType::TEXT, {1, 2, 3, 4});
        auto text = frame.SetPayload("request").Build();
        ASSERT_EQ(send(peer_, text.data(), text.size(), MSG_NOSIGNAL), static_cast<ssize_t>(text.size()));
        auto reply = ServerFrameBuilder(true, FrameType::TEXT).SetPayload("ack").Build();
        std::string received(reply.size(), '\0');
        ASSERT_EQ(recv(peer_, received.data(), received.size(), MSG_WAITALL), static_cast<ssize_t>(reply.size()));
        EXPECT_EQ(received, reply);
        if (sendClose) {
            auto end = ClientFrameBuilder(true, FrameType::CLOSE, {1, 2, 3, 4}).Build();
            ASSERT_EQ(send(peer_, end.data(), end.size(), MSG_NOSIGNAL), static_cast<ssize_t>(end.size()));
        }
    }

    template <typename Server>
    void Run(Server &server, bool sendClose = false)
    {
        serverFd_ = -1;  // RunServer takes ownership of the server endpoint.
        std::thread peer([this, sendClose]() {
            ExchangeFrames(sendClose);
            shutdown(peer_, SHUT_WR);
        });
        server.RunServer();
        peer.join();
    }

    int serverFd_ {-1};
    int peer_ {-1};
};

TEST_F(InspectorTransportTest, SocketPairDispatchesAndTranslatesEof)
{
    std::vector<std::string> received;
    DebugInfo info;
    info.socketfd = serverFd_;
    WsServer server(info, [&received, &server](std::string &&message) {
        received.emplace_back(std::move(message));
        if (received.back() == "request") {
            server.SendReply("ack");
        }
    });
    Run(server);
    ASSERT_EQ(received.size(), 2U);
    EXPECT_EQ(received.front(), "request");
    EXPECT_NE(received.back().find("Debugger.clientDisconnect"), std::string::npos);
}

TEST_F(InspectorTransportTest, ConnectServerForwardsDisconnectToClientCallback)
{
    std::vector<std::string> received;
    ConnectServer server(serverFd_, [&received, &server](std::string &&message) {
        received.emplace_back(std::move(message));
        if (received.back() == "request") {
            server.SendMessage("ack");
        }
    });
    Run(server);
    EXPECT_EQ(received, (std::vector<std::string> {"request", "disconnect"}));
}

TEST_F(InspectorTransportTest, CloseControlFrameIsNotDispatchedAsText)
{
    std::vector<std::string> received;
    DebugInfo info;
    info.socketfd = serverFd_;
    WsServer server(info, [&received, &server](std::string &&message) {
        received.emplace_back(std::move(message));
        if (received.back() == "request") {
            server.SendReply("ack");
        }
    });
    Run(server, true);
    EXPECT_EQ(received, (std::vector<std::string> {"request"}));
}

TEST(InspectorLifecycleTest, OversizedLocalNamesRejectBothListeners)
{
    DebugInfo info;
    info.componentName.assign(sizeof(sockaddr_un::sun_path), 'x');
    std::vector<std::string> received;
    auto receive = [&received](std::string &&message) { received.emplace_back(std::move(message)); };
    ConnectServer invalid(-1, receive);
    invalid.RunServer();
    invalid.SendMessage("ignored");
    EXPECT_TRUE(received.empty());
    ConnectServer connection(info.componentName, receive);
    connection.RunServer();
    connection.SendMessage("ignored");
    EXPECT_TRUE(received.empty());
    for (int instance : {0, 1}) {
        info.instanceId = instance;
        WsServer server(info, receive);
        server.RunServer();
        server.SendReply("unavailable");
        ASSERT_EQ(received.size(), 1U);
        EXPECT_NE(received.front().find("Debugger.clientDisconnect"), std::string::npos);
        received.clear();
    }
}
#endif

#if defined(OHOS_PLATFORM) || defined(LINUX_PLATFORM)
TEST(InspectorLifecycleTest, RejectsMalformedDomains)
{
    for (auto input : {"invalid", "[]", "{}", R"({"method":false})", R"({"method":""})", R"({"method":"ArkUI"})",
                       R"({"method":".event"})", R"({"method":"WMS."})"}) {
        ConnectRequest request(input);
        EXPECT_FALSE(request.IsValid());
        EXPECT_TRUE(request.GetDomain().empty());
    }
    for (std::string domain : {"ArkUI", "WMS", "Other"}) {
        ConnectRequest request(R"({"method":")" + domain + R"(.event.more"})");
        EXPECT_TRUE(request.IsValid());
        EXPECT_EQ(request.GetDomain(), domain);
    }
}

TEST(InspectorLifecycleTest, LoaderDistinguishesLibraryAndSymbolFailures)
{
    EXPECT_EQ(Load("no-such-ark-inspector-test-library.so"), nullptr);
    CloseHandle(nullptr);
#if defined(OHOS_PLATFORM)
    void *handle = Load("libc.so");
#else
    void *handle = Load("libc.so.6");
#endif
    ASSERT_NE(handle, nullptr);
    EXPECT_NE(ResolveSymbol(handle, "strlen"), nullptr);
    EXPECT_EQ(ResolveSymbol(handle, "NoSuchArkInspectorTestSymbol"), nullptr);
    CloseHandle(handle);
}

TEST(InspectorLifecycleTest, UninitializedBacktraceAndMessageFallbacks)
{
    EXPECT_FALSE(IsStaticRuntimeOnCurrentThreadForStatic());
    for (const auto &response : {GetStaticCallFramesForStatic(), OperateJsDebugMessageForStatic("{}"),
                                 GetJsBacktraceV1(), OperateJsDebugMessageV1("{}")}) {
        EXPECT_EQ(response.size, 0U);
        EXPECT_EQ(response.response, nullptr);
    }
    EXPECT_STREQ(GetJsBacktrace(), "");
    EXPECT_STREQ(OperateJsDebugMessage("{}"), "");
}

TEST(InspectorLifecycleTest, HybridMalformedSessionDoesNotPostWork)
{
    Inspector inspector;
    int posted = 0;
    inspector.debuggerPostTask_ = [&posted](auto &&) { ++posted; };
    inspector.OnMessage(R"({"sessionId":"invalid"})", true);
    inspector.OnMessage(R"({"sessionId":"-1"})", true);
    EXPECT_EQ(posted, 0);
}

TEST(InspectorLifecycleTest, StopBeforeListenPreventsLateStartup)
{
    std::vector<std::string> messages;
    WsServer server(DebugInfo {}, [&messages](std::string &&message) { messages.push_back(std::move(message)); });
    // The worker exits before opening the listener. StopServer still owns the join.
    ASSERT_EQ(pthread_create(&server.tid_, nullptr, [](void *) -> void * { return nullptr; }, nullptr), 0);
    server.StopServer();
    server.RunServer();
    server.SendReply("ignored");
    EXPECT_TRUE(messages.empty());
}

TEST(InspectorLifecycleTest, RepliesBeforeInitializationAndAfterFailedListen)
{
    std::vector<std::string> messages;
    auto receive = [&messages](std::string &&msg) { messages.push_back(std::move(msg)); };
    ConnectServer pair(-1, receive);
    ConnectServer named("test", receive);
    pair.SendMessage("ignored");
    pair.StopServer();
    named.SendMessage("ignored");
    named.StopServer();
    DebugInfo info;
    info.port = -1;
    info.socketfd = -1;
    WsServer server(info, receive);
    server.SendReply("ignored");
    EXPECT_TRUE(messages.empty());
    server.RunServer();
    server.SendReply("failed");
    ASSERT_EQ(messages.size(), 1U);
    EXPECT_NE(messages.front().find("Debugger.clientDisconnect"), std::string::npos);
}
#endif
}  // namespace
}  // namespace OHOS::ArkCompiler::Toolchain
