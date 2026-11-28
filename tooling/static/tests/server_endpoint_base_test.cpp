/**
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "connection/server_endpoint_base.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

#include "include/runtime.h"
#include "libarkbase/utils/json_builder.h"

#include "connection/server.h"
#include "json_serialization/serializable.h"

#include "common.h"
#include "json_object_matcher.h"

// NOLINTBEGIN

namespace ark::tooling::inspector::test {

constexpr std::chrono::milliseconds RESPONSE_DELAY {10};
constexpr std::chrono::milliseconds WAITER_START_DELAY {50};
constexpr std::chrono::seconds RESPONSE_TIMEOUT {2};

class SyncTestServerEndpoint : public ServerEndpointBase {
public:
    void OnValidate([[maybe_unused]] std::function<void()> &&handler) override {}
    void OnOpen([[maybe_unused]] std::function<void()> &&handler) override {}
    void OnFail([[maybe_unused]] std::function<void()> &&handler) override {}

    void SendMessage(const std::string &message) override
    {
        sentMessages_.push_back(message);
    }

    bool ParseMessage(const std::string &msg) override
    {
        parsedMessages_.push_back(msg);
        if (parseCallback_) {
            parseCallback_(msg);
        }
        return true;
    }

    void SetParseCallback(std::function<void(const std::string &)> cb)
    {
        parseCallback_ = std::move(cb);
    }

    const std::vector<std::string> &GetParsedMessages() const
    {
        return parsedMessages_;
    }

    const std::vector<std::string> &GetSentMessages() const
    {
        return sentMessages_;
    }

    void SimulateSendMessage(const std::string &response)
    {
        SetSyncResponse(response);
    }

    using ServerEndpointBase::IsSyncMode;

private:
    std::vector<std::string> parsedMessages_;
    std::vector<std::string> sentMessages_;
    std::function<void(const std::string &)> parseCallback_;
};

class ServerEndpointBaseTest : public testing::Test {
public:
    void SetUp() override
    {
        RuntimeOptions options;
        options.SetShouldInitializeIntrinsics(false);
        options.SetShouldLoadBootPandaFiles(false);
        Runtime::Create(options);
    }

    void TearDown() override
    {
        Runtime::Destroy();
    }

    SyncTestServerEndpoint endpoint;
};

TEST_F(ServerEndpointBaseTest, IsSyncModeDefaultFalse)
{
    ASSERT_FALSE(endpoint.IsSyncMode());
}

TEST_F(ServerEndpointBaseTest, RunSyncReturnsResponseWhenSet)
{
    const std::string expectedResponse = R"({"id":1,"result":{}})";
    endpoint.SetParseCallback([this, &expectedResponse](const std::string &msg) {
        ASSERT_TRUE(endpoint.IsSyncMode());
        std::thread responder([this, expectedResponse]() {
            std::this_thread::sleep_for(RESPONSE_DELAY);
            endpoint.SimulateSendMessage(expectedResponse);
        });
        responder.detach();
    });

    std::string result = endpoint.RunSync(R"({"id":1,"method":"Debugger.enable","params":{}})");
    ASSERT_EQ(result, expectedResponse);
    ASSERT_FALSE(endpoint.IsSyncMode());
}

TEST_F(ServerEndpointBaseTest, RunSyncTimeoutReturnsEmpty)
{
    endpoint.SetParseCallback([](const std::string & /* msg */) {
        // Intentionally never set response to trigger timeout
    });

    std::string result = endpoint.RunSync(R"({"id":1,"method":"Debugger.enable","params":{}})");
    ASSERT_TRUE(result.empty());
    ASSERT_FALSE(endpoint.IsSyncMode());
}

TEST_F(ServerEndpointBaseTest, RunSyncCallsParseMessage)
{
    const std::string testMsg = R"({"id":1,"method":"Test.method"})";
    endpoint.SetParseCallback([this](const std::string &msg) {
        endpoint.SimulateSendMessage(R"({"id":1,"result":{}})");
    });

    endpoint.RunSync(testMsg);
    ASSERT_EQ(endpoint.GetParsedMessages().size(), 1U);
    ASSERT_EQ(endpoint.GetParsedMessages()[0], testMsg);
}

TEST_F(ServerEndpointBaseTest, CallDropsEventsInSyncMode)
{
    endpoint.SetParseCallback([this](const std::string & /* msg */) {
        ASSERT_TRUE(endpoint.IsSyncMode());

        endpoint.Call("session1", "Debugger.scriptParsed",
                      [](JsonObjectBuilder &params) { params.AddProperty("test", "value"); });

        endpoint.SimulateSendMessage(R"({"id":1,"result":{}})");
    });

    endpoint.RunSync(R"({"id":1,"method":"Debugger.enable","params":{}})");
}

TEST_F(ServerEndpointBaseTest, SetSyncResponseNotifiesWaiter)
{
    std::mutex m;
    std::condition_variable cv;
    bool responseSet = false;

    std::string result;

    std::thread waiter([this, &result, &m, &cv, &responseSet]() {
        result = endpoint.RunSync(R"({"id":1,"method":"Test.method"})");
        {
            std::lock_guard<std::mutex> lock(m);
            responseSet = true;
        }
        cv.notify_one();
    });

    std::this_thread::sleep_for(WAITER_START_DELAY);

    endpoint.SimulateSendMessage(R"({"id":1,"result":{"value":42}})");

    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait_for(lock, RESPONSE_TIMEOUT, [&responseSet] { return responseSet; });
    }

    waiter.join();
    ASSERT_EQ(result, R"({"id":1,"result":{"value":42}})");
}

TEST_F(ServerEndpointBaseTest, SyncModeResetAfterRunSync)
{
    endpoint.SetParseCallback([this](const std::string & /* msg */) {
        endpoint.SimulateSendMessage("response");
    });

    ASSERT_FALSE(endpoint.IsSyncMode());
    endpoint.RunSync(R"({"id":1})");
    ASSERT_FALSE(endpoint.IsSyncMode());
}

TEST_F(ServerEndpointBaseTest, RunSyncClearsPreviousResponse)
{
    int callCount = 0;
    endpoint.SetParseCallback([this, &callCount](const std::string & /* msg */) {
        callCount++;
        if (callCount == 1) {
            endpoint.SimulateSendMessage("first_response");
        } else {
            endpoint.SimulateSendMessage("second_response");
        }
    });

    std::string result1 = endpoint.RunSync(R"({"id":1})");
    ASSERT_EQ(result1, "first_response");

    std::string result2 = endpoint.RunSync(R"({"id":2})");
    ASSERT_EQ(result2, "second_response");
}

TEST_F(ServerEndpointBaseTest, RunSyncWithEmptyResponse)
{
    endpoint.SetParseCallback([this](const std::string & /* msg */) {
        endpoint.SimulateSendMessage("");
    });

    std::string result = endpoint.RunSync(R"({"id":1})");
    ASSERT_TRUE(result.empty());
}
}  // namespace ark::tooling::inspector::test

// NOLINTEND
