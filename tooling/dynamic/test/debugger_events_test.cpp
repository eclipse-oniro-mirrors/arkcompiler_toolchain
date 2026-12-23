/**
 * Copyright (c) 2021-2026 Huawei Device Co., Ltd.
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

#include "ecmascript/js_array.h"
#include "ecmascript/js_tagged_value_wrapper-inl.h"
#include "ecmascript/object_factory.h"
#include "ecmascript/tests/test_helper.h"
#include "tooling/dynamic/base/pt_events.h"
#include "tooling/dynamic/base/pt_types.h"
#include "dispatcher.h"

using namespace panda::ecmascript;
using namespace panda::ecmascript::tooling;
using ObjectType = RemoteObject::TypeName;
using ObjectSubType = RemoteObject::SubTypeName;
using ObjectClassName = RemoteObject::ClassName;

namespace panda::test {
class DebuggerEventsTest : public testing::Test {
public:
    static void SetUpTestCase()
    {
        GTEST_LOG_(INFO) << "SetUpTestCase";
        Logger::InitializeStdLogging(Logger::Level::FATAL, LoggerComponentMaskAll);
    }

    static void TearDownTestCase()
    {
        Logger::InitializeStdLogging(Logger::Level::ERROR, LoggerComponentMaskAll);
        GTEST_LOG_(INFO) << "TearDownCase";
    }

    void SetUp() override
    {
        TestHelper::CreateEcmaVMWithScope(ecmaVm, thread, scope);
        // Main logic is JSON parser, so not need trigger GC to decrease execute time
        ecmaVm->SetEnableForceGC(false);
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

HWTEST_F_L0(DebuggerEventsTest, SnapshotExtraInfoPreservesPayload)
{
    AddHeapSnapshotExtraInfo event;
    event.SetExtraInfo("snapshot-1");
    EXPECT_EQ(event.GetExtraInfo(), "snapshot-1");
    EXPECT_EQ(event.GetName(), "HeapProfiler.addHeapSnapshotExtraInfo");
    auto json = event.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
    std::string payload;
    ASSERT_EQ(params->GetString("extraInfo", &payload), Result::SUCCESS);
    EXPECT_EQ(payload, event.GetExtraInfo());
}

HWTEST_F_L0(DebuggerEventsTest, BreakpointResolvedToJsonTest)
{
    BreakpointResolved breakpointResolved;

    auto location = std::make_unique<Location>();
    location->SetScriptId(2).SetLine(99);
    breakpointResolved.SetBreakpointId("00").SetLocation(std::move(location));
    EXPECT_EQ(breakpointResolved.GetBreakpointId(), "00");
    ASSERT_NE(breakpointResolved.GetLocation(), nullptr);
    EXPECT_EQ(breakpointResolved.GetLocation()->GetLine(), 99);

    std::unique_ptr<PtJson> json;
    ASSERT_EQ(breakpointResolved.ToJson()->GetObject("params", &json), Result::SUCCESS);
    std::string breakpointId;
    ASSERT_EQ(json->GetString("breakpointId", &breakpointId), Result::SUCCESS);
    EXPECT_EQ(breakpointId, "00");

    std::unique_ptr<PtJson> locationJson;
    ASSERT_EQ(json->GetObject("location", &locationJson), Result::SUCCESS);
    std::string scriptId;
    ASSERT_EQ(locationJson->GetString("scriptId", &scriptId), Result::SUCCESS);
    EXPECT_EQ(scriptId, "2");
    int32_t lineNumber;
    ASSERT_EQ(locationJson->GetInt("lineNumber", &lineNumber), Result::SUCCESS);
    EXPECT_EQ(lineNumber, 99);
}

HWTEST_F_L0(DebuggerEventsTest, PausedToJsonTest)
{
    Paused paused;
    auto callFrames_ = std::vector<std::unique_ptr<CallFrame>>();
    std::unique_ptr<CallFrame> callFrame = std::make_unique<CallFrame>();
    std::unique_ptr<Location> location = std::make_unique<Location>();
    location->SetScriptId(13).SetLine(16);

    std::unique_ptr<RemoteObject> res = std::make_unique<RemoteObject>();
    res->SetType("idle2");
    callFrame->SetCallFrameId(55);
    callFrame->SetLocation(std::move(location));
    callFrame->SetThis(std::move(res));
    callFrames_.emplace_back(std::move(callFrame));

    paused.SetCallFrames(std::move(callFrames_))
        .SetReason(PauseReason::EXCEPTION);
    
    std::unique_ptr<PtJson> json = paused.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::string reason;
    ASSERT_EQ(params->GetString("reason", &reason), Result::SUCCESS);
    EXPECT_EQ("exception", reason);
    std::unique_ptr<PtJson> callFrames;
    ASSERT_EQ(params->GetArray("callFrames", &callFrames), Result::SUCCESS);
    ASSERT_NE(callFrames, nullptr);
    EXPECT_EQ(callFrames->GetSize(), 1);

    Paused paused1;
    std::unique_ptr<RemoteObject> obj = std::make_unique<RemoteObject>();
    paused1.SetData(std::move(obj)).SetReason(PauseReason::AMBIGUOUS).SetReason(PauseReason::ASSERT)
        .SetReason(PauseReason::DEBUGCOMMAND).SetReason(PauseReason::DOM).SetReason(PauseReason::EVENTLISTENER)
        .SetReason(PauseReason::OOM).SetReason(PauseReason::OTHER).SetReason(PauseReason::PROMISEREJECTION)
        .SetReason(PauseReason::XHR).SetReason(PauseReason::BREAK_ON_START);
    std::unique_ptr<PtJson> json1 = paused1.ToJson();
    ASSERT_EQ(json1->GetObject("params", &params), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, NativeCallingToJsonTest)
{
    NativeCalling nativeCalling;
    nativeCalling.SetNativeAddress(nullptr);
    EXPECT_EQ(nativeCalling.GetNativeAddress(), nullptr);
    nativeCalling.SetIntoStatus(false);
    EXPECT_FALSE(nativeCalling.GetIntoStatus());
    std::unique_ptr<PtJson> json = nativeCalling.ToJson();

    std::string method;
    ASSERT_EQ(json->GetString("method", &method), Result::SUCCESS);
    EXPECT_EQ(nativeCalling.GetName(), method);
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    int64_t nativeAddress;
    ASSERT_EQ(params->GetInt64("nativeAddress", &nativeAddress), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, ResumedToJsonTest)
{
    Resumed resumed;
    std::unique_ptr<PtJson> json = resumed.ToJson();

    std::string method;
    ASSERT_EQ(json->GetString("method", &method), Result::SUCCESS);
    EXPECT_EQ(resumed.GetName(), method);
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
}

template <class ScriptEvent>
static void SetAndCheckScriptFields(ScriptEvent &event, ScriptId id)
{
    constexpr int startColumn = 4;
    constexpr int endLine = 10;
    constexpr int endColumn = 10;
    constexpr int executionContextId = 2;
    constexpr int length = 34;
    constexpr int codeOffset = 432;
    event.SetScriptId(id)
        .SetUrl("use/test.js")
        .SetStartLine(0)
        .SetStartColumn(startColumn)
        .SetEndLine(endLine)
        .SetEndColumn(endColumn)
        .SetExecutionContextId(executionContextId)
        .SetHash("hash0001")
        .SetSourceMapURL("usr/")
        .SetHasSourceURL(true)
        .SetIsModule(true)
        .SetLength(length)
        .SetCodeOffset(codeOffset)
        .SetScriptLanguage("JavaScript")
        .SetEmbedderName("hh");
    EXPECT_EQ(event.GetScriptId(), id);
    EXPECT_EQ(event.GetUrl(), "use/test.js");
    EXPECT_EQ(event.GetStartLine(), 0);
    EXPECT_EQ(event.GetStartColumn(), startColumn);
    EXPECT_EQ(event.GetEndLine(), endLine);
    EXPECT_EQ(event.GetEndColumn(), endColumn);
    EXPECT_EQ(event.GetExecutionContextId(), executionContextId);
    EXPECT_EQ(event.GetHash(), "hash0001");
    ASSERT_TRUE(event.HasSourceMapUrl());
    EXPECT_EQ(event.GetSourceMapURL(), "usr/");
    EXPECT_TRUE(event.HasHasSourceURL());
    EXPECT_TRUE(event.GetHasSourceURL());
    EXPECT_TRUE(event.HasIsModule());
    EXPECT_TRUE(event.GetIsModule());
    EXPECT_TRUE(event.HasLength());
    EXPECT_EQ(event.GetLength(), length);
    EXPECT_TRUE(event.HasCodeOffset());
    EXPECT_EQ(event.GetCodeOffset(), codeOffset);
    ASSERT_TRUE(event.HasScriptLanguage());
    EXPECT_EQ(event.GetScriptLanguage(), "JavaScript");
    ASSERT_TRUE(event.HasEmbedderName());
    EXPECT_EQ(event.GetEmbedderName(), "hh");
    EXPECT_FALSE(event.HasExecutionContextAuxData());
    EXPECT_TRUE(event.GetExecutionContextAuxData().IsEmpty());
}

HWTEST_F_L0(DebuggerEventsTest, PausedOptionalFields)
{
    Paused paused;
    EXPECT_EQ(*paused.GetAsyncStack(), nullptr);
    paused.SetReason(PauseReason::EXCEPTION);
    EXPECT_EQ(paused.GetReason(), "exception");
    EXPECT_FALSE(paused.HasData());
    EXPECT_EQ(paused.GetData(), nullptr);
    EXPECT_FALSE(paused.HasHitBreakpoints());
    EXPECT_TRUE(paused.GetHitBreakpoints().empty());
    auto data = std::make_unique<RemoteObject>();
    auto *identity = data.get();
    paused.SetData(std::move(data)).SetAsyncCallChainDepth(3).SetHitBreakpoints({"bp1", "bp2"});
    EXPECT_TRUE(paused.HasData());
    EXPECT_EQ(paused.GetData(), identity);
    EXPECT_TRUE(paused.HasHitBreakpoints());
    EXPECT_EQ(paused.GetHitBreakpoints(), (std::vector<BreakpointId> {"bp1", "bp2"}));
    EXPECT_EQ(paused.GetAsyncCallChainDepth(), 3);
}

HWTEST_F_L0(DebuggerEventsTest, ScriptFailedToParseToJsonTest)
{
    ScriptFailedToParse parsed;
    SetAndCheckScriptFields(parsed, 100);
    
    std::unique_ptr<PtJson> json = parsed.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("scriptId", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("100", tmpStr);

    ASSERT_EQ(params->GetString("url", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("use/test.js", tmpStr);

    int tmpInt;
    ASSERT_EQ(params->GetInt("startLine", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 0);

    ASSERT_EQ(params->GetInt("startColumn", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 4);

    ASSERT_EQ(params->GetInt("endLine", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);

    ASSERT_EQ(params->GetInt("endColumn", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);

    ASSERT_EQ(params->GetInt("executionContextId", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 2);

    ASSERT_EQ(params->GetString("hash", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("hash0001", tmpStr);

    ASSERT_EQ(params->GetString("sourceMapURL", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("usr/", tmpStr);

    bool tmpBool;
    ASSERT_EQ(params->GetBool("hasSourceURL", &tmpBool), Result::SUCCESS);
    ASSERT_TRUE(tmpBool);

    ASSERT_EQ(params->GetBool("isModule", &tmpBool), Result::SUCCESS);
    ASSERT_TRUE(tmpBool);

    ASSERT_EQ(params->GetInt("length", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 34);

    ASSERT_EQ(params->GetInt("codeOffset", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 432);

    ASSERT_EQ(params->GetString("scriptLanguage", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("JavaScript", tmpStr);

    ASSERT_EQ(params->GetString("embedderName", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("hh", tmpStr);

    ScriptFailedToParse parsed1;
    json = parsed1.ToJson();
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, ScriptParsedToJsonTest)
{
    ScriptParsed parsed;
    parsed.SetIsLiveEdit(true);
    SetAndCheckScriptFields(parsed, 10);
    EXPECT_TRUE(parsed.HasIsLiveEdit());
    EXPECT_TRUE(parsed.GetIsLiveEdit());
    
    std::unique_ptr<PtJson> json = parsed.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("scriptId", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("10", tmpStr);

    ASSERT_EQ(params->GetString("url", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("use/test.js", tmpStr);

    int tmpInt;
    ASSERT_EQ(params->GetInt("startLine", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 0);

    ASSERT_EQ(params->GetInt("startColumn", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 4);

    ASSERT_EQ(params->GetInt("endLine", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);

    ASSERT_EQ(params->GetInt("endColumn", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);

    ASSERT_EQ(params->GetInt("executionContextId", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 2);

    ASSERT_EQ(params->GetString("hash", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("hash0001", tmpStr);

    bool tmpBool;
    ASSERT_EQ(params->GetBool("isLiveEdit", &tmpBool), Result::SUCCESS);
    ASSERT_TRUE(tmpBool);

    ASSERT_EQ(params->GetString("sourceMapURL", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("usr/", tmpStr);

    ASSERT_EQ(params->GetBool("hasSourceURL", &tmpBool), Result::SUCCESS);
    ASSERT_TRUE(tmpBool);

    ASSERT_EQ(params->GetBool("isModule", &tmpBool), Result::SUCCESS);
    ASSERT_TRUE(tmpBool);

    ASSERT_EQ(params->GetInt("length", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 34);

    ASSERT_EQ(params->GetInt("codeOffset", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 432);

    ASSERT_EQ(params->GetString("scriptLanguage", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("JavaScript", tmpStr);

    ASSERT_EQ(params->GetString("embedderName", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("hh", tmpStr);
}

HWTEST_F_L0(DebuggerEventsTest, ConsoleProfileFinishedToJsonTest)
{
    ConsoleProfileFinished consoleProfileFinished;

    auto location = std::make_unique<Location>();
    location->SetScriptId(13).SetLine(20);
    std::vector<std::unique_ptr<ProfileNode>> v;
    auto profile = std::make_unique<Profile>();
    profile->SetNodes(std::move(v))
        .SetStartTime(0)
        .SetEndTime(15)
        .SetSamples(std::vector<int32_t>{})
        .SetTimeDeltas(std::vector<int32_t>{});
    consoleProfileFinished.SetId("11").SetLocation(std::move(location)).SetProfile(std::move(profile)).SetTitle("001");
    EXPECT_EQ(consoleProfileFinished.GetId(), "11");
    EXPECT_NE(consoleProfileFinished.GetLocation(), nullptr);
    EXPECT_NE(consoleProfileFinished.GetProfile(), nullptr);
    ASSERT_TRUE(consoleProfileFinished.HasTitle());
    EXPECT_EQ(consoleProfileFinished.GetTitle(), "001");

    std::unique_ptr<PtJson> json = consoleProfileFinished.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("id", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("11", tmpStr);

    std::unique_ptr<PtJson> tmpJson;
    ASSERT_EQ(params->GetObject("location", &tmpJson), Result::SUCCESS);
    ASSERT_EQ(params->GetObject("profile", &tmpJson), Result::SUCCESS);

    ASSERT_EQ(params->GetString("title", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("001", tmpStr);

    ConsoleProfileFinished consoleProfileFinished1;
    auto location1 = std::make_unique<Location>();
    auto profile1 = std::make_unique<Profile>();
    consoleProfileFinished1.SetLocation(std::move(location1)).SetProfile(std::move(profile1));
    json = consoleProfileFinished1.ToJson();
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, ConsoleProfileStartedToJsonTest)
{
    ConsoleProfileStarted consoleProfileStarted;

    auto location = std::make_unique<Location>();
    location->SetScriptId(17).SetLine(30);
    consoleProfileStarted.SetId("12").SetLocation(std::move(location)).SetTitle("002");
    EXPECT_EQ(consoleProfileStarted.GetId(), "12");
    EXPECT_NE(consoleProfileStarted.GetLocation(), nullptr);
    ASSERT_TRUE(consoleProfileStarted.HasTitle());
    EXPECT_EQ(consoleProfileStarted.GetTitle(), "002");

    std::unique_ptr<PtJson> json = consoleProfileStarted.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("id", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("12", tmpStr);

    std::unique_ptr<PtJson> tmpJson = consoleProfileStarted.GetLocation()->ToJson();
    ASSERT_EQ(tmpJson->GetString("scriptId", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("17", tmpStr);
    int tmpInt;
    ASSERT_EQ(tmpJson->GetInt("lineNumber", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 30);

    ASSERT_EQ(params->GetString("title", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("002", tmpStr);

    ConsoleProfileStarted consoleProfileStarted1;
    auto location1 = std::make_unique<Location>();
    consoleProfileStarted1.SetLocation(std::move(location1));
    json = consoleProfileStarted1.ToJson();
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, PreciseCoverageDeltaUpdateToJsonTest)
{
    PreciseCoverageDeltaUpdate preciseCoverageDeltaUpdate;

    std::vector<std::unique_ptr<ScriptCoverage>> v;
    preciseCoverageDeltaUpdate.SetOccasion("percise")
        .SetResult(std::move(v))
        .SetTimestamp(77);

    EXPECT_EQ(preciseCoverageDeltaUpdate.GetOccasion(), "percise");
    EXPECT_EQ(preciseCoverageDeltaUpdate.GetTimestamp(), 77);
    EXPECT_TRUE(preciseCoverageDeltaUpdate.GetResult()->empty());
    std::unique_ptr<PtJson> json = preciseCoverageDeltaUpdate.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    int64_t tmpInt;
    ASSERT_EQ(params->GetInt64("timestamp", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 77);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("occasion", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("percise", tmpStr);

    std::unique_ptr<PtJson> tmpArray;
    ASSERT_EQ(params->GetArray("result", &tmpArray), Result::SUCCESS);

    PreciseCoverageDeltaUpdate preciseCoverageDeltaUpdate1;
    std::unique_ptr<ScriptCoverage> scriptCoverage;
    std::string msg = std::string() + R"({"id":0,"method":"Debugger.Test","params":{
          "scriptId":"1001",
          "url":"url17",
          "functions":[{"functionName":"Create0",
          "ranges":[{"startOffset":0, "endOffset":13, "count":13}],
          "isBlockCoverage":true}]}})";
    scriptCoverage = ScriptCoverage::Create(DispatchRequest(msg).GetParams());
    v.push_back(std::move(scriptCoverage));
    preciseCoverageDeltaUpdate1.SetResult(std::move(v));
    json = preciseCoverageDeltaUpdate1.ToJson();
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
    ASSERT_EQ(params->GetArray("result", &tmpArray), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, HeapStatsUpdateToJsonTest)
{
    HeapStatsUpdate heapStatsUpdate;
    heapStatsUpdate.SetStatsUpdate(std::vector<int32_t> {});

    std::unique_ptr<PtJson> json = heapStatsUpdate.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::unique_ptr<PtJson> tmpArray;
    ASSERT_EQ(params->GetArray("statsUpdate", &tmpArray), Result::SUCCESS);

    HeapStatsUpdate heapStatsUpdate1;
    heapStatsUpdate1.SetStatsUpdate(std::vector<int32_t> {1, 12, 20});
    EXPECT_EQ(*heapStatsUpdate1.GetStatsUpdate(), (std::vector<int32_t> {1, 12, 20}));
    json = heapStatsUpdate1.ToJson();
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, LastSeenObjectIdToJsonTest)
{
    LastSeenObjectId lastSeenObjectId;
    lastSeenObjectId.SetLastSeenObjectId(10).SetTimestamp(77);
    EXPECT_EQ(lastSeenObjectId.GetLastSeenObjectId(), 10);
    EXPECT_DOUBLE_EQ(lastSeenObjectId.GetTimestamp(), 77);

    std::unique_ptr<PtJson> json = lastSeenObjectId.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    int64_t tmpInt64;
    ASSERT_EQ(params->GetInt64("timestamp", &tmpInt64), Result::SUCCESS);
    EXPECT_EQ(tmpInt64, 77);

    int tmpInt;
    ASSERT_EQ(params->GetInt("lastSeenObjectId", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);
}

HWTEST_F_L0(DebuggerEventsTest, ReportHeapSnapshotProgressToJsonTest)
{
    ReportHeapSnapshotProgress reportHeapSnapshotProgress;
    reportHeapSnapshotProgress.SetDone(10).SetTotal(100);
    EXPECT_EQ(reportHeapSnapshotProgress.GetDone(), 10);
    EXPECT_EQ(reportHeapSnapshotProgress.GetTotal(), 100);
    EXPECT_FALSE(reportHeapSnapshotProgress.GetFinished());

    std::unique_ptr<PtJson> json = reportHeapSnapshotProgress.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    int tmpInt;
    ASSERT_EQ(params->GetInt("done", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 10);

    ASSERT_EQ(params->GetInt("total", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 100);
}

HWTEST_F_L0(DebuggerEventsTest, BufferUsageToJsonTest)
{
    BufferUsage bufferUsage;
    bufferUsage.SetPercentFull(17).SetEventCount(15).SetValue(12);
    ASSERT_TRUE(bufferUsage.HasPercentFull());
    EXPECT_DOUBLE_EQ(bufferUsage.GetPercentFull(), 17);
    ASSERT_TRUE(bufferUsage.HasEventCount());
    EXPECT_EQ(bufferUsage.GetEventCount(), 15);
    ASSERT_TRUE(bufferUsage.HasValue());
    EXPECT_DOUBLE_EQ(bufferUsage.GetValue(), 12);

    std::unique_ptr<PtJson> json = bufferUsage.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    int tmpInt;
    ASSERT_EQ(params->GetInt("percentFull", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 17);

    ASSERT_EQ(params->GetInt("eventCount", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 15);

    ASSERT_EQ(params->GetInt("value", &tmpInt), Result::SUCCESS);
    EXPECT_EQ(tmpInt, 12);
}

HWTEST_F_L0(DebuggerEventsTest, DataCollectedToJsonTest)
{
    std::unique_ptr<std::vector<TraceEvent>> traceEvents = std::make_unique<std::vector<TraceEvent>>();
    int64_t ts = 604898475815;
    TraceEvent event("timeline", "UpdateCounters", "I", getpid(), 1415);
    event.SetTs(ts);
    event.SetTts(ts);
    event.SetS("t");
    std::string args = "{\"data\":{\"jsHeapSizeUsed\":" + std::to_string(1024) + "}}";
    event.SetArgs(args);
    traceEvents->emplace_back(event);

    DataCollected dataCollected;
    dataCollected.SetTraceEvents(std::move(traceEvents));

    std::unique_ptr<PtJson> json = dataCollected.ToJson();
    std::string method;
    ASSERT_EQ(json->GetString("method", &method), Result::SUCCESS);
    EXPECT_EQ(dataCollected.GetName(), method);

    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    std::unique_ptr<PtJson> tmpArray;
    ASSERT_EQ(params->GetArray("value", &tmpArray), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, TracingCompleteToJsonTest)
{
    TracingComplete tracingComplete;
    auto traceFormat = std::make_unique<StreamFormat>();
    auto streamCompression = std::make_unique<StreamCompression>();
    tracingComplete.SetDataLossOccurred(true)
                    .SetTraceFormat(std::move(traceFormat))
                    .SetStreamCompression(std::move(streamCompression));
    EXPECT_TRUE(tracingComplete.GetDataLossOccurred());
    ASSERT_TRUE(tracingComplete.HasTraceFormat());
    EXPECT_NE(tracingComplete.GetTraceFormat(), nullptr);
    ASSERT_TRUE(tracingComplete.HasStreamCompression());
    EXPECT_NE(tracingComplete.GetStreamCompression(), nullptr);

    std::unique_ptr<PtJson> json = tracingComplete.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);

    bool tmpBool;
    ASSERT_EQ(params->GetBool("dataLossOccurred", &tmpBool), Result::SUCCESS);

    std::string tmpStr;
    ASSERT_EQ(params->GetString("traceFormat", &tmpStr), Result::SUCCESS);
    ASSERT_EQ(params->GetString("streamCompression", &tmpStr), Result::SUCCESS);
}

HWTEST_F_L0(DebuggerEventsTest, MixedStackToJsonTest)
{
    MixedStack mixedStack;
    auto callFrames_ = std::vector<std::unique_ptr<CallFrame>>();
    std::unique_ptr<CallFrame> callFrame = std::make_unique<CallFrame>();
    std::unique_ptr<Location> location = std::make_unique<Location>();
    location->SetScriptId(13).SetLine(16);

    std::unique_ptr<RemoteObject> res = std::make_unique<RemoteObject>();
    res->SetType("idle2");

    callFrame->SetCallFrameId(55);
    callFrame->SetLocation(std::move(location));
    callFrame->SetThis(std::move(res));
    callFrames_.emplace_back(std::move(callFrame));
    mixedStack.SetCallFrames(std::move(callFrames_));

    std::vector<void *> p;
    int a = 5;
    void * ptr = &a;
    p.emplace_back(std::move(ptr));
    mixedStack.SetNativePointers(std::move(p));
    ASSERT_EQ(mixedStack.GetNativePointers()->size(), 1U);
    EXPECT_EQ(mixedStack.GetNativePointers()->front(), &a);
    EXPECT_EQ(mixedStack.GetCallFrames()->size(), 1U);
    std::unique_ptr<PtJson> json = mixedStack.ToJson();
    
    std::string method;
    ASSERT_EQ(json->GetString("method", &method), Result::SUCCESS);
    EXPECT_EQ(mixedStack.GetName(), method);
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
    std::unique_ptr<PtJson> callFrames;
    ASSERT_EQ(params->GetArray("callFrames", &callFrames), Result::SUCCESS);
    ASSERT_NE(callFrames, nullptr);
    EXPECT_EQ(callFrames->GetSize(), 1);
    std::unique_ptr<PtJson> nativePointer;
    ASSERT_EQ(params->GetArray("nativePointer", &nativePointer), Result::SUCCESS);
    ASSERT_NE(nativePointer, nullptr);
    EXPECT_EQ(nativePointer->GetSize(), 1);
}

HWTEST_F_L0(DebuggerEventsTest, AddHeapSnapshotChunkToJsonTest)
{
    AddHeapSnapshotChunk addHeapSnapshotChunk;
    addHeapSnapshotChunk.SetChunk("Chunk0001");
    EXPECT_EQ(addHeapSnapshotChunk.GetChunk(), "Chunk0001");

    std::unique_ptr<PtJson> json = addHeapSnapshotChunk.ToJson();
    std::unique_ptr<PtJson> params;
    ASSERT_EQ(json->GetObject("params", &params), Result::SUCCESS);
    std::string method;
    ASSERT_EQ(json->GetString("method", &method), Result::SUCCESS);
    EXPECT_EQ(addHeapSnapshotChunk.GetName(), method);
    std::string tmpStr;
    ASSERT_EQ(params->GetString("Chunk", &tmpStr), Result::SUCCESS);
    EXPECT_EQ("Chunk0001", tmpStr);
}
}  // namespace panda::test