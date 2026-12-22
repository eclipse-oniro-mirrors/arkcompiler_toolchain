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

#include "gtest/gtest.h"
#include "libarkbase/utils/json_builder.h"
#include "libarkbase/utils/json_parser.h"
#include "types/custom_url_breakpoint_response.h"
#include "types/debugger_call_function_on_request.h"
#include "types/debugger_evaluation_request.h"
#include "types/evaluation_result.h"
#include "types/property_preview.h"
#include "types/exception_details.h"
#include "types/location.h"
#include "types/property_descriptor.h"
#include "types/profile_result.h"
#include "types/scope.h"
#include "types/url_breakpoint_request.h"

namespace ark::tooling::inspector::test {
namespace {
std::string Serialize(const JsonSerializable &value)
{
    JsonObjectBuilder builder;
    value.Serialize(builder);
    return std::move(builder).Build();
}

TEST(ProtocolTypesTest, ProfileSkipsMissingThreadsAndPreservesSampleOrder)
{
    EXPECT_EQ(Serialize(Profile(nullptr)), "{}");
    auto profiles = std::make_unique<std::vector<std::unique_ptr<sampler::ProfileInfo>>>();
    profiles->emplace_back(nullptr);
    auto info = std::make_unique<sampler::ProfileInfo>();
    info->tid = 7;
    info->osTid = 12;
    info->nodeCount = 2;
    info->nodes[0].id = 1;
    info->nodes[0].children = {2};
    info->nodes[1].id = 2;
    info->nodes[1].codeEntry.functionName = "leaf";
    info->nodes[1].codeEntry.url = "test.ets";
    info->samples = {1, 2};
    info->timeDeltas = {4, 7};
    profiles->emplace_back(std::move(info));
    auto json = Serialize(Profile(std::move(profiles)));
    JsonObject result(json);
    auto *threads = result.GetValue<JsonObject::ArrayT>("profile");
    ASSERT_NE(threads, nullptr);
    EXPECT_EQ(threads->size(), 1U);
    for (auto field : {R"("tid":7)", R"("osTid":12)", R"("children":[2])", R"("functionName":"leaf")",
                       R"("url":"test.ets")", R"("samples":[1,2])", R"("timeDeltas":[4,7])"}) {
        EXPECT_NE(json.find(field), std::string::npos) << field;
    }
}

TEST(ProtocolTypesTest, FrameRequestsRequireValidIdAndSource)
{
    for (auto input : {R"({})", R"({"callFrameId":2})", R"({"callFrameId":"-1"})",
                       R"({"callFrameId":"x"})", R"({"callFrameId":"0","expression":1,"functionDeclaration":false})"}) {
        JsonObject params(input);
        EXPECT_FALSE(DebuggerEvaluationRequest::FromJson(params));
        EXPECT_FALSE(DebuggerCallFunctionOnRequest::FromJson(params));
    }
    for (bool flags : {false, true}) {
        JsonObjectBuilder builder;
        builder.AddProperty("callFrameId", "3").AddProperty("expression", "x + 1");
        builder.AddProperty("functionDeclaration", "function() { return 7; }");
        if (flags) {
            builder.AddProperty("silent", true).AddProperty("returnByValue", false);
            builder.AddProperty("generatePreview", true);
        }
        JsonObject params(std::move(builder).Build());
        auto eval = DebuggerEvaluationRequest::FromJson(params);
        auto call = DebuggerCallFunctionOnRequest::FromJson(params);
        ASSERT_TRUE(eval);
        ASSERT_TRUE(call);
        EXPECT_EQ(eval->GetCallFrameId(), 3U);
        EXPECT_EQ(call->GetCallFrameId(), 3U);
        EXPECT_EQ(eval->GetExpression(), "x + 1");
        EXPECT_EQ(call->GetFunctionDeclaration(), "function() { return 7; }");
    }
}

TEST(ProtocolTypesTest, BreakpointUrlTakesPrecedenceOverRegex)
{
    for (auto input : {R"({})", R"({"lineNumber":1})", R"({"url":"a","lineNumber":-1})"}) {
        EXPECT_FALSE(UrlBreakpointRequest::FromJson(JsonObject(input)));
    }
    auto exact = UrlBreakpointRequest::FromJson(JsonObject(R"({"lineNumber":0,"url":"a","urlRegex":"b"})"));
    ASSERT_TRUE(exact);
    EXPECT_EQ(exact->GetLineNumber(), 1);
    EXPECT_EQ(exact->GetUrl(), "a");
    EXPECT_FALSE(exact->GetUrlRegex());
    EXPECT_FALSE(exact->GetCondition());
    auto regex = UrlBreakpointRequest::FromJson(JsonObject(R"({"lineNumber":3,"urlRegex":".*","condition":"x"})"));
    ASSERT_TRUE(regex);
    EXPECT_EQ(regex->GetUrlRegex(), ".*");
    EXPECT_FALSE(regex->GetUrl());
    EXPECT_EQ(regex->GetCondition(), "x");
}

TEST(ProtocolTypesTest, LocationConvertsLineBaseAndPreservesColumn)
{
    for (auto input : {R"({})", R"({"loc":{}})", R"({"loc":{"scriptId":"1"}})"}) {
        EXPECT_FALSE(Location::FromJsonProperty(JsonObject(input), "loc"));
    }
    auto loc = Location::FromJsonProperty(JsonObject(R"({"loc":{"scriptId":"7","lineNumber":0}})"), "loc");
    ASSERT_TRUE(loc);
    EXPECT_EQ(loc->GetLineNumber(), 1);
    EXPECT_EQ(Serialize(*loc), R"({"scriptId":"7","lineNumber":0})");
    EXPECT_EQ(loc->GetScriptId(), 7U);
    EXPECT_FALSE(loc->GetColumnNumber());
    loc->SetLineNumber(1);
    loc->SetColumnNumber(0);
    EXPECT_EQ(Serialize(*loc), R"({"scriptId":"7","lineNumber":0,"columnNumber":0})");
}

TEST(ProtocolTypesTest, PendingAndResolvedBreakpointLocations)
{
    CustomUrlBreakpointLocations locations;
    EXPECT_EQ(Serialize(locations), R"({"locations":[]})");
    CustomUrlBreakpointResponse pending(1);
    pending.SetColumnNumber(std::nullopt);
    locations.Add(std::move(pending));
    CustomUrlBreakpointResponse resolved(2);
    resolved.SetLineNumber(4).SetBreakpointId(7).SetScriptId(9).SetColumnNumber(5);
    locations.Add(std::move(resolved));
    const auto json = Serialize(locations);
    EXPECT_NE(json.find(R"("id":"invalid","lineNumber":0,"columnNumber":0,"scriptId":0)"), std::string::npos);
    EXPECT_NE(json.find(R"("id":"7","lineNumber":3,"columnNumber":5,"scriptId":9)"), std::string::npos);
}

TEST(ProtocolTypesTest, AccessorsAndDataDescriptors)
{
    auto getter = PropertyDescriptor::Accessor("item", RemoteObject::Function("Function", "get", 0));
    ASSERT_TRUE(getter.IsAccessor());
    EXPECT_EQ(getter.GetName(), "item");
    EXPECT_EQ(getter.GetGetter().GetClassName(), "Function");
    EXPECT_FALSE(getter.GetSymbol());
    getter.SetSymbol(RemoteObject::Symbol("key"));
    getter.SetEnumerable(false);
    getter.SetConfigurable(true);
    EXPECT_TRUE(getter.GetSymbol());
    EXPECT_TRUE(getter.IsConfigurable());
    EXPECT_FALSE(getter.IsEnumerable());
    auto json = Serialize(getter);
    EXPECT_NE(json.find(R"("get":)"), std::string::npos);
    EXPECT_NE(json.find(R"("symbol":)"), std::string::npos);
    EXPECT_EQ(json.find(R"("writable":)"), std::string::npos);
    PropertyDescriptor field("item", RemoteObject::Number(7));
    field.SetWritable(false);
    EXPECT_FALSE(field.IsWritable());
    EXPECT_FALSE(field.IsAccessor());
    EXPECT_EQ(Serialize(std::as_const(field).GetValue()), Serialize(RemoteObject::Number(7)));
    EXPECT_NE(Serialize(field).find(R"("writable":false)"), std::string::npos);
    PropertyPreview preview("item", field.GetValue().GetType());
    EXPECT_EQ(Serialize(preview).find(R"("value":)"), std::string::npos);
}

TEST(ProtocolTypesTest, EvaluationResultsSeparateExceptionsFromErrors)
{
    EvaluationResult success(RemoteObject::Boolean(true), std::nullopt);
    EXPECT_EQ(Serialize(success).find("exceptionDetails"), std::string::npos);
    EvaluationResult failure(RemoteObject::Undefined(), ExceptionDetails(1, "failed", 0, 0));
    EXPECT_NE(Serialize(failure).find(R"("exceptionDetails":)"), std::string::npos);
    EXPECT_EQ(Serialize(EvaluationErrorResult("invalid frame")), R"({"code":1,"message":"invalid frame"})");
}

TEST(ProtocolTypesTest, OptionalExceptionAndScopeFields)
{
    ExceptionDetails details(1, "error", 2, 3);
    EXPECT_EQ(details.GetExceptionId(), 1U);
    EXPECT_EQ(details.GetText(), "error");
    EXPECT_EQ(details.GetLine(), 2);
    EXPECT_EQ(details.GetColumn(), 3);
    EXPECT_FALSE(details.HasUrl());
    EXPECT_FALSE(details.HasScriptId());
    EXPECT_FALSE(details.HasExceptionObject());
    EXPECT_FALSE(details.HasExecutionContextId());
    EXPECT_EQ(Serialize(details), R"({"exceptionId":1,"text":"error","lineNumber":2,"columnNumber":3})");
    details.SetScriptId(0).SetUrl("a.ets").SetExceptionObject(RemoteObject::String("boom")).SetExecutionContextId(5);
    ASSERT_TRUE(details.HasUrl());
    EXPECT_EQ(details.GetUrl(), "a.ets");
    ASSERT_TRUE(details.HasScriptId());
    EXPECT_EQ(details.GetScriptId(), 0U);
    ASSERT_TRUE(details.HasExceptionObject());
    EXPECT_EQ(Serialize(*details.GetExceptionObject()), Serialize(RemoteObject::String("boom")));
    ASSERT_TRUE(details.HasExecutionContextId());
    EXPECT_EQ(details.GetExecutionContextId(), 5U);
    const auto json = Serialize(details);
    for (auto field : {R"("scriptId":0)", R"("url":"a.ets")", R"("exception":{"type":"string","value":"boom"})",
                       R"("executionContextId":5)"}) {
        EXPECT_NE(json.find(field), std::string::npos);
    }
    auto global = Serialize(Scope(Scope::Type::GLOBAL, RemoteObject::Object("Global")));
    EXPECT_NE(global.find(R"("type":"global")"), std::string::npos);
    EXPECT_EQ(global.find(R"("name":)"), std::string::npos);
    auto local = Serialize(Scope(Scope::Type::LOCAL, RemoteObject::Object("Local"), "foo"));
    EXPECT_NE(local.find(R"("type":"local")"), std::string::npos);
    EXPECT_NE(local.find(R"("name":"foo")"), std::string::npos);
}

TEST(ProtocolTypesTest, RemoteValueAndPropertyPreview)
{
    using R = RemoteObject;
    struct Example {
        RemoteObject value;
        std::string type;
        std::string display;
    };
    const std::vector<Example> examples {
        {R::Undefined(), "undefined", "undefined"}, {R::Null(), "object", "null"},
        {R::Boolean(true), "boolean", "true"}, {R::Boolean(false), "boolean", "false"},
        {R::Number(-2), "number", "-2"}, {R::Number(1.25F), "number", "1.25"},
        {R::Number(0.5), "number", "0.5"}, {R::BigInt(-1, 17), "bigint", "-17"},
        {R::BigInt(1, 42), "bigint", "42"}, {R::BigIntString("12345678901234567890"), "bigint", "12345678901234567890"},
        {R::String("text"), "string", "text"}, {R::Symbol("sym"), "symbol", "sym"},
        {R::Object("Point", 1, "p"), "object", "p"}, {R::Array("Int", 3, 2), "object", "Int(3)"},
        {R::Function("Function", "foo", 2, 3), "function", "foo"}
    };
    for (const auto &entry : examples) {
        SCOPED_TRACE(entry.display);
        auto json = Serialize(entry.value);
        EXPECT_NE(json.find("\"type\":\"" + entry.type + "\""), std::string::npos);
        EXPECT_NE(json.find(entry.display), std::string::npos);
        EXPECT_EQ(entry.value.GetObjectId().has_value(), !entry.value.GetClassName().empty());
        ObjectPreview preview(RemoteObjectType("object"), {PropertyDescriptor("field", entry.value)});
        EXPECT_NE(Serialize(preview).find("\"value\":\"" + entry.display + "\""), std::string::npos);
    }
    auto function = Serialize(R::Function("Function", "add", 2, 7));
    EXPECT_NE(function.find("function add(a, b)"), std::string::npos);
    EXPECT_NE(function.find(R"("objectId":"7")"), std::string::npos);
}

TEST(ProtocolTypesTest, PreviewLimitsAndNonEnumerableProperties)
{
    std::vector<PropertyDescriptor> props;
    props.emplace_back("hidden", RemoteObject::Null());
    props.back().SetEnumerable(false);
    props.push_back(PropertyDescriptor::Accessor("getter", RemoteObject::Function("Function", "get", 0)));
    for (int i = 2; i < 10; ++i) {
        props.emplace_back(std::to_string(i), RemoteObject::Number(i));
    }
    auto holder = RemoteObject::Object("Holder");
    auto json = Serialize(ObjectPreview(holder.GetType(), props));
    EXPECT_NE(json.find(R"("overflow":false)"), std::string::npos);
    EXPECT_EQ(json.find("hidden"), std::string::npos);
    EXPECT_NE(json.find(R"("type":"accessor")"), std::string::npos);
    EXPECT_NE(json.find(R"("name":"9")"), std::string::npos);
    props.emplace_back("overflowField", RemoteObject::Null());
    holder.SetObjectPreview(ObjectPreview(holder.GetType(), props));
    json = Serialize(holder);
    EXPECT_NE(json.find(R"("preview":)"), std::string::npos);
    EXPECT_NE(json.find(R"("overflow":true)"), std::string::npos);
    EXPECT_EQ(json.find("overflowField"), std::string::npos);
}
}  // namespace
}  // namespace ark::tooling::inspector::test
