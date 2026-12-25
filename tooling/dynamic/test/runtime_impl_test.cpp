/**
 * Copyright (c) 2022-2026 Huawei Device Co., Ltd.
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

#include "agent/runtime_impl.h"
#include "ecmascript/tests/test_helper.h"
#include "tooling/dynamic/protocol_handler.h"

using namespace panda::ecmascript;
using namespace panda::ecmascript::tooling;

namespace panda::ecmascript::tooling {
class RuntimeImplFriendTest {
public:
    explicit RuntimeImplFriendTest(std::unique_ptr<RuntimeImpl> &runtimeImpl)
    {
        runtimeImpl_ = std::move(runtimeImpl);
    }

    RuntimeImpl *Get()
    {
        return runtimeImpl_.get();
    }

    void AdjustStartAndLength(const GetPropertiesParams &params, int32_t &start, int32_t &length)
    {
        runtimeImpl_->AdjustStartAndLength(params, start, length);
    }

    void RegisterObject(RemoteObjectId id, Local<JSValueRef> value)
    {
        runtimeImpl_->properties_[id] = Global<JSValueRef>(runtimeImpl_->vm_, value);
    }

    void CollectPropertiesFromKeys(Local<JSValueRef> value, Local<ArrayRef> keys, int32_t start, int32_t end,
        bool isAccessorOnly, std::vector<std::unique_ptr<PropertyDescriptor>> *outPropertyDesc)
    {
        runtimeImpl_->CollectPropertiesFromKeys(value, keys, start, end, isAccessorOnly, outPropertyDesc);
    }

    RemoteObjectId RegisteredCount() const
    {
        return runtimeImpl_->curObjectId_;
    }

private:
    std::unique_ptr<RuntimeImpl> runtimeImpl_ {};
};
}

namespace panda::test {
class RuntimeImplTest : public testing::Test {
public:
    static void SetUpTestCase()
    {
        GTEST_LOG_(INFO) << "SetUpTestCase";
    }

    static void TearDownTestCase()
    {
        GTEST_LOG_(INFO) << "TearDownCase";
    }

    void SetUp() override
    {
        TestHelper::CreateEcmaVMWithScope(ecmaVm, thread, scope);
    }

    void TearDown() override
    {
        TestHelper::DestroyEcmaVMWithScope(ecmaVm, scope);
    }

protected:
    EcmaVM *ecmaVm {nullptr};
    EcmaHandleScope *scope {nullptr};
    JSThread *thread {nullptr};
};

HWTEST_F_L0(RuntimeImplTest, DispatcherImplDispatch)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));
    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.test","params":{}})";
    DispatchRequest request(msg);
    dispatcherImpl->Dispatch(request);
    ASSERT_TRUE(result.find("unknown method: test") != std::string::npos);

    msg = std::string() + R"({"id":0,"method":"Rumtime.enable","params":{}})";
    DispatchRequest request1(msg);
    dispatcherImpl->Dispatch(request1);
    ASSERT_TRUE(result.find("protocols") != std::string::npos);
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplEnable)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));

    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.enable","params":{}})";
    std::unique_ptr<PtBaseReturns> res = nullptr;
    DispatchRequest request1(msg);
    DispatchResponse response = dispatcherImpl->Enable(request1, res);
    channel->SendResponse(request1, response, *res);
    ASSERT_TRUE(result.find("protocols") != std::string::npos);
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplDisable)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));

    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.disable","params":{}})";
    DispatchRequest request1(msg);
    DispatchResponse response = dispatcherImpl->Disable(request1);
    channel->SendResponse(request1, response, PtBaseReturns());
    ASSERT_TRUE(result == "{\"id\":0,\"result\":{}}");
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplRunIfWaitingForDebugger)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));

    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.runIfWaitingForDebugger","params":{}})";
    DispatchRequest request1(msg);
    DispatchResponse response = dispatcherImpl->RunIfWaitingForDebugger(request1);
    channel->SendResponse(request1, response, PtBaseReturns());
    ASSERT_TRUE(result == "{\"id\":0,\"result\":{}}");
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplGetProperties__001)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));

    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.getProperties","params":{"objectId":0}})";
    DispatchRequest request(msg);
    std::unique_ptr<PtBaseReturns> res = nullptr;
    DispatchResponse response = dispatcherImpl->GetProperties(request, res);
    channel->SendResponse(request, response, *res);
    ASSERT_TRUE(result.find("wrong params") != std::string::npos);

    msg = std::string() + R"({"id":0,"method":"Rumtime.getProperties","params":{"objectId":"0"}})";
    DispatchRequest request1(msg);
    response = dispatcherImpl->GetProperties(request1, res);
    channel->SendResponse(request1, response, *res);
    ASSERT_TRUE(result.find("Unknown object id") != std::string::npos);
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplGetProperties__002)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));
    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.getProperties","params":{"objectId":"0"}})";
    DispatchRequest request(msg);
    std::unique_ptr<PtBaseReturns> resultPtr;
    DispatchResponse response = dispatcherImpl->GetProperties(request, resultPtr);
    EXPECT_STREQ(response.GetMessage().c_str(), "Unknown object id");
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplGetHeapUsage)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));

    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.getHeapUsage ","params":{}})";
    DispatchRequest request(msg);
    std::unique_ptr<PtBaseReturns> res = nullptr;
    DispatchResponse response = dispatcherImpl->GetHeapUsage(request, res);
    channel->SendResponse(request, response, *res);
    ASSERT_TRUE(result.find("usedSize") != std::string::npos);
    ASSERT_TRUE(result.find("totalSize") != std::string::npos);
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplDispatchDisable)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));
    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.disable","params":{}})";
    DispatchRequest request1(msg);
    dispatcherImpl->Dispatch(request1);
    ASSERT_TRUE(result == "{\"id\":0,\"result\":{}}");
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplDispatchRunIfWaitingForDebugger)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));
    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.runIfWaitingForDebugger","params":{}})";
    DispatchRequest request1(msg);
    dispatcherImpl->Dispatch(request1);
    ASSERT_TRUE(result == "{\"id\":0,\"result\":{}}");
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, DispatcherImplDispatchGetHeapUsage)
{
    std::string result = "";
    std::function<void(const void*, const std::string &)> callback =
        [&result]([[maybe_unused]] const void *ptr, const std::string &temp) {result = temp;};
    ProtocolChannel *channel = new ProtocolHandler(callback, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    auto dispatcherImpl = std::make_unique<RuntimeImpl::DispatcherImpl>(channel, std::move(runtimeImpl));
    std::string msg = std::string() + R"({"id":0,"method":"Rumtime.getHeapUsage","params":{}})";
    DispatchRequest request1(msg);
    dispatcherImpl->Dispatch(request1);
    ASSERT_FALSE(result.empty());
    ASSERT_TRUE(result.find("usedSize") != std::string::npos);
    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

using ToolingPropertyDescriptor = panda::ecmascript::tooling::PropertyDescriptor;

static Local<ArrayRef> MakeArray(EcmaVM *vm, uint32_t length)
{
    Local<ArrayRef> array = ArrayRef::New(vm, length);
    for (uint32_t i = 0; i < length; ++i) {
        array->Set(vm, i, Local<JSValueRef>(NumberRef::New(vm, i)));
    }
    return array;
}

static std::vector<std::string> PropertyNames(const std::vector<std::unique_ptr<ToolingPropertyDescriptor>> &props)
{
    std::vector<std::string> names;
    for (const auto &desc : props) {
        if (desc != nullptr) {
            names.push_back(desc->GetName());
        }
    }
    return names;
}

HWTEST_F_L0(RuntimeImplTest, GetPropertiesArrayRangeFastPathWindow)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    RuntimeImplFriendTest helper(runtimeImpl);
    Local<ArrayRef> array = MakeArray(ecmaVm, 10);
    constexpr RemoteObjectId kArrayId = 42;
    helper.RegisterObject(kArrayId, array);

    auto params = GetPropertiesParams::Create(*PtJson::Parse(R"({"objectId":"0","start":3,"count":4})"));
    ASSERT_NE(params, nullptr);
    params->SetObjectId(kArrayId).SetOwnProperties(true);

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> props;
    DispatchResponse resp = helper.Get()->GetProperties(*params, &props, nullptr, nullptr, nullptr);
    ASSERT_TRUE(resp.IsOk());
    EXPECT_EQ(PropertyNames(props), (std::vector<std::string>{"3", "4", "5", "6"}));

    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, GetPropertiesArrayRangeFastPathStartBeyondLength)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    RuntimeImplFriendTest helper(runtimeImpl);
    Local<ArrayRef> array = MakeArray(ecmaVm, 5);
    constexpr RemoteObjectId kArrayId = 7;
    helper.RegisterObject(kArrayId, array);

    auto params = GetPropertiesParams::Create(*PtJson::Parse(R"({"objectId":"0","start":100,"count":4})"));
    ASSERT_NE(params, nullptr);
    params->SetObjectId(kArrayId).SetOwnProperties(true);

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> props;
    DispatchResponse resp = helper.Get()->GetProperties(*params, &props, nullptr, nullptr, nullptr);
    ASSERT_TRUE(resp.IsOk());
    EXPECT_TRUE(PropertyNames(props).empty());

    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, GetPropertiesArrayInvalidRange)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    RuntimeImplFriendTest helper(runtimeImpl);
    Local<ArrayRef> array = MakeArray(ecmaVm, 3);
    constexpr RemoteObjectId kArrayId = 11;
    helper.RegisterObject(kArrayId, array);

    auto params = GetPropertiesParams::Create(*PtJson::Parse(R"({"objectId":"0","start":1,"count":0})"));
    ASSERT_NE(params, nullptr);
    EXPECT_FALSE(params->IsValidRequestUsingRange());
    params->SetObjectId(kArrayId).SetOwnProperties(true);

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> props;
    DispatchResponse resp = helper.Get()->GetProperties(*params, &props, nullptr, nullptr, nullptr);
    ASSERT_TRUE(resp.IsOk());
    EXPECT_EQ(PropertyNames(props), (std::vector<std::string>{"0", "1", "2", "length"}));

    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, GetPropertiesSkipMissingKeys)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    RuntimeImplFriendTest helper(runtimeImpl);
    
    Local<ArrayRef> array = MakeArray(ecmaVm, 3);
    Local<ArrayRef> keys = ArrayRef::New(ecmaVm, 4);
    keys->Set(ecmaVm, static_cast<uint32_t>(0), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "0")));
    keys->Set(ecmaVm, static_cast<uint32_t>(1), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "1")));
    keys->Set(ecmaVm, static_cast<uint32_t>(2), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "2")));
    keys->Set(ecmaVm, static_cast<uint32_t>(3), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "99")));

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> props;
    helper.CollectPropertiesFromKeys(array, keys, 0, 4, false, &props);
    EXPECT_EQ(PropertyNames(props), (std::vector<std::string>{"0", "1", "2"}));

    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

HWTEST_F_L0(RuntimeImplTest, GetPropertiesFromKeysAccessorOnlyAndObjectRegistration)
{
    ProtocolChannel *channel = new ProtocolHandler(nullptr, ecmaVm);
    auto runtimeImpl = std::make_unique<RuntimeImpl>(ecmaVm, channel);
    RuntimeImplFriendTest helper(runtimeImpl);
    
    Local<ArrayRef> array = MakeArray(ecmaVm, 2);
    Local<ArrayRef> keys = ArrayRef::New(ecmaVm, 2);
    keys->Set(ecmaVm, static_cast<uint32_t>(0), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "0")));
    keys->Set(ecmaVm, static_cast<uint32_t>(1), Local<JSValueRef>(StringRef::NewFromUtf8(ecmaVm, "1")));

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> accessorOnly;
    RemoteObjectId before = helper.RegisteredCount();
    helper.CollectPropertiesFromKeys(array, keys, 0, 2, true, &accessorOnly);
    EXPECT_TRUE(accessorOnly.empty());
    EXPECT_EQ(helper.RegisteredCount(), before);

    std::vector<std::unique_ptr<ToolingPropertyDescriptor>> all;
    helper.CollectPropertiesFromKeys(array, keys, 0, 2, false, &all);
    EXPECT_EQ(PropertyNames(all), (std::vector<std::string>{"0", "1"}));
    EXPECT_EQ(helper.RegisteredCount(), before);

    if (channel != nullptr) {
        delete channel;
        channel = nullptr;
    }
}

}  // namespace panda::test
