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

#include "agent/debugger_impl.h"
#include "agent/runtime_impl.h"
#include "agent/tracing_impl.h"
#include "backend/debugger_executor.h"
#include "backend/js_pt_hooks.h"
#include "base/pt_events.h"
#include "debugger_service.h"
#include "ecmascript/debugger/js_debugger_manager.h"
#include "ecmascript/tests/test_helper.h"
#include "hybrid/dynamic_frame_provider.h"
#include "protocol_handler.h"

namespace panda::test {
using namespace panda::ecmascript;
using namespace panda::ecmascript::tooling;

class ProtocolBranchesTest : public testing::Test {
protected:
    void SetUp() override
    {
        TestHelper::CreateEcmaVMWithScope(vm_, thread_, scope_);
    }

    void TearDown() override
    {
        UninitializeDebugger(vm_);
        TestHelper::DestroyEcmaVMWithScope(vm_, scope_);
    }

    std::string Dispatch(const std::string &method, const std::string &params)
    {
        std::string request = R"({"id":17,"method":")" + method + R"(","params":)" + params + "}";
        auto result = OperateDebugMessage(vm_, request.c_str());
        std::unique_ptr<char[]> response(result.response);
        if (!response) {
            ADD_FAILURE() << "Missing synchronous response for " << method;
            return {};
        }
        return std::string(response.get(), result.size);
    }

    EcmaVM *vm_ {nullptr};
    JSThread *thread_ {nullptr};
    EcmaHandleScope *scope_ {nullptr};
};

HWTEST_F_L0(ProtocolBranchesTest, DebuggerRejectsMistypedOptionsBeforeChangingState)
{
    InitializeDebugger(vm_, [](auto, const auto &) { ADD_FAILURE(); }, true);
    const std::pair<const char *, const char *> requests[] = {
        {"enable", R"({"maxScriptsCacheSize":"large"})"},
        {"removeBreakpointsByUrl", R"({"url":false})"},
        {"resume", R"({"terminateOnResume":0})"},
        {"setAsyncCallStackDepth", R"({"maxDepth":"two"})"},
        {"setBreakpointByUrl", R"({"lineNumber":false})"},
        {"stepInto", R"({"breakOnAsyncCall":1})"},
        {"smartStepInto", R"({"lineNumber":"one"})"},
        {"stepOver", R"({"skipList":false})"},
        {"setMixedDebugEnabled", R"({"enabled":"false"})"},
        {"replyNativeCalling", R"({"userCode":1})"},
        {"getPossibleAndSetBreakpointByUrl", R"({"locations":{}})"},
        {"dropFrame", R"({"droppedDepth":false})"},
        {"setNativeRange", R"({"nativeRange":false})"},
        {"resetSingleStepper", R"({"resetSingleStepper":1})"},
        {"callFunctionOn", R"({"callFrameId":"0","functionDeclaration":false})"},
        {"saveAllPossibleBreakpoints", R"({"locations":[]})"},
        {"setSymbolicBreakpoints", R"({"symbolicBreakpoints":false})"},
        {"removeSymbolicBreakpoints", R"({"symbolicBreakpoints":false})"},
    };
    for (const auto &[method, params] : requests) {
        SCOPED_TRACE(method);
        auto reply = Dispatch(std::string("Debugger.") + method, params);
        EXPECT_NE(reply.find(R"("id":17)"), std::string::npos);
        EXPECT_NE(reply.find("wrong params"), std::string::npos) << reply;
    }
    EXPECT_EQ(Dispatch("Debugger.setBreakpointsActive", R"({"active":true})"), R"({"id":17,"result":{}})");
}

HWTEST_F_L0(ProtocolBranchesTest, PendingBreakpointsRequireLaunchAccelerationAndCanBeRemoved)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime);
    auto json = PtJson::Parse(R"({"locations":{"pending.js":[{"lineNumber":1,"columnNumber":0}]}})");
    auto pending = SaveAllPossibleBreakpointsParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(pending, nullptr);
    EXPECT_FALSE(debugger.SaveAllPossibleBreakpoints(*pending).IsOk());

    UniqueDebuggerId id {};
    ASSERT_TRUE(debugger.Enable(EnableParams {}, &id).IsOk());
    EXPECT_EQ(debugger.SaveAllPossibleBreakpoints(*pending).GetMessage(),
              "SaveAllPossibleBreakpoints: protocol is not enabled");
    json = PtJson::Parse(R"({"options":["enableLaunchAccelerate","unknown"]})");
    auto enable = EnableParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(enable, nullptr);
    ASSERT_TRUE(debugger.Enable(*enable, &id).IsOk());
    EXPECT_FALSE(debugger.SaveAllPossibleBreakpoints(SaveAllPossibleBreakpointsParams {}).IsOk());
    ASSERT_TRUE(debugger.SaveAllPossibleBreakpoints(*pending).IsOk());
    EXPECT_TRUE(debugger.SaveAllPossibleBreakpoints(*pending).IsOk());
    json = PtJson::Parse(R"({"url":"pending.js"})");
    auto remove = RemoveBreakpointsByUrlParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(remove, nullptr);
    EXPECT_TRUE(debugger.RemoveBreakpointsByUrl(*remove).IsOk());
    EXPECT_FALSE(debugger.RemoveBreakpointsByUrl(*remove).IsOk());
    EXPECT_TRUE(debugger.Disable().IsOk());
}

HWTEST_F_L0(ProtocolBranchesTest, SymbolicBreakpointsRequireEnabledAgentAndNames)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime);
    auto json = PtJson::Parse(R"({"symbolicBreakpoints":[{"functionName":"one"},{"functionName":"two"}]})");
    auto add = SetSymbolicBreakpointsParams::Create(*json);
    auto remove = RemoveSymbolicBreakpointsParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(add, nullptr);
    ASSERT_NE(remove, nullptr);
    EXPECT_FALSE(debugger.SetSymbolicBreakpoints(*add).IsOk());
    EXPECT_FALSE(debugger.RemoveSymbolicBreakpoints(*remove).IsOk());
    UniqueDebuggerId id {};
    ASSERT_TRUE(debugger.Enable(EnableParams {}, &id).IsOk());
    EXPECT_FALSE(debugger.SetSymbolicBreakpoints(SetSymbolicBreakpointsParams {}).IsOk());
    EXPECT_FALSE(debugger.RemoveSymbolicBreakpoints(RemoveSymbolicBreakpointsParams {}).IsOk());
    EXPECT_TRUE(debugger.SetSymbolicBreakpoints(*add).IsOk());
    EXPECT_TRUE(debugger.RemoveSymbolicBreakpoints(*remove).IsOk());
    EXPECT_TRUE(debugger.Disable().IsOk());
}

HWTEST_F_L0(ProtocolBranchesTest, PausedCommandsRespectDepthAndResumeState)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime, true);
    debugger.SetDebuggerState(DebuggerState::ENABLED);
    EXPECT_FALSE(debugger.Resume(ResumeParams {}).IsOk());
    EXPECT_FALSE(debugger.StepInto(StepIntoParams {}).IsOk());
    EXPECT_FALSE(debugger.StepOut().IsOk());
    EXPECT_FALSE(debugger.StepOver(StepOverParams {}).IsOk());
    EXPECT_FALSE(debugger.SmartStepInto(SmartStepIntoParams {}).IsOk());
    EXPECT_FALSE(debugger.DropFrame(DropFrameParams {}).IsOk());
    debugger.SetDebuggerState(DebuggerState::PAUSED);
    EXPECT_FALSE(debugger.Pause().IsOk());
    auto json = PtJson::Parse(R"({"droppedDepth":0})");
    auto zero = DropFrameParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(zero, nullptr);
    EXPECT_TRUE(debugger.DropFrame(*zero).IsOk());
    json = PtJson::Parse(R"({"droppedDepth":2})");
    auto several = DropFrameParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(several, nullptr);
    EXPECT_EQ(debugger.DropFrame(*several).GetMessage(), "Not yet support dropping multiple frames");
    EXPECT_TRUE(debugger.Resume(ResumeParams {}).IsOk());
    EXPECT_FALSE(debugger.Resume(ResumeParams {}).IsOk());
    EXPECT_TRUE(debugger.Pause().IsOk());
}

HWTEST_F_L0(ProtocolBranchesTest, NativeRangesIncludeBothBoundariesButExcludeGaps)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime);
    constexpr bool expected[] = {false, true, true, false, true, true, false};
    uint8_t code[std::size(expected)] {};
    auto address = [&code](size_t offset) { return std::to_string(reinterpret_cast<uintptr_t>(&code[offset])); };
    auto json = PtJson::Parse(R"({"nativeRange":[{"start":)" + address(1) + R"(,"end":)" + address(2) +
                              R"(},{"start":)" + address(4) + R"(,"end":)" + address(5) + "}]}");
    auto range = SetNativeRangeParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(range, nullptr);
    ASSERT_TRUE(debugger.SetNativeRange(*range).IsOk());
    JSPtHooks hooks(&debugger);
    hooks.NativeReturn(&code[1]);
    EXPECT_FALSE(debugger.NotifyNativeOut());
    json = PtJson::Parse(R"({"enabled":true,"mixedStackEnabled":true})");
    auto mixed = SetMixedDebugParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(mixed, nullptr);
    ASSERT_TRUE(debugger.SetMixedDebugEnabled(*mixed).IsOk());
    for (size_t i = 0; i < std::size(expected); ++i) {
        EXPECT_EQ(debugger.IsUserCode(&code[i]), expected[i]) << i;
        hooks.NativeCalling(&code[i]);
        hooks.NativeReturn(&code[i]);
        EXPECT_EQ(debugger.NotifyNativeOut(), expected[i]) << i;
        EXPECT_FALSE(debugger.NotifyNativeOut());
    }
}

HWTEST_F_L0(ProtocolBranchesTest, CssRoutesDisableAndRejectsUnknownMethods)
{
    std::vector<std::string> replies;
    ProtocolHandler handler([&](const void *vm, const std::string &reply) {
        EXPECT_EQ(vm, vm_);
        replies.push_back(reply);
    }, vm_);
    handler.DispatchCommand(R"({"id":4,"method":"CSS.disable","params":{}})");
    handler.DispatchCommand(R"({"id":5,"method":"CSS.unknown","params":{}})");
    EXPECT_EQ(handler.GetDispatchStatus(), ProtocolHandler::DispatchStatus::UNKNOWN);
    handler.ProcessCommand();
    EXPECT_EQ(handler.GetDispatchStatus(), ProtocolHandler::DispatchStatus::DISPATCHED);
    ASSERT_EQ(replies.size(), 2U);
    EXPECT_EQ(replies[0], R"({"id":4,"result":{}})");
    EXPECT_EQ(replies[1], R"({"id":5,"result":{"code":1,"message":"Unknown method: unknown"}})");
}

TEST(ProtocolJsonTest, InvalidKeysAndDuplicatesPreserveOriginal)
{
    auto json = PtJson::CreateObject();
    ASSERT_TRUE(json->Add("key", true));
    auto nested = PtJson::CreateObject();
    for (const char *key : {static_cast<const char *>(nullptr), "key"}) {
        EXPECT_FALSE(json->Add(key, false));
        EXPECT_FALSE(json->Add(key, 3));
        EXPECT_FALSE(json->Add(key, "text"));
        EXPECT_FALSE(json->Add(key, nested));
    }
    EXPECT_EQ(json->Stringify(), R"({"key":true})");
    EXPECT_FALSE(json->Remove(nullptr));
    EXPECT_FALSE(json->Remove("missing"));
    EXPECT_TRUE(json->Remove("key"));
    EXPECT_FALSE(json->Remove("key"));
    EXPECT_EQ(json->Stringify(), "{}");
    nested->ReleaseRoot();
    json->ReleaseRoot();
    EXPECT_TRUE(json->GetKeysArray().empty());
    auto array = PtJson::Parse("[1,2]");
    EXPECT_TRUE(array->GetKeysArray().empty());
    array->ReleaseRoot();
}

HWTEST_F_L0(ProtocolBranchesTest, DuplicateInitializationAndShutdown)
{
    InitializeDebugger(vm_, [](auto, const auto &) {}, true);
    auto *handler = vm_->GetJsDebuggerManager()->GetDebuggerHandler();
    ASSERT_NE(handler, nullptr);
    ASSERT_TRUE(handler->IsHybrid());
    InitializeDebugger(vm_, [](auto, const auto &) {}, false);
    EXPECT_EQ(vm_->GetJsDebuggerManager()->GetDebuggerHandler(), handler);
    for (auto invalid : {"[]", "{}", R"({"id":0,"method":"Unknown.method"})", R"({"id":0,"method":"Bad."})"}) {
        auto result = OperateDebugMessage(vm_, invalid);
        EXPECT_EQ(result.size, 0U);
        EXPECT_EQ(result.response, nullptr);
        delete[] result.response;
    }
    UninitializeDebugger(vm_);
    EXPECT_EQ(GetDispatchStatus(vm_), ProtocolHandler::DispatchStatus::UNKNOWN);
    OnMessage(vm_, "{}");
    ProcessMessage(vm_);
    auto result = GetCallFrames(vm_);
    EXPECT_EQ(result.response, nullptr);
    delete[] result.response;
}

HWTEST_F_L0(ProtocolBranchesTest, SynchronousDispatchPreservesErrorsAndRequestId)
{
    InitializeDebugger(vm_, [](auto, const auto &) { ADD_FAILURE(); }, true);
    for (auto method : {"Debugger.getScriptSource", "Debugger.getPossibleBreakpoints", "Debugger.evaluateOnCallFrame",
                        "Debugger.continueToLocation", "Debugger.removeBreakpoint", "Debugger.setBreakpointsActive",
                        "Debugger.setPauseOnExceptions", "Debugger.setSkipAllPauses", "Runtime.getProperties"}) {
        SCOPED_TRACE(method);
        auto json = Dispatch(method, "{}");
        EXPECT_NE(json.find(R"("id":17)"), std::string::npos);
        EXPECT_NE(json.find("wrong params"), std::string::npos);
    }
    EXPECT_NE(Dispatch("Runtime.getProperties", R"({"objectId":"123","ownProperties":true})").find("Unknown object id"),
              std::string::npos);
    EXPECT_NE(Dispatch("Runtime.getProperties", R"({"objectId":"bad"})").find("wrong params"), std::string::npos);
    EXPECT_NE(Dispatch("Runtime.getHeapUsage", "{}").find("usedSize"), std::string::npos);
    EXPECT_NE(Dispatch("Runtime.unknown", "{}").find("unknown method"), std::string::npos);
    EXPECT_NE(Dispatch("Debugger.getScriptSource", R"({"scriptId":"123"})").find("unknown script id"),
              std::string::npos);
    EXPECT_EQ(Dispatch("Debugger.setSkipAllPauses", R"({"skip":true})"), R"({"id":17,"result":{}})");
    EXPECT_EQ(Dispatch("Debugger.setSkipAllPauses", R"({"skip":false})"), R"({"id":17,"result":{}})");
}

HWTEST_F_L0(ProtocolBranchesTest, EmptyDynamicFrameDoesNotProduceScopeInformation)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime, true);
    DynamicFrameProvider provider(&debugger);
    panda::tooling::hybrid_step::UnifiedFrameInfo result;
    result.hasInfo = true;
    EXPECT_FALSE(provider.ExtractFrameInfo(nullptr, result));
    EXPECT_FALSE(result.hasInfo);
}

HWTEST_F_L0(ProtocolBranchesTest, NativeOutFlagIsConsumedOnce)
{
    RuntimeImpl runtime(vm_, nullptr);
    DebuggerImpl debugger(vm_, nullptr, &runtime);
    JSPtHooks hooks(&debugger);
    auto json = PtJson::Parse(R"({"skip":true})");
    auto skip = SetSkipAllPausesParams::Create(*json);
    json->ReleaseRoot();
    ASSERT_NE(skip, nullptr);
    ASSERT_TRUE(debugger.SetSkipAllPauses(*skip).IsOk());
    hooks.DisableFirstTimeFlag();
    debugger.SetNativeOutPause(true);
    EXPECT_TRUE(hooks.NativeOut());
    EXPECT_FALSE(hooks.NativeOut());
    EXPECT_TRUE(hooks.GetAllRecordNames().empty());
    auto stack = std::make_shared<AsyncStack>();
    hooks.GenerateAsyncFrames(stack, true);
    EXPECT_TRUE(stack->GetFrames().empty());
    hooks.GenerateAsyncFrames(stack, false);
    EXPECT_TRUE(stack->GetFrames().empty());
}

HWTEST_F_L0(ProtocolBranchesTest, AccessorsIgnoreInvalidArgumentCountsAndNames)
{
    DebuggerExecutor::Initialize(vm_);
    auto global = JSNApi::GetGlobalObject(vm_);
    for (auto name : {"debuggerGetValue", "debuggerSetValue"}) {
        auto key = StringRef::NewFromUtf8(vm_, name);
        auto value = global->Get(vm_, key);
        ASSERT_TRUE(value->IsFunction(vm_));
        DebuggerExecutor::Initialize(vm_);
        EXPECT_TRUE(value->IsStrictEquals(vm_, global->Get(vm_, key)));
        auto fn = Local<FunctionRef>(value);
        Local<JSValueRef> args[] = {NumberRef::New(vm_, 1), JSValueRef::Undefined(vm_)};
        for (int count : {0, 1, 2}) {
            auto result = fn->Call(vm_, global, args, count);
            ASSERT_FALSE(result.IsEmpty());
            EXPECT_TRUE(result->IsUndefined());
        }
    }
}

HWTEST_F_L0(ProtocolBranchesTest, AsyncPauseDepthLimitsParentChain)
{
    auto parent = std::make_shared<AsyncStack>();
    parent->SetDescription("parent-task");
    auto current = std::make_shared<AsyncStack>();
    current->SetDescription("child-task");
    current->SetAsyncParent(parent);
    auto frame = std::make_shared<StackFrame>();
    std::string name = "callback";
    std::string url = "main.js";
    frame->SetFunctionName(name);
    frame->SetUrl(url);
    frame->SetScriptId(1);
    frame->SetLineNumber(4);
    frame->SetColumnNumber(2);
    current->SetFrames({frame});
    Paused paused;
    paused.SetAysncStack(current).SetHitBreakpoints({"bp1", "bp2"});
    for (int depth : {0, 1, 2}) {
        paused.SetAsyncCallChainDepth(depth);
        auto json = paused.ToJson();
        auto text = json->Stringify();
        json->ReleaseRoot();
        EXPECT_NE(text.find("bp2"), std::string::npos);
        EXPECT_EQ(text.find("callback") != std::string::npos, depth > 0);
        EXPECT_EQ(text.find("parent-task") != std::string::npos, depth > 1);
    }
}

HWTEST_F_L0(ProtocolBranchesTest, ScriptEventsPreserveExplicitFalseAndZero)
{
    auto check = [](auto &event) {
        event.SetScriptId(5).SetUrl("a.js").SetStartLine(0).SetStartColumn(0).SetEndLine(1).SetEndColumn(0);
        event.SetExecutionContextId(0).SetHash("hash");
        auto basic = event.ToJson();
        EXPECT_EQ(basic->Stringify().find("codeOffset"), std::string::npos);
        basic->ReleaseRoot();
        event.SetSourceMapURL("a.map").SetHasSourceURL(false).SetIsModule(false).SetLength(0);
        event.SetCodeOffset(0).SetScriptLanguage("JavaScript").SetEmbedderName("embedder");
        auto full = event.ToJson();
        auto text = full->Stringify();
        full->ReleaseRoot();
        for (auto field : {R"("codeOffset":0)", R"("isModule":false)", R"("hasSourceURL":false)",
                           R"("sourceMapURL":"a.map")", R"("length":0)", R"("embedderName":"embedder")"}) {
            EXPECT_NE(text.find(field), std::string::npos);
        }
    };
    ScriptParsed parsed;
    parsed.SetIsLiveEdit(false);
    check(parsed);
    ScriptFailedToParse failed;
    check(failed);
}

HWTEST_F_L0(ProtocolBranchesTest, TraceNotificationsPreserveOptionalTimingFields)
{
    std::vector<std::string> replies;
    ProtocolHandler channel([&replies](const void *, const std::string &msg) { replies.push_back(msg); }, vm_);
    TracingImpl::Frontend frontend(&channel);
    auto events = std::make_unique<std::vector<TraceEvent>>();
    TraceEvent event("test", "sample", "X", 1, 2);
    event.args_ = "{}";
    events->push_back(event);
    event.dur_ = 5;
    event.tdur_ = 4;
    event.tts_ = 3;
    event.s_ = "g";
    event.id_ = "event-7";
    events->push_back(event);
    frontend.BufferUsage(0.5, 2, 0.5);
    frontend.DataCollected(std::move(events));
    frontend.TracingComplete();
    ASSERT_EQ(replies.size(), 3U);
    EXPECT_NE(replies[0].find("Tracing.bufferUsage"), std::string::npos);
    EXPECT_NE(replies[1].find("event-7"), std::string::npos);
    EXPECT_NE(replies[1].find(R"("tdur":4)"), std::string::npos);
    EXPECT_NE(replies[2].find("Tracing.tracingComplete"), std::string::npos);
    TracingImpl::Frontend detached(nullptr);
    detached.BufferUsage(0.0, 0, 0.0);
    detached.DataCollected(nullptr);
    detached.TracingComplete();
    EXPECT_EQ(replies.size(), 3U);
}
}  // namespace panda::test
