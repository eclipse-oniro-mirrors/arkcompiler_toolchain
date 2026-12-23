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
#include "ecmascript/checkpoint/thread_state_transition.h"
#include "ecmascript/debugger/js_debugger_manager.h"
#include "ecmascript/interpreter/frame_handler.h"
#include "ecmascript/tests/test_helper.h"
#include "hybrid/dynamic_frame_provider.h"

namespace panda::ecmascript::tooling::test {
namespace {
using Properties = std::vector<std::unique_ptr<PropertyDescriptor>>;
using panda::tooling::hybrid_step::UnifiedFrameInfo;

class DynamicFrameTest : public testing::Test {
protected:
    void SetUp() override
    {
        panda::test::TestHelper::CreateEcmaVMWithScope(vm_, thread_, scope_);
        vm_->GetJsDebuggerManager()->SetIsDebugApp(true);
    }

    void TearDown() override
    {
        panda::test::TestHelper::DestroyEcmaVMWithScope(vm_, scope_);
    }

    static Local<JSValueRef> InspectCollections(JsiRuntimeCallInfo *info)
    {
        auto *test = static_cast<DynamicFrameTest *>(info->GetData());
        ThreadManagedScope managed(test->thread_);
        bool receiver = info->GetArgsNumber() != 0;
        DebuggerApi::StackWalker(test->vm_, [test, receiver](const FrameHandler *handler) {
            if (DebuggerApi::IsNativeMethod(handler)) {
                return StackState::CONTINUE;
            }
            if (receiver) {
                test->CheckReceiver(*handler);
            } else {
                test->visited_ = true;
                test->CheckCollections(*handler);
            }
            return StackState::SUCCESS;
        });
        return JSValueRef::Undefined(info->GetVM());
    }

    static Properties ReadProperties(RuntimeImpl &runtime, RemoteObjectId id, bool accessors = false)
    {
        Properties properties;
        GetPropertiesParams params;
        params.SetObjectId(id).SetOwnProperties(true).SetAccessPropertiesOnly(accessors);
        EXPECT_TRUE(runtime.GetProperties(params, &properties, nullptr, nullptr, nullptr).IsOk());
        return properties;
    }

    static Properties ReadPage(RuntimeImpl &runtime, RemoteObjectId id)
    {
        auto json = PtJson::Parse(R"({"objectId":"0","ownProperties":true,"start":1,"count":2})");
        auto params = GetPropertiesParams::Create(*json);
        json->ReleaseRoot();
        Properties result;
        params->SetObjectId(id);
        EXPECT_TRUE(runtime.GetProperties(*params, &result, nullptr, nullptr, nullptr).IsOk());
        return result;
    }

    static void CheckContainer(RuntimeImpl &runtime, const PropertyDescriptor &container)
    {
        SCOPED_TRACE(container.GetName());
        ASSERT_TRUE(container.HasValue());
        auto *value = container.GetValue();
        ASSERT_TRUE(value->HasObjectId());
        auto full = ReadProperties(runtime, value->GetObjectId());
        auto page = ReadPage(runtime, value->GetObjectId());
        ASSERT_GE(full.size(), 2U);
        ASSERT_GE(page.size(), 2U);
        EXPECT_EQ(full.front()->GetName(), "size");
        EXPECT_EQ(page.front()->GetName(), "size");
        EXPECT_EQ(full.front()->GetValue()->GetDescription(), "6");
        EXPECT_EQ(page.front()->GetValue()->GetDescription(), "6");
        EXPECT_EQ(full[1]->GetName(), page[1]->GetName());
        ASSERT_TRUE(page[1]->GetValue()->HasObjectId());
        auto entries = ReadProperties(runtime, page[1]->GetValue()->GetObjectId());
        ASSERT_GE(entries.size(), 2U);
        // List keeps original indices. Other containers return a zero-based page.
        const int offset = container.GetName() == "List" ? 1 : 0;
        EXPECT_EQ(entries.front()->GetName(), std::to_string(offset));
        EXPECT_EQ(entries[1]->GetName(), std::to_string(offset + 1));
    }

    static void CheckSpecialValues(RuntimeImpl &runtime, const std::string &name, RemoteObjectId id,
                                   const Properties &fields)
    {
        if (name == "constructorFunction") {
            auto prototypes = ReadProperties(runtime, id, true);
            constexpr size_t prototypeCount = 2;
            ASSERT_GE(prototypes.size(), prototypeCount);
            EXPECT_EQ(prototypes[prototypes.size() - prototypeCount]->GetName(), "prototype");
            EXPECT_EQ(prototypes.back()->GetName(), "__proto__");
        } else if (name == "sparseMap" || name == "sparseSet") {
            ASSERT_GE(fields.size(), 2U);
            EXPECT_EQ(fields.front()->GetValue()->GetDescription(), "3");
            auto page = ReadPage(runtime, id);
            ASSERT_GE(page.size(), 2U);
            auto entries = ReadProperties(runtime, page[1]->GetValue()->GetObjectId());
            ASSERT_FALSE(entries.empty());
            ASSERT_TRUE(entries.front()->GetValue()->HasObjectId());
            auto entry = ReadProperties(runtime, entries.front()->GetValue()->GetObjectId());
            ASSERT_FALSE(entry.empty());
            EXPECT_EQ(entry.back()->GetName(), "value");
        } else if (name == "numberFormat") {
            ASSERT_FALSE(fields.empty());
            EXPECT_EQ(fields.front()->GetName(), "format");
        } else if (name == "sharedTyped") {
            auto page = ReadPage(runtime, id);
            ASSERT_EQ(page.size(), 2U);
            EXPECT_EQ(page.front()->GetName(), "1");
            EXPECT_EQ(page.back()->GetName(), "2");
        }
    }

    static void CheckExtras(RuntimeImpl &runtime, RemoteObjectId id)
    {
        auto extras = ReadProperties(runtime, id);
        ASSERT_GE(extras.size(), 12U);
        for (const auto &extra : extras) {
            SCOPED_TRACE(extra->GetName());
            ASSERT_TRUE(extra->HasValue());
            ASSERT_TRUE(extra->GetValue()->HasObjectId());
            auto objectId = extra->GetValue()->GetObjectId();
            if (extra->GetName() == "generator") {
                // Expanding [[GeneratorReceiver]] requires a JS frame at the top of the stack.
                EXPECT_EQ(extra->GetValue()->GetDescription().find("values {<suspended>}"), 0U);
                continue;
            }
            auto fields = ReadProperties(runtime, objectId);
            CheckSpecialValues(runtime, extra->GetName(), objectId, fields);
            if (extra->GetName() == "promise") {
                ASSERT_EQ(fields.size(), 2U);
                EXPECT_EQ(fields.front()->GetName(), "[[PromiseState]]");
                EXPECT_EQ(fields.back()->GetValue()->GetDescription(), "42");
            } else if (extra->GetName() == "accessor") {
                auto accessors = ReadProperties(runtime, objectId, true);
                ASSERT_EQ(accessors.size(), 2U);
                EXPECT_EQ(accessors.front()->GetName(), "value");
                EXPECT_EQ(accessors.back()->GetName(), "__proto__");
                EXPECT_TRUE(accessors.front()->HasGet());
                EXPECT_TRUE(accessors.front()->HasSet());
            } else if (extra->GetName() == "typed") {
                auto page = ReadPage(runtime, objectId);
                ASSERT_EQ(page.size(), 2U);
                EXPECT_EQ(page.front()->GetName(), "1");
            }
        }
    }

    void CheckReceiver(const FrameHandler &handler)
    {
        RuntimeImpl runtime(vm_, nullptr);
        ASSERT_TRUE(runtime.Enable().IsOk());
        DebuggerImpl debugger(vm_, nullptr, &runtime);
        ASSERT_TRUE(debugger.NotifyScriptParsed(DEBUGGER_ABC_DIR "runtime_properties.abc", "runtime_properties"));
        DynamicFrameProvider provider(&debugger);
        UnifiedFrameInfo info;
        ASSERT_TRUE(provider.ExtractFrameInfo(&handler, info));
        ASSERT_TRUE(info.thisObject.has_value());
        receivers_.push_back(info.thisObject->type);
        EXPECT_TRUE(runtime.Disable().IsOk());
    }

    void CheckCollections(const FrameHandler &handler)
    {
        RuntimeImpl runtime(vm_, nullptr);
        ASSERT_TRUE(runtime.Enable().IsOk());
        DebuggerImpl debugger(vm_, nullptr, &runtime);
        ASSERT_TRUE(debugger.NotifyScriptParsed(DEBUGGER_ABC_DIR "runtime_properties.abc", "runtime_properties"));
        CallFrame frame;
        ASSERT_TRUE(debugger.GenerateCallFrame(&frame, &handler, 1, true));
        ASSERT_FALSE(frame.GetScopeChain()->empty());
        auto *local = frame.GetScopeChain()->front()->GetObject();
        ASSERT_NE(local, nullptr);
        auto locals = ReadProperties(runtime, local->GetObjectId());
        size_t checked = 0;
        bool sawExtras = false;
        for (const auto &property : locals) {
            if (property->GetName() == "containers") {
                auto containers = ReadProperties(runtime, property->GetValue()->GetObjectId());
                for (const auto &entry : containers) {
                    CheckContainer(runtime, *entry);
                    ++checked;
                }
            } else if (property->GetName() == "extras") {
                CheckExtras(runtime, property->GetValue()->GetObjectId());
                sawExtras = true;
            }
        }
        EXPECT_EQ(checked, 20U);
        EXPECT_TRUE(sawExtras);
        EXPECT_TRUE(runtime.Disable().IsOk());
    }

    EcmaVM *vm_ {nullptr};
    JSThread *thread_ {nullptr};
    EcmaHandleScope *scope_ {nullptr};
    using ReceiverType = panda::tooling::hybrid_step::UnifiedRemoteObject::Type;
    std::vector<ReceiverType> receivers_;
    bool visited_ {false};
};

HWTEST_F_L0(DynamicFrameTest, InspectContainerPagesAndSpecialObjects)
{
    auto global = JSNApi::GetGlobalObject(vm_);
    auto callback = FunctionRef::New(vm_, InspectCollections, nullptr, this);
    ASSERT_TRUE(global->Set(vm_, StringRef::NewFromUtf8(vm_, "inspect"), callback));
    ASSERT_TRUE(JSNApi::Execute(vm_, DEBUGGER_ABC_DIR "runtime_properties.abc", "runtime_properties"));
    EXPECT_TRUE(visited_);
    EXPECT_EQ(receivers_, (std::vector<ReceiverType> {ReceiverType::BOOLEAN, ReceiverType::NUMBER,
                                                    ReceiverType::STRING, ReceiverType::FUNCTION,
                                                    ReceiverType::OBJECT}));
}
}  // namespace
}  // namespace panda::ecmascript::tooling::test
