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

#include "debugger/debug_info_cache.h"

#include <array>
#include <memory>
#include <optional>
#include <utility>

#include "gtest/gtest.h"

#include "assembly-emitter.h"
#include "assembly-parser.h"
#include "mangling.h"
#include "include/runtime.h"
#include "include/runtime_options.h"
#include "include/thread_scopes.h"
#include "runtime/include/coretypes/tagged_value.h"

#include "test_frame.h"

// NOLINTBEGIN

namespace ark::tooling::inspector::test {

static constexpr const char *g_source = R"(
    .record Test {}

    .function i32 Test.foo(u64 a0, u64 a1) {
        mov v0, v1         # line 2, offset 0, 1
        mov v100, v101     # line 3, offset 2, 3, 4
        movi v0, 4         # line 4, offset 5, 6
        ldai 222           # line 5, offset 7, 8, 9
        return             # line 6, offset 10
    }
)";

static constexpr const char *g_second_source = R"(
    .record Test2 {}

    .function i32 Test2.second() {
        movi v0, 7         # line 7, offset 0
        return             # line 8, offset 1
    }
)";

static constexpr const char *g_sameFirstSource = R"(
    .record SameFirst {}

    .function i32 SameFirst.foo() {
        movi v0, 20        # line 20, offset 0
        return             # line 21, offset 1
    }
)";

static constexpr const char *g_sameSecondSource = R"(
    .record SameSecond {}

    .function i32 SameSecond.second() {
        movi v0, 30        # line 30, offset 0
        return             # line 31, offset 1
    }
)";

// Local variable debug info is added programmatically in AddShadowLocals:
// ShadowFoo.foo: "x" in v0 [bytecode offset 0, 9) and shadowing "x" in v1 [2, 9);
// ShadowBar.bar: local "a0" in v0 [2, 5) shadowing the u64 parameter "a0"
static constexpr const char *g_shadowSource = R"(
    .record ShadowFoo {}

    .function i32 ShadowFoo.foo() {
        mov v0, v1         # offset 0, 1
        movi v0, 4         # offset 2, 3
        ldai 222           # offset 4, 5, 6
        movi v1, 5         # offset 7, 8
        return             # offset 9
    }

    .record ShadowBar {}

    .function i32 ShadowBar.bar(u64 a0) {
        movi v0, 7         # offset 0, 1
        ldai 222           # offset 2, 3, 4
        return             # offset 5
    }
)";

static constexpr size_t PANDA_FILES_COUNT = 5U;
static constexpr uint32_t SAME_FIRST_START_LINE = 20U;
static constexpr uint32_t SAME_SECOND_START_LINE = 30U;
static constexpr uint32_t SHADOW_START_LINE = 40U;
static constexpr uint64_t OUTER_X_VALUE = 100U;
static constexpr uint64_t INNER_X_VALUE = 200U;
static constexpr uint64_t ARGUMENT_VALUE = 999U;
static constexpr uint64_t LOCAL_A0_VALUE = 42U;
// the outer "x" spans instructions [0, 4), the shadowing "x" spans [1, 4)
static constexpr uint32_t OUTER_X_SCOPE_LENGTH = 4U;
static constexpr uint32_t INNER_X_SCOPE_LENGTH = 3U;
// Bytecode offset inside the shadowing scope of both ShadowFoo.foo and ShadowBar.bar
static constexpr uint32_t SHADOWED_SCOPE_OFFSET = 3U;

class DebugInfoCacheTest : public testing::Test {
protected:
    static std::optional<pandasm::Program> ParseProgram(const char *source, const char *sourceFileName)
    {
        pandasm::Parser parser;
        auto result = parser.Parse(source, sourceFileName);
        if (!result.HasValue()) {
            return std::nullopt;
        }
        return std::move(result.Value());
    }

    static std::unique_ptr<const panda_file::File> EmitPandaFile(pandasm::Program &program, const char *asmFileName)
    {
        if (!pandasm::AsmEmitter::Emit(asmFileName, program)) {
            return nullptr;
        }
        return panda_file::OpenPandaFile(asmFileName);
    }

    static void SetSourceCodeAndLineNumbers(pandasm::Program &program, const char *sourceCode, uint32_t startLine)
    {
        for (auto &[name, function] : program.functionStaticTable) {
            (void)name;
            function.sourceCode = sourceCode;
            for (size_t i = 0; i < function.ins.size(); ++i) {
                function.ins[i].insDebug.SetLineNumber(startLine + i);
            }
        }
    }

    static void AddLocalVariable(pandasm::Function &function, const char *name, int32_t reg, uint32_t start,
                                 uint32_t length)
    {
        pandasm::debuginfo::LocalVariable variable;
        variable.name = name;
        variable.signature = "Q";
        variable.reg = reg;
        variable.start = start;
        variable.length = length;
        function.localVariableDebug.push_back(variable);
    }

    static void AddShadowLocals(pandasm::Program &program)
    {
        auto &fooFunction =
            program.functionStaticTable.at(pandasm::GetFunctionSignatureFromName("ShadowFoo.foo", {}));
        AddLocalVariable(fooFunction, "x", 0, 0, OUTER_X_SCOPE_LENGTH);
        AddLocalVariable(fooFunction, "x", 1, 1, INNER_X_SCOPE_LENGTH);

        std::vector<pandasm::Function::Parameter> barParams;
        barParams.emplace_back(pandasm::Type("u64", 0), panda_file::SourceLang::PANDA_ASSEMBLY);
        auto &barFunction =
            program.functionStaticTable.at(pandasm::GetFunctionSignatureFromName("ShadowBar.bar", barParams));
        AddLocalVariable(barFunction, "a0", 0, 1, 1);
    }

    static void LinkClassMethod(ClassLinker *classLinker, const char *className, Method **method)
    {
        PandaString descriptorHolder;
        const auto *descriptor = ClassHelper::GetDescriptor(utf::CStringAsMutf8(className), &descriptorHolder);
        auto *extension = classLinker->GetExtension(panda_file::SourceLang::PANDA_ASSEMBLY);
        Class *klass = extension->GetClass(descriptor, true, extension->GetBootContext());
        ASSERT_NE(klass, nullptr);

        auto methods = klass->GetMethods();
        ASSERT_EQ(methods.size(), 1U);
        *method = &methods[0];
    }

    static void LinkPandaFiles(std::array<std::unique_ptr<const panda_file::File>, PANDA_FILES_COUNT> &pandaFiles)
    {
        RuntimeOptions options;
        options.SetShouldInitializeIntrinsics(false);
        options.SetShouldLoadBootPandaFiles(false);
        Runtime::Create(options);

        thread_ = ManagedThread::GetCurrent();
        ScopedManagedCodeThread scopedThread(thread_);
        ClassLinker *classLinker = Runtime::GetCurrent()->GetClassLinker();
        classLinker->AddPandaFile(std::move(pandaFiles[0]));
        LinkClassMethod(classLinker, "Test", &methodFoo);

        for (size_t i = 1; i < pandaFiles.size(); ++i) {
            classLinker->AddPandaFile(std::move(pandaFiles[i]));
        }
        LinkClassMethod(classLinker, "ShadowFoo", &methodShadowFoo);
        LinkClassMethod(classLinker, "ShadowBar", &methodShadowBar);
    }

    static void SetUpTestSuite()
    {
        auto program = ParseProgram(g_source, SOURCE_FILE_NAME);
        ASSERT_TRUE(program.has_value());
        auto pandaFile = EmitPandaFile(*program, ASM_FILE_NAME);
        ASSERT_NE(pandaFile, nullptr);

        auto secondProgram = ParseProgram(g_second_source, SOURCE_FILE_NAME);
        ASSERT_TRUE(secondProgram.has_value());
        auto secondPandaFile = EmitPandaFile(*secondProgram, SECOND_ASM_FILE_NAME);
        ASSERT_NE(secondPandaFile, nullptr);

        auto sameFirstProgram = ParseProgram(g_sameFirstSource, SAME_SOURCE_FILE_NAME);
        ASSERT_TRUE(sameFirstProgram.has_value());
        SetSourceCodeAndLineNumbers(*sameFirstProgram, g_sameFirstSource, SAME_FIRST_START_LINE);
        auto sameFirstPandaFile = EmitPandaFile(*sameFirstProgram, SAME_FIRST_ASM_FILE_NAME);
        ASSERT_NE(sameFirstPandaFile, nullptr);

        auto sameSecondProgram = ParseProgram(g_sameSecondSource, SAME_SOURCE_FILE_NAME);
        ASSERT_TRUE(sameSecondProgram.has_value());
        SetSourceCodeAndLineNumbers(*sameSecondProgram, g_sameSecondSource, SAME_SECOND_START_LINE);
        auto sameSecondPandaFile = EmitPandaFile(*sameSecondProgram, SAME_SECOND_ASM_FILE_NAME);
        ASSERT_NE(sameSecondPandaFile, nullptr);

        auto shadowProgram = ParseProgram(g_shadowSource, SHADOW_SOURCE_FILE_NAME);
        ASSERT_TRUE(shadowProgram.has_value());
        SetSourceCodeAndLineNumbers(*shadowProgram, g_shadowSource, SHADOW_START_LINE);
        AddShadowLocals(*shadowProgram);
        auto shadowPandaFile = EmitPandaFile(*shadowProgram, SHADOW_ASM_FILE_NAME);
        ASSERT_NE(shadowPandaFile, nullptr);

        std::array<std::unique_ptr<const panda_file::File>, PANDA_FILES_COUNT> pandaFiles = {
            std::move(pandaFile), std::move(secondPandaFile), std::move(sameFirstPandaFile),
            std::move(sameSecondPandaFile), std::move(shadowPandaFile)};
        for (auto &file : pandaFiles) {
            ASSERT_NE(file, nullptr);
            cache.AddPandaFile(*file, true);
        }
        LinkPandaFiles(pandaFiles);
    }

    static void TearDownTestSuite()
    {
        Runtime::Destroy();
    }

    static constexpr const char *ASM_FILE_NAME = "source.abc";
    static constexpr const char *SECOND_ASM_FILE_NAME = "second-source.abc";
    static constexpr const char *SAME_SOURCE_FILE_NAME = "same-source.ets";
    static constexpr const char *SAME_FIRST_ASM_FILE_NAME = "same-source-first.abc";
    static constexpr const char *SAME_SECOND_ASM_FILE_NAME = "same-source-second.abc";
    static constexpr const char *SHADOW_ASM_FILE_NAME = "shadow-source.abc";
    // Non-empty source file name routes the shadow methods through the real debug-info extractor:
    // disassembly-derived line numbers are text positions and would collide with Test.foo's lines
    static constexpr const char *SHADOW_SOURCE_FILE_NAME = "shadow-source.ets";
    // This test intentionally sets empty source file name to ensure that disassembly is used for debug info
    static constexpr const char *SOURCE_FILE_NAME = "";
    static DebugInfoCache cache;
    static ManagedThread *thread_;
    static Method *methodFoo;
    static Method *methodShadowFoo;
    static Method *methodShadowBar;
};

DebugInfoCache DebugInfoCacheTest::cache {};
ManagedThread *DebugInfoCacheTest::thread_ = nullptr;
Method *DebugInfoCacheTest::methodFoo = nullptr;
Method *DebugInfoCacheTest::methodShadowFoo = nullptr;
Method *DebugInfoCacheTest::methodShadowBar = nullptr;

TEST_F(DebugInfoCacheTest, GetCurrentLineLocations)
{
    auto fr0 = TestFrame(methodFoo, 2U);   // offset 2, line 3 of function
    auto fr1 = TestFrame(methodFoo, 6U);   // offset 6, line 4 of function
    auto fr2 = TestFrame(methodFoo, 10U);  // offset 10, line 6 of function

    auto curr = cache.GetCurrentLineLocations(fr0);
    ASSERT_EQ(curr.size(), 3U);
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 2U)), curr.end());
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 3U)), curr.end());
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 4U)), curr.end());

    curr = cache.GetCurrentLineLocations(fr1);
    ASSERT_EQ(curr.size(), 2U);
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 5U)), curr.end());
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 6U)), curr.end());

    curr = cache.GetCurrentLineLocations(fr2);
    ASSERT_EQ(curr.size(), 1);
    ASSERT_NE(curr.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 10U)), curr.end());
}

TEST_F(DebugInfoCacheTest, GetLocals)
{
    static constexpr size_t ARGUMENTS_COUNT = 2U;
    static constexpr size_t LOCALS_COUNT = 103U;

    auto fr0 = TestFrame(methodFoo, 2U);  // offset 2, line 3 of function

    for (size_t i = 0; i < ARGUMENTS_COUNT; i++) {
        fr0.SetArgument(i, i + 1);
        fr0.SetArgumentKind(i, PtFrame::RegisterKind::PRIMITIVE);
    }
    for (size_t i = 0; i < LOCALS_COUNT; i++) {
        fr0.SetVReg(i, i);
        fr0.SetVRegKind(i, PtFrame::RegisterKind::PRIMITIVE);
    }
    auto mapLocals = cache.GetLocals(fr0);
    ASSERT_EQ(ARGUMENTS_COUNT + LOCALS_COUNT, mapLocals.size());

    EXPECT_TRUE(mapLocals.find("a0") != mapLocals.end());
    EXPECT_TRUE(mapLocals.find("a1") != mapLocals.end());
    EXPECT_TRUE(mapLocals.find("v101") != mapLocals.end());

    ASSERT_EQ(mapLocals.at("a0").GetAsU64(), 1U);
    ASSERT_EQ(mapLocals.at("a1").GetAsU64(), 2U);
    ASSERT_EQ(mapLocals.at("v101").GetAsU64(), 101U);
}

TEST_F(DebugInfoCacheTest, GetLocalsWithTaggedSpecialValues)
{
    static constexpr size_t ARGUMENTS_COUNT = 2U;
    static constexpr size_t LOCALS_COUNT = 103U;

    auto fr0 = TestFrame(methodFoo, 2U);  // offset 2, line 3 of function

    // Arguments use signature-based type ('U' -> U32), RegisterKind is ignored.
    // Set them as PRIMITIVE to match the existing debug info signature.
    for (size_t i = 0; i < ARGUMENTS_COUNT; i++) {
        fr0.SetArgument(i, i + 1);
        fr0.SetArgumentKind(i, PtFrame::RegisterKind::PRIMITIVE);
    }

    // For vregs, if the debug info has no typeSignature, RegisterKind is used.
    // Set v0 = VALUE_HOLE (0x00) with REFERENCE kind to test REFERENCE -> TAGGED conversion
    fr0.SetVReg(0, coretypes::TaggedValue::VALUE_HOLE);
    fr0.SetVRegKind(0, PtFrame::RegisterKind::REFERENCE);
    // Set v1 = VALUE_NULL (0x02) with REFERENCE kind to test REFERENCE -> TAGGED conversion
    fr0.SetVReg(1, coretypes::TaggedValue::VALUE_NULL);
    fr0.SetVRegKind(1, PtFrame::RegisterKind::REFERENCE);
    for (size_t i = 2; i < LOCALS_COUNT; i++) {
        fr0.SetVReg(i, i);
        fr0.SetVRegKind(i, PtFrame::RegisterKind::PRIMITIVE);
    }

    auto mapLocals = cache.GetLocals(fr0);

    // v0 (VALUE_HOLE via REFERENCE register) should be converted to TAGGED type
    ASSERT_TRUE(mapLocals.find("v0") != mapLocals.end());
    EXPECT_TRUE(mapLocals.at("v0").IsTagged());
    EXPECT_TRUE(mapLocals.at("v0").GetAsTagged().IsHole());

    // v1 (VALUE_NULL via REFERENCE register) should be converted to TAGGED type
    ASSERT_TRUE(mapLocals.find("v1") != mapLocals.end());
    EXPECT_TRUE(mapLocals.at("v1").IsTagged());
    EXPECT_TRUE(mapLocals.at("v1").GetAsTagged().IsNull());
}

TEST_F(DebugInfoCacheTest, GetLocalsShadowedVariableUsesInnermostScope)
{
    auto fr0 = TestFrame(methodShadowFoo, 1U);
    fr0.SetVReg(0, OUTER_X_VALUE);
    fr0.SetVRegKind(0, PtFrame::RegisterKind::PRIMITIVE);
    fr0.SetVReg(1, INNER_X_VALUE);
    fr0.SetVRegKind(1, PtFrame::RegisterKind::PRIMITIVE);

    // Only the outer "x" [0, 9) is accessible at offset 1
    auto mapLocals = cache.GetLocals(fr0);
    ASSERT_TRUE(mapLocals.find("x") != mapLocals.end());
    ASSERT_EQ(mapLocals.at("x").GetAsU64(), OUTER_X_VALUE);

    // Both "x" scopes [0, 9) and [2, 9) are accessible at SHADOWED_SCOPE_OFFSET, the inner one shadows
    // the outer
    fr0.SetBytecodeOffset(SHADOWED_SCOPE_OFFSET);
    mapLocals = cache.GetLocals(fr0);
    ASSERT_EQ(mapLocals.at("x").GetAsU64(), INNER_X_VALUE);
}

TEST_F(DebugInfoCacheTest, GetLocalsLocalShadowsParameter)
{
    auto fr0 = TestFrame(methodShadowBar, 1U);
    fr0.SetArgument(0, ARGUMENT_VALUE);
    fr0.SetArgumentKind(0, PtFrame::RegisterKind::PRIMITIVE);
    fr0.SetVReg(0, LOCAL_A0_VALUE);
    fr0.SetVRegKind(0, PtFrame::RegisterKind::PRIMITIVE);

    // The local "a0" [2, 5) is not accessible at offset 1, the parameter is visible
    auto mapLocals = cache.GetLocals(fr0);
    ASSERT_TRUE(mapLocals.find("a0") != mapLocals.end());
    ASSERT_EQ(mapLocals.at("a0").GetAsU64(), ARGUMENT_VALUE);

    // The local "a0" [2, 5) is accessible at SHADOWED_SCOPE_OFFSET and shadows the parameter
    fr0.SetBytecodeOffset(SHADOWED_SCOPE_OFFSET);
    mapLocals = cache.GetLocals(fr0);
    ASSERT_EQ(mapLocals.at("a0").GetAsU64(), LOCAL_A0_VALUE);
}

TEST_F(DebugInfoCacheTest, GetSourceLocation)
{
    auto fr0 = TestFrame(methodFoo, 2U);  // offset 2, line 3 of function
    auto fr1 = TestFrame(methodFoo, 6U);  // offset 6, line 4 of function

    std::string_view disasm_file;
    std::string_view method_name;
    int32_t line_number = 0;

    cache.GetSourceLocation(fr0, disasm_file, method_name, line_number);
    ASSERT_NE(disasm_file.find(ASM_FILE_NAME), std::string::npos);
    ASSERT_EQ(method_name, "foo");
    ASSERT_EQ(line_number, 3U);

    cache.GetSourceLocation(fr1, disasm_file, method_name, line_number);
    ASSERT_NE(disasm_file.find(ASM_FILE_NAME), std::string::npos);
    ASSERT_EQ(method_name, "foo");
    ASSERT_EQ(line_number, 4U);

    auto set_locs = cache.GetContinueToLocations(disasm_file, {}, 4U);
    ASSERT_EQ(set_locs.size(), 2U);
    ASSERT_NE(set_locs.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 6U)), set_locs.end());
    ASSERT_NE(set_locs.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 5U)), set_locs.end());

    set_locs = cache.GetContinueToLocations(disasm_file, {}, 6U);
    ASSERT_EQ(set_locs.size(), 1);
    ASSERT_NE(set_locs.find(PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 10U)), set_locs.end());

    set_locs = cache.GetContinueToLocations(disasm_file, {}, 1);
    ASSERT_EQ(set_locs.size(), 0);

    auto valid_locs = cache.GetValidLineNumbers(disasm_file, {}, 0U, 100U, false);
    ASSERT_EQ(valid_locs.size(), 5U);

    ASSERT_NE(valid_locs.find(2U), valid_locs.end());
    ASSERT_NE(valid_locs.find(3U), valid_locs.end());
    ASSERT_NE(valid_locs.find(4U), valid_locs.end());
    ASSERT_NE(valid_locs.find(5U), valid_locs.end());
    ASSERT_NE(valid_locs.find(6U), valid_locs.end());

    auto s = cache.GetSourceCode(disasm_file);
    ASSERT_NE(s.find(".function i32 Test.foo(u64 a0, u64 a1)"), std::string::npos);

    s = cache.GetSourceCode("source.pa", ASM_FILE_NAME);
    ASSERT_TRUE(s.empty());

    SourceFileSet sets;
    auto breaks = cache.GetBreakpointLocations([](auto, [[maybe_unused]] auto) { return true; }, 4U, sets);
    ASSERT_EQ(breaks.size(), 1);
    ASSERT_EQ(sets.size(), 1);
    ASSERT_EQ(sets.begin()->first, disasm_file);

    ASSERT_NE(std::find(breaks.begin(), breaks.end(), PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), 5U)),
              breaks.end());
}

TEST_F(DebugInfoCacheTest, GetLocationLineNumber)
{
    auto line = [this](uint32_t offset) {
        return cache.GetLocationLineNumber(methodFoo, PtLocation(ASM_FILE_NAME, methodFoo->GetFileId(), offset));
    };

    ASSERT_EQ(line(0U), 2);   // offset 0, line 2 of function
    ASSERT_EQ(line(2U), 3);   // offset 2, line 3 of function
    ASSERT_EQ(line(6U), 4);   // offset 6, line 4 of function
    ASSERT_EQ(line(10U), 6);  // offset 10, line 6 of function

    panda_file::File::EntityId invalidFileId(0xDEADBEEFU);
    ASSERT_FALSE(cache.GetLocationLineNumber(methodFoo, PtLocation(ASM_FILE_NAME, invalidFileId, 2U)).has_value());
}

TEST_F(DebugInfoCacheTest, GetAsyncFrameSourceLocation)
{
    auto location = cache.GetAsyncFrameSourceLocation(ASM_FILE_NAME, methodFoo->GetFileId().GetOffset(), 2U);
    ASSERT_TRUE(location.has_value());
    ASSERT_NE(location->sourceFile.find(ASM_FILE_NAME), std::string::npos);
    ASSERT_EQ(location->lineNumber, 3U);

    ASSERT_FALSE(cache.GetAsyncFrameSourceLocation("missing.abc", methodFoo->GetFileId().GetOffset(), 2U).has_value());
    ASSERT_FALSE(cache.GetAsyncFrameSourceLocation(ASM_FILE_NAME, 0xDEADBEEFU, 2U).has_value());
}

TEST_F(DebugInfoCacheTest, SameSourceNameUsesPandaFileIdentity)
{
    auto firstSource = cache.GetSourceCode(SAME_SOURCE_FILE_NAME, SAME_FIRST_ASM_FILE_NAME);
    ASSERT_NE(firstSource.find("SameFirst.foo"), std::string::npos);

    auto secondSource = cache.GetSourceCode(SAME_SOURCE_FILE_NAME, SAME_SECOND_ASM_FILE_NAME);
    ASSERT_NE(secondSource.find("SameSecond.second"), std::string::npos);
    ASSERT_EQ(secondSource.find("SameFirst.foo"), std::string::npos);

    auto firstLines = cache.GetValidLineNumbers(SAME_SOURCE_FILE_NAME, SAME_FIRST_ASM_FILE_NAME, 0, 100, false);
    ASSERT_EQ(firstLines, (std::set<int32_t> {20, 21}));

    auto secondLines = cache.GetValidLineNumbers(SAME_SOURCE_FILE_NAME, SAME_SECOND_ASM_FILE_NAME, 0, 100, false);
    ASSERT_EQ(secondLines, (std::set<int32_t> {30, 31}));
}

}  // namespace ark::tooling::inspector::test

// NOLINTEND
