/**
 * Copyright (c) 2023-2026 Huawei Device Co., Ltd.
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

#include "debugger/object_repository.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"

#include "assembly-emitter.h"
#include "assembly-parser.h"
#include "include/runtime.h"
#include "include/runtime_options.h"
#include "include/tooling/pt_lang_extension.h"
#include "runtime/include/coretypes/tagged_value.h"
#include "tooling/debugger.h"

#include "types/numeric_id.h"

#include "common.h"
#include "json_object_matcher.h"

// NOLINTBEGIN

namespace ark::tooling::inspector::test {

static constexpr const char *g_source = R"(
    .record Test {}

    .function i32 Test.foo() {
        ldai 111
        return
    }
)";

namespace {
// Values used by the RefreshFrameObject* tests; named to avoid magic numbers.
constexpr int32_t INITIAL_LOCAL_A_VALUE = 10;
constexpr int32_t INITIAL_LOCAL_B_VALUE = 20;
constexpr int32_t UPDATED_LOCAL_A_VALUE = 99;
constexpr int32_t UPDATED_LOCAL_B_VALUE = 100;
constexpr int32_t REBUILT_LOCAL_A_VALUE = 42;
constexpr int32_t INVALID_FRAME_INDEX = 10;
}  // namespace

class ObjectRepositoryTest : public testing::Test {
protected:
    static void SetUpTestSuite()
    {
        RuntimeOptions options;
        options.SetShouldInitializeIntrinsics(false);
        options.SetShouldLoadBootPandaFiles(false);
        Runtime::Create(options);
        thread_ = ark::MTManagedThread::GetCurrent();
        thread_->ManagedCodeBegin();

        pandasm::Parser p;

        auto res = p.Parse(g_source, "source.pa");
        ASSERT_TRUE(res.HasValue());
        auto pf = pandasm::AsmEmitter::Emit(res.Value());
        ASSERT(pf);
        ClassLinker *classLinker = Runtime::GetCurrent()->GetClassLinker();
        classLinker->AddPandaFile(std::move(pf));

        PandaString descriptor;
        auto *ext = classLinker->GetExtension(panda_file::SourceLang::PANDA_ASSEMBLY);
        Class *klass = ext->GetClass(ClassHelper::GetDescriptor(utf::CStringAsMutf8("Test"), &descriptor));
        ASSERT_NE(klass, nullptr);

        auto methods = klass->GetMethods();
        ASSERT_EQ(methods.size(), 1);

        clsObject = klass->GetManagedObject();
        methodFoo = &methods[0];
    }

    static void TearDownTestSuite()
    {
        thread_->ManagedCodeEnd();
        Runtime::Destroy();
    }

    static constexpr uint16_t U16_VALUE = 43602;
    static constexpr int32_t I32_VALUE = -2345678;
    static constexpr int64_t I64_VALUE = 200000000000002;
    static constexpr double F64_VALUE = 6.547;

    static ark::MTManagedThread *thread_;
    static Method *methodFoo;
    static ObjectHeader *clsObject;
};

ark::MTManagedThread *ObjectRepositoryTest::thread_ = nullptr;
Method *ObjectRepositoryTest::methodFoo = nullptr;
ObjectHeader *ObjectRepositoryTest::clsObject = nullptr;

template <typename ValueT, typename V>
static auto GetPrimitiveProperties(const char *type, V value, const char *valueName = "value")
{
    return JsonProperties(JsonProperty<JsonObject::StringT> {"type", type}, JsonProperty<ValueT> {valueName, value});
}

template <typename NameT, typename DescT>
static auto GetObjectProperties(NameT className, DescT description, const char *objectId)
{
    return JsonProperties(JsonProperty<JsonObject::StringT> {"type", "object"},
                          JsonProperty<JsonObject::StringT> {"className", className},
                          JsonProperty<JsonObject::StringT> {"description", description},
                          JsonProperty<JsonObject::StringT> {"objectId", objectId});
}

template <typename NameT, typename V>
static auto GetFrameObjectProperties(NameT name, V valueProperties)
{
    return JsonProperties(JsonProperty<JsonObject::StringT> {"name", name},
                          JsonProperty<JsonObject::JsonObjPointer> {"value", valueProperties},
                          JsonProperty<JsonObject::BoolT> {"writable", testing::_},
                          JsonProperty<JsonObject::BoolT> {"configurable", testing::_},
                          JsonProperty<JsonObject::BoolT> {"enumerable", testing::_});
}

TEST_F(ObjectRepositoryTest, S)
{
    ObjectRepository obj;

    auto clsObj = obj.CreateObject(TypedValue::Reference(clsObject));
    ASSERT_EQ(clsObj.GetObjectId(), RemoteObjectId(1));
    ASSERT_THAT(ToJson(clsObj), GetObjectProperties(testing::_, testing::_, "1"));

    // A raw null reference denotes `undefined` in ArkTS-Sta (the static
    // inspector is ArkTS-Sta specific; `null` is the Null singleton object).
    auto nullObj = obj.CreateObject(TypedValue::Reference(nullptr));
    ASSERT_THAT(ToJson(nullObj), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                                JsonProperty<JsonObject::StringT> {"description", "undefined"}));

    auto invObj = obj.CreateObject(TypedValue::Invalid());
    ASSERT_THAT(ToJson(invObj), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                               JsonProperty<JsonObject::StringT> {"description", "undefined"}));

    auto globObj1 = obj.CreateGlobalObject();
    ASSERT_THAT(ToJson(globObj1), GetObjectProperties("[Global]", "Global object", "0"));

    auto globObj2 = obj.CreateGlobalObject();
    ASSERT_THAT(ToJson(globObj2), GetObjectProperties("[Global]", "Global object", "0"));

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::U16(56U));
    locals.emplace("ref", TypedValue::Reference(clsObject));
    auto extension = ManagedThread::GetCurrent()->GetLanguageContext().CreatePtLangExt();
    locals.emplace(extension->GetThisParameterName(), TypedValue::Reference(clsObject));

    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    ASSERT_EQ(frameObj.GetObjectId().value(), RemoteObjectId(2UL));

    auto properties = obj.GetProperties(frameObj.GetObjectId().value(), false);
    ASSERT_EQ(properties.size(), 2UL);
    ASSERT_EQ(properties[0].GetName(), "a");

    ASSERT_THAT(ToJson(frameObj), GetObjectProperties("", "Frame #0", "2"));

    ASSERT_THAT(
        ToJson(properties[0]),
        GetFrameObjectProperties("a", testing::Pointee(GetPrimitiveProperties<JsonObject::StringT>("string", "8"))));

    ASSERT_THAT(ToJson(properties[1]),
                GetFrameObjectProperties("ref", testing::Pointee(GetObjectProperties(testing::_, testing::_, "1"))));

    // Call to "CreateFrameObject" must find and fill "this" parameter.
    ASSERT_TRUE(objThis.has_value());
    auto idThis = objThis->GetObjectId();
    ASSERT_TRUE(idThis.has_value());
    ASSERT_EQ(idThis.value(), 1U);
}

TEST_F(ObjectRepositoryTest, TaggedValues)
{
    ObjectRepository obj;

    auto holeObj = obj.CreateObject(TypedValue::Tagged(coretypes::TaggedValue(coretypes::TaggedValue::VALUE_HOLE)));
    ASSERT_THAT(ToJson(holeObj), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                                JsonProperty<JsonObject::StringT> {"description", "undefined"}));

    auto undefObj =
        obj.CreateObject(TypedValue::Tagged(coretypes::TaggedValue(coretypes::TaggedValue::VALUE_UNDEFINED)));
    ASSERT_THAT(ToJson(undefObj), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                                 JsonProperty<JsonObject::StringT> {"description", "undefined"}));

    auto taggedNullObj =
        obj.CreateObject(TypedValue::Tagged(coretypes::TaggedValue(coretypes::TaggedValue::VALUE_NULL)));
    ASSERT_THAT(ToJson(taggedNullObj),
                JsonProperties(JsonProperty<JsonObject::StringT> {"type", "object"},
                               JsonProperty<JsonObject::StringT> {"subtype", "null"},
                               JsonProperty<JsonObject::JsonObjPointer> {"value", testing::IsNull()}));
}

TEST_F(ObjectRepositoryTest, NumericWidthsAndTaggedPrimitives)
{
    ObjectRepository objects;
    constexpr int input = 7;
    for (auto value : {TypedValue::I8(input), TypedValue::U8(input), TypedValue::I16(input), TypedValue::U32(input),
                       TypedValue::Tagged(coretypes::TaggedValue(input))}) {
        ASSERT_THAT(ToJson(objects.CreateObject(value)), GetPrimitiveProperties<JsonObject::NumT>("number", input));
    }
    for (bool flag : {true, false}) {
        auto boolean = objects.CreateObject(TypedValue::Tagged(coretypes::TaggedValue(flag)));
        ASSERT_THAT(ToJson(boolean), GetPrimitiveProperties<JsonObject::BoolT>("boolean", flag));
    }
    auto number = objects.CreateObject(TypedValue::Tagged(coretypes::TaggedValue(1.5)));
    ASSERT_THAT(ToJson(number), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "number"},
                                               JsonProperty<JsonObject::NumT> {"value", 1.5},
                                               JsonProperty<JsonObject::StringT> {"description", "1.5"}));
    for (auto value : {TypedValue::Invalid(), TypedValue::Void()}) {
        ASSERT_THAT(ToJson(objects.CreateObject(value)),
                    JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                   JsonProperty<JsonObject::StringT> {"description", "undefined"}));
    }
}

TEST_F(ObjectRepositoryTest, PrimitiveValues)
{
    ObjectRepository obj;

    auto boolObj = obj.CreateObject(TypedValue::U1(true));
    ASSERT_THAT(ToJson(boolObj), GetPrimitiveProperties<JsonObject::BoolT>("boolean", true));

    auto negObj = obj.CreateObject(TypedValue::I32(I32_VALUE));
    ASSERT_THAT(ToJson(negObj), GetPrimitiveProperties<JsonObject::NumT>("number", I32_VALUE));

    auto hugeObj = obj.CreateObject(TypedValue::I64(I64_VALUE));
    ASSERT_THAT(ToJson(hugeObj),
                JsonProperties(JsonProperty<JsonObject::StringT> {"type", "bigint"},
                               JsonProperty<JsonObject::StringT> {"unserializableValue", "200000000000002"},
                               JsonProperty<JsonObject::StringT> {"description", "200000000000002"}));

    auto doubObj = obj.CreateObject(TypedValue::F64(F64_VALUE));
    ASSERT_THAT(ToJson(doubObj), JsonProperties(JsonProperty<JsonObject::StringT> {"type", "number"},
                                                JsonProperty<JsonObject::NumT> {"value", testing::DoubleEq(F64_VALUE)},
                                                JsonProperty<JsonObject::StringT> {"description", "6.547"}));

    // Floats keep their own formatting, like the runtime's Float::toString.
    auto floatObj = obj.CreateObject(TypedValue::F32(0.3F));
    ASSERT_THAT(ToJson(floatObj),
                JsonProperties(JsonProperty<JsonObject::StringT> {"type", "number"},
                               JsonProperty<JsonObject::NumT> {"value", testing::DoubleNear(0.3F, 1e-7)},
                               JsonProperty<JsonObject::StringT> {"description", "0.3"}));
}

TEST_F(ObjectRepositoryTest, TestFrameObjectNoThis)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::U16(56U));
    locals.emplace("ref", TypedValue::Reference(clsObject));

    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    ASSERT_EQ(frameObj.GetObjectId().value(), RemoteObjectId(2UL));

    auto properties = obj.GetProperties(frameObj.GetObjectId().value(), true);
    ASSERT_EQ(properties.size(), 2UL);

    // No "this" parameter was provided.
    ASSERT_FALSE(objThis.has_value());
}

TEST_F(ObjectRepositoryTest, TestFrameObjectSkipVariable)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::U16(56U));
    locals.emplace("ref", TypedValue::Reference(clsObject));
    // those two should be skipped
    auto extension = ManagedThread::GetCurrent()->GetLanguageContext().CreatePtLangExt();
    locals.emplace(extension->GetThisParameterName(), TypedValue::Reference(clsObject));
    locals.emplace("opt", TypedValue::Reference(clsObject));

    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    ASSERT_EQ(frameObj.GetObjectId().value(), RemoteObjectId(2UL));

    auto properties = obj.GetProperties(frameObj.GetObjectId().value(), true);
    ASSERT_EQ(properties.size(), 2UL);
}

TEST_F(ObjectRepositoryTest, CharTypeAsString)
{
    ObjectRepository obj;

    auto charObj = obj.CreateObject(TypedValue::U16(65U));
    ASSERT_THAT(ToJson(charObj), GetPrimitiveProperties<JsonObject::StringT>("string", "A"));

    auto charObj2 = obj.CreateObject(TypedValue::U16(97U));
    ASSERT_THAT(ToJson(charObj2), GetPrimitiveProperties<JsonObject::StringT>("string", "a"));

    auto charObj3 = obj.CreateObject(TypedValue::U16(48U));
    ASSERT_THAT(ToJson(charObj3), GetPrimitiveProperties<JsonObject::StringT>("string", "0"));
}

TEST_F(ObjectRepositoryTest, CharTypeAsStringNonAscii)
{
    ObjectRepository obj;

    auto charObj = obj.CreateObject(TypedValue::U16(0xFFU));
    ASSERT_THAT(ToJson(charObj), GetPrimitiveProperties<JsonObject::StringT>("string", "\xC3\xBF"));

    auto charObj2 = obj.CreateObject(TypedValue::U16(0x4EU));
    ASSERT_THAT(ToJson(charObj2), GetPrimitiveProperties<JsonObject::StringT>("string", "N"));
}

TEST_F(ObjectRepositoryTest, TestFrameWithUndefinedVariable)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("undefVar", TypedValue::Tagged(coretypes::TaggedValue(coretypes::TaggedValue::VALUE_HOLE)));
    locals.emplace("nullVar", TypedValue::Tagged(coretypes::TaggedValue(coretypes::TaggedValue::VALUE_NULL)));
    locals.emplace("numVar", TypedValue::U16(42U));

    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);

    auto properties = obj.GetProperties(frameObj.GetObjectId().value(), false);
    ASSERT_EQ(properties.size(), 3UL);

    // 0: index of nullVar
    auto nullVar = properties[0];
    EXPECT_EQ(nullVar.GetName(), "nullVar");
    ASSERT_THAT(ToJson(nullVar),
                GetFrameObjectProperties("nullVar",
                                         testing::Pointee(JsonProperties(
                                             JsonProperty<JsonObject::StringT> {"type", "object"},
                                             JsonProperty<JsonObject::StringT> {"subtype", "null"},
                                             JsonProperty<JsonObject::JsonObjPointer> {"value", testing::IsNull()}))));

    // 1: index of numVar
    auto numVar = properties[1];
    EXPECT_EQ(numVar.GetName(), "numVar");
    ASSERT_THAT(ToJson(numVar),
                GetFrameObjectProperties("numVar",
                                         testing::Pointee(GetPrimitiveProperties<JsonObject::StringT>("string", "*"))));

    // 2: index of undefVar
    auto undefVar = properties[2];
    EXPECT_EQ(undefVar.GetName(), "undefVar");
    ASSERT_THAT(ToJson(undefVar),
                GetFrameObjectProperties(
                    "undefVar",
                    testing::Pointee(JsonProperties(JsonProperty<JsonObject::StringT> {"type", "undefined"},
                                                    JsonProperty<JsonObject::StringT> {"description", "undefined"}))));
}

TEST_F(ObjectRepositoryTest, ObjectIdentityAndFramePropertiesWithPreviewRequested)
{
    ObjectRepository objects;
    auto value = TypedValue::Reference(clsObject);
    auto id = objects.CreateObject(value).GetObjectId();
    ASSERT_TRUE(id);
    EXPECT_EQ(objects.CreateObject(value).GetObjectId(), id);
    constexpr int unassignedIdOffset = 100;
    EXPECT_TRUE(objects.GetProperties(*id + unassignedIdOffset, true).empty());
    PtDebugFrame frame(methodFoo, nullptr);
    std::optional<RemoteObject> receiver;
    auto scope = objects.CreateFrameObject(frame, {{"ref", value}, {"opt", TypedValue::U1(true)}}, receiver);
    ASSERT_TRUE(scope.GetObjectId());
    for (bool preview : {false, true}) {
        auto properties = objects.GetProperties(*scope.GetObjectId(), preview);
        ASSERT_EQ(properties.size(), 1U);
        EXPECT_EQ(properties.front().GetName(), "ref");
        EXPECT_EQ(properties.front().GetValue().GetObjectId(), id);
    }
}

TEST_F(ObjectRepositoryTest, RefreshFrameObjectUpdatesSnapshot)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::I32(INITIAL_LOCAL_A_VALUE));
    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    auto frameId = frameObj.GetObjectId().value();

    // Refresh the first (index 0) frame snapshot with a new locals map.
    std::map<std::string, TypedValue> refreshedLocals;
    refreshedLocals.emplace("a", TypedValue::I32(UPDATED_LOCAL_A_VALUE));
    ASSERT_TRUE(obj.RefreshFrameObject(0, refreshedLocals));

    // The frame object keeps the same RemoteObjectId, but its properties are
    // rebuilt from the refreshed locals.
    auto properties = obj.GetProperties(frameId, false);
    ASSERT_EQ(properties.size(), 1UL);
    ASSERT_EQ(properties[0].GetName(), "a");
    ASSERT_THAT(ToJson(properties[0]),
                GetFrameObjectProperties("a", testing::Pointee(
                    GetPrimitiveProperties<JsonObject::NumT>("number", UPDATED_LOCAL_A_VALUE))));
}
TEST_F(ObjectRepositoryTest, RefreshFrameObjectRebuildsSnapshot)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::I32(INITIAL_LOCAL_A_VALUE));
    locals.emplace("b", TypedValue::I32(INITIAL_LOCAL_B_VALUE));
    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    auto frameId = frameObj.GetObjectId().value();

    // Refreshing replaces the whole snapshot: `b` disappears and `a` changes.
    std::map<std::string, TypedValue> refreshedLocals;
    refreshedLocals.emplace("a", TypedValue::I32(REBUILT_LOCAL_A_VALUE));
    ASSERT_TRUE(obj.RefreshFrameObject(0, refreshedLocals));

    auto properties = obj.GetProperties(frameId, false);
    ASSERT_EQ(properties.size(), 1UL);
    ASSERT_EQ(properties[0].GetName(), "a");
    ASSERT_THAT(ToJson(properties[0]),
                GetFrameObjectProperties("a", testing::Pointee(
                    GetPrimitiveProperties<JsonObject::NumT>("number", REBUILT_LOCAL_A_VALUE))));
}
TEST_F(ObjectRepositoryTest, RefreshFrameObjectOutOfRangeIsNoop)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::map<std::string, TypedValue> locals;
    locals.emplace("a", TypedValue::I32(INITIAL_LOCAL_A_VALUE));
    std::optional<RemoteObject> objThis;
    auto frameObj = obj.CreateFrameObject(frame, locals, objThis);
    auto frameId = frameObj.GetObjectId().value();

    // An out-of-range frame index must not crash and must leave the snapshot
    // untouched.
    ASSERT_FALSE(obj.RefreshFrameObject(INVALID_FRAME_INDEX, locals));

    auto properties = obj.GetProperties(frameId, false);
    ASSERT_EQ(properties.size(), 1UL);
    ASSERT_EQ(properties[0].GetName(), "a");
    ASSERT_THAT(ToJson(properties[0]),
                GetFrameObjectProperties("a", testing::Pointee(
                    GetPrimitiveProperties<JsonObject::NumT>("number", INITIAL_LOCAL_A_VALUE))));
}
TEST_F(ObjectRepositoryTest, RefreshFrameObjectUpdatesOnlyRequestedFrameIndex)
{
    ObjectRepository obj;

    PtDebugFrame frame(methodFoo, nullptr);
    std::optional<RemoteObject> objThis;

    std::map<std::string, TypedValue> firstLocals;
    firstLocals.emplace("a", TypedValue::I32(INITIAL_LOCAL_A_VALUE));
    auto firstFrameObj = obj.CreateFrameObject(frame, firstLocals, objThis);
    auto firstFrameId = firstFrameObj.GetObjectId().value();

    std::map<std::string, TypedValue> secondLocals;
    secondLocals.emplace("b", TypedValue::I32(INITIAL_LOCAL_B_VALUE));
    auto secondFrameObj = obj.CreateFrameObject(frame, secondLocals, objThis);
    auto secondFrameId = secondFrameObj.GetObjectId().value();

    // Refresh only the second frame (index 1); the first frame (index 0) must
    // stay untouched, regardless of the exact frame object ids.
    std::map<std::string, TypedValue> refreshedLocals;
    refreshedLocals.emplace("b", TypedValue::I32(UPDATED_LOCAL_B_VALUE));
    ASSERT_TRUE(obj.RefreshFrameObject(1, refreshedLocals));

    auto secondProperties = obj.GetProperties(secondFrameId, false);
    ASSERT_EQ(secondProperties.size(), 1UL);
    ASSERT_EQ(secondProperties[0].GetName(), "b");
    ASSERT_THAT(ToJson(secondProperties[0]),
                GetFrameObjectProperties("b", testing::Pointee(
                    GetPrimitiveProperties<JsonObject::NumT>("number", UPDATED_LOCAL_B_VALUE))));

    auto firstProperties = obj.GetProperties(firstFrameId, false);
    ASSERT_EQ(firstProperties.size(), 1UL);
    ASSERT_EQ(firstProperties[0].GetName(), "a");
    ASSERT_THAT(ToJson(firstProperties[0]),
                GetFrameObjectProperties("a", testing::Pointee(
                    GetPrimitiveProperties<JsonObject::NumT>("number", INITIAL_LOCAL_A_VALUE))));
}
}  // namespace ark::tooling::inspector::test

// NOLINTEND
