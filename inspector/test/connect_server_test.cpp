/**
 * Copyright (c) 2024-2026 Huawei Device Co., Ltd.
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

#include <atomic>
#include <mutex>
#include "gtest/gtest.h"
#include "inspector/connect_inspector.h"
#include "inspector/connect_server.h"
#include "websocket/client/websocket_client.h"
#include "websocket/server/websocket_server.h"

using namespace OHOS::ArkCompiler::Toolchain;

namespace panda::test {
class ConnectServerTest : public testing::Test {
public:
    static void SetUpTestCase()
    {
        GTEST_LOG_(INFO) << "ConnectServerTest::SetUpTestCase";
    }

    static void TearDownTestCase()
    {
        GTEST_LOG_(INFO) << "ConnectServerTest::TearDownTestCase";
    }

    void SetUp() override {}

    void TearDown() override {}

#if defined(OHOS_PLATFORM)
    static constexpr char CONNECTED_MESSAGE_TEST[] = "connected";
    static constexpr char REQUEST_MESSAGE_TEST[] = "tree";
    static constexpr char STOPDEBUGGER_MESSAGE_TEST[] = "stopDebugger";
    static constexpr char OPEN_ARKUI_STATE_PROFILER_TEST[] = "ArkUIStateProfilerOpen";
    static constexpr char CLOSE_ARKUI_STATE_PROFILER_TEST[] = "ArkUIStateProfilerClose";
    static constexpr char START_RECORD_MESSAGE_TEST[] = "rsNodeStartRecord";
    static constexpr char STOP_RECORD_MESSAGE_TEST[] = "rsNodeStopRecord";
    static constexpr char ARKUI_MESSAGE[] = "{\"method\": \"ArkUI.test\"}";
    static constexpr char WMS_MESSAGE[] = "{\"method\": \"WMS.test\"}";
    static constexpr char CANGJIE_MESSAGE_TEST[] = "cangjie profiler";

    static constexpr char HELLO_INSPECTOR_CLIENT[] = "hello inspector client";
    static constexpr char INSPECTOR_SERVER_OK[]    = "inspector server ok";
    static constexpr char INSPECTOR_RUN[]          = "inspector run";
    static constexpr char INSPECTOR_QUIT[]         = "inspector quit";
    static constexpr int32_t WAIT_TIME = 2;
    static constexpr int32_t CLIENT_WAIT_TIME = WAIT_TIME * 2;
#endif
};

std::atomic<bool> g_profilerFlag = false;
std::atomic<bool> g_connectFlag = false;
std::atomic<int32_t> g_createInfoId = 0;
int32_t g_instanceId = 1;
std::atomic<bool> g_profilerCalled = false;
std::atomic<bool> g_startRecordCalled = false;
std::atomic<bool> g_stopRecordCalled = false;
std::atomic<bool> g_debugModeCalled = false;
std::mutex g_callbackMessageMutex;
std::string g_arkUIMsg = "";
std::string g_wMSMsg = "";
std::string g_cangjieMsg = "";

void CallbackInit()
{
    g_profilerFlag = false;
    g_connectFlag = false;
    g_createInfoId = 0;
    g_profilerCalled = false;
    g_startRecordCalled = false;
    g_stopRecordCalled = false;
    g_debugModeCalled = false;
    {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        g_arkUIMsg = "";
        g_wMSMsg = "";
        g_cangjieMsg = "";
    }

    SetProfilerCallback(nullptr);

    auto connectCb = [](bool flag) -> void {
        g_connectFlag = flag;
    };
    SetConnectCallback(connectCb);

    // All request callbacks are unregistered first to test error responses.
    SetDebugModeCallBack(nullptr);
    SetSwitchCallBack(nullptr, g_instanceId);
    SetRecordCallback(nullptr, nullptr);
    SetArkUICallback(nullptr);
    SetWMSCallback(nullptr);
    CJCallback cangjieCallback;
    SetCangjieCallback(cangjieCallback);

    GTEST_LOG_(INFO) << "ConnectServerTest::CallbackInit finished";
}

HWTEST_F(ConnectServerTest, InspectorBasicTest, testing::ext::TestSize.Level0)
{
    ASSERT_TRUE(WaitForConnection());
}

#if defined(OHOS_PLATFORM)
static std::string CallbackErrorMessage(const char *command, const char *callbackName)
{
    return "{\"type\":\"error\",\"code\":1,\"message\":\"" + std::string(command) +
           " failed: " + callbackName + " callback is not registered\"}";
}

static void SendInitialInspectorRequests(WebSocketClient &clientSocket)
{
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::CONNECTED_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::OPEN_ARKUI_STATE_PROFILER_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::REQUEST_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::START_RECORD_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::STOP_RECORD_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::ARKUI_MESSAGE));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::WMS_MESSAGE));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::CANGJIE_MESSAGE_TEST));
}

static void VerifyCallbackErrorResponses(WebSocketClient &clientSocket)
{
    EXPECT_STREQ(clientSocket.Decode().c_str(), ConnectServerTest::HELLO_INSPECTOR_CLIENT);
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage(
        ConnectServerTest::OPEN_ARKUI_STATE_PROFILER_TEST, "setArkUIStateProfilerStatus"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage(ConnectServerTest::REQUEST_MESSAGE_TEST,
        "createLayoutInfo"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage(
        ConnectServerTest::START_RECORD_MESSAGE_TEST, "startRecord"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage(
        ConnectServerTest::STOP_RECORD_MESSAGE_TEST, "stopRecord"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage("ArkUI", "arkUICallback"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage("WMS", "wMSCallback"));
    EXPECT_EQ(clientSocket.Decode(), CallbackErrorMessage(ConnectServerTest::CANGJIE_MESSAGE_TEST,
        "cangjieCallback"));
}

static void SendRegisteredInspectorRequests(WebSocketClient &clientSocket)
{
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::OPEN_ARKUI_STATE_PROFILER_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::REQUEST_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::START_RECORD_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::STOP_RECORD_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::ARKUI_MESSAGE));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::WMS_MESSAGE));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::CANGJIE_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::STOPDEBUGGER_MESSAGE_TEST));
    EXPECT_TRUE(clientSocket.SendReply(ConnectServerTest::CLOSE_ARKUI_STATE_PROFILER_TEST));
}

static void RunInspectorClient(int appPid)
{
    WebSocketClient clientSocket;
    ASSERT_TRUE(clientSocket.InitToolchainWebSocketForSockName(std::to_string(appPid)));
    ASSERT_TRUE(clientSocket.ClientSendWSUpgradeReq());
    ASSERT_TRUE(clientSocket.ClientRecvWSUpgradeRsp());
    SendInitialInspectorRequests(clientSocket);
    VerifyCallbackErrorResponses(clientSocket);
    std::string recv = clientSocket.Decode();
    EXPECT_STREQ(recv.c_str(), ConnectServerTest::INSPECTOR_SERVER_OK);
    if (strcmp(recv.c_str(), ConnectServerTest::INSPECTOR_SERVER_OK) == 0) {
        SendRegisteredInspectorRequests(clientSocket);
    }

    sleep(ConnectServerTest::CLIENT_WAIT_TIME);
    clientSocket.Close();
}

static bool VerifyInitialServerState()
{
    EXPECT_FALSE(g_profilerCalled.load());
    EXPECT_FALSE(g_profilerFlag.load());
    EXPECT_EQ(g_createInfoId.load(), 0);
    EXPECT_TRUE(g_connectFlag.load());
    {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        EXPECT_TRUE(g_arkUIMsg.empty());
        EXPECT_TRUE(g_wMSMsg.empty());
        EXPECT_TRUE(g_cangjieMsg.empty());
    }
    EXPECT_FALSE(g_startRecordCalled.load());
    EXPECT_FALSE(g_stopRecordCalled.load());
    EXPECT_FALSE(g_debugModeCalled.load());
    return !testing::Test::HasFailure();
}

static void RegisterConnectorCallbacks()
{
    auto profilerCb = [](bool flag) -> void {
        g_profilerCalled = true;
        g_profilerFlag = flag;
    };
    SetProfilerCallback(profilerCb);

    auto debugModeCb = []() -> void {
        g_debugModeCalled = true;
    };
    SetDebugModeCallBack(debugModeCb);

    auto createInfoCb = [](int32_t id) -> void {
        g_createInfoId = id;
    };
    SetSwitchCallBack(createInfoCb, g_instanceId);

    auto startRecordFunc = []() -> void {
        g_startRecordCalled = true;
    };
    auto stopRecordFunc = []() -> void {
        g_stopRecordCalled = true;
    };
    SetRecordCallback(startRecordFunc, stopRecordFunc);

    auto arkUICb = [](const char *msg) -> void {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        g_arkUIMsg = msg;
    };
    SetArkUICallback(arkUICb);

    auto wMSCb = [](const char *msg) -> void {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        g_wMSMsg = msg;
    };
    SetWMSCallback(wMSCb);

    CJCallback cangjieCb = [](const std::string &message, SendMsgCB) -> void {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        g_cangjieMsg = message;
    };
    SetCangjieCallback(cangjieCb);
}

static bool VerifySecondServerState()
{
    EXPECT_TRUE(g_profilerCalled.load());
    EXPECT_EQ(g_createInfoId.load(), g_instanceId);
    EXPECT_TRUE(g_startRecordCalled.load());
    EXPECT_TRUE(g_stopRecordCalled.load());
    EXPECT_TRUE(g_debugModeCalled.load());
    {
        std::lock_guard<std::mutex> lock(g_callbackMessageMutex);
        EXPECT_STREQ(g_arkUIMsg.c_str(), ConnectServerTest::ARKUI_MESSAGE);
        EXPECT_STREQ(g_wMSMsg.c_str(), ConnectServerTest::WMS_MESSAGE);
        EXPECT_STREQ(g_cangjieMsg.c_str(), ConnectServerTest::CANGJIE_MESSAGE_TEST);
    }
    EXPECT_FALSE(g_profilerFlag.load());
    EXPECT_FALSE(g_connectFlag.load());
    EXPECT_TRUE(WaitForConnection());
    return !testing::Test::HasFailure();
}
#endif

HWTEST_F(ConnectServerTest, InspectorConnectTest, testing::ext::TestSize.Level0)
{
    CallbackInit();
#if defined(OHOS_PLATFORM)
    int appPid = getprocpid();
    int oldProcessfd = -2;
    ASSERT_TRUE(StartServerForSocketPair(oldProcessfd));
    // test ConnectServer is not nullptr
    ASSERT_TRUE(StartServerForSocketPair(oldProcessfd));
    StoreMessage(g_instanceId, HELLO_INSPECTOR_CLIENT);
    // Waiting for the ConnectServer to start running
    sleep(WAIT_TIME);
    pid_t pid = fork();
    if (pid == 0) {
        RunInspectorClient(appPid);
        return;
    } else if (pid > 0) {
        // Waiting for executing the message instruction sent by the client
        sleep(WAIT_TIME);
        ASSERT_TRUE(VerifyInitialServerState());
        EXPECT_FALSE(WaitForConnection());

        // Register all request callbacks before the client sends commands again.
        RegisterConnectorCallbacks();
        SendMessage(INSPECTOR_SERVER_OK);

        // Waiting for executing the message instruction sent by the client
        sleep(WAIT_TIME);
        ASSERT_TRUE(VerifySecondServerState());

        StopServer("InspectorConnectTest");
    }
    else {
        std::cerr << "InspectorConnectTest::fork failed" << std::endl;
    }
    RemoveMessage(g_instanceId);
#endif
}

} // namespace panda::test
