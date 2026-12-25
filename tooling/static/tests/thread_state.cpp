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

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "evaluation/evaluation_engine.h"
#include "include/object_header.h"
#include "include/runtime_options.h"
#include "include/typed_value.h"
#include "libarkbase/os/mutex.h"
#include "libarkfile/file.h"

#include "gtest/gtest.h"

#include "tooling/hybrid_step/hybrid_single_stepper.h"
#include "debugger/breakpoint.h"
#include "debugger/breakpoint_storage.h"
#include "debugger/conditional_breakpoint.h"
#include "debugger/thread_state.h"

// NOLINTBEGIN

namespace ark::tooling::inspector::test {
class MockEvaluationEngine final : public EvaluationEngine {
public:
    Expected<std::tuple<TypedValue, ObjectHeader *, std::string>, Error> EvaluateExpression(
        [[maybe_unused]] uint32_t frameNumber, [[maybe_unused]] const ExpressionWrapper &bytecode,
        [[maybe_unused]] Method **method) override
    {
        return std::make_tuple(TypedValue::Invalid(), static_cast<ObjectHeader *>(nullptr), std::string());
    }
};

class ThreadStateTest : public testing::Test {
    void SetUp()
    {
        state = std::make_unique<ThreadState>(mockEvaluationEngine_, bpStorage_);
    }

protected:
    MockEvaluationEngine mockEvaluationEngine_;
    BreakpointStorage bpStorage_;
    std::unique_ptr<ThreadState> state;
    PtLocation fake = PtLocation("", {}, 0, 1);
    PtLocation location0 = PtLocation("test.abc", panda_file::File::EntityId(1), 0, 1);
    PtLocation location1 = PtLocation("test.abc", panda_file::File::EntityId(1), 1, 2);
    PtLocation location2 = PtLocation("test.abc", panda_file::File::EntityId(1), 2, 3);
    PtLocation location3 = PtLocation("test.abc", panda_file::File::EntityId(1), 3, 4);
    const char *source = "/test.ets";
    const char *atsSource = "/test.ats";
    const char *nonUserFile = "/non-user-file.abc:4884";

    // Injects a resolved plain breakpoint at an exact location (white-box).
    BreakpointId AddPlainBreakpointAt(const PtLocation &location)
    {
        os::memory::WriteLockHolder lock(bpStorage_.lock_);
        auto id = bpStorage_.nextBreakpointId_++;
        auto breakpoint = std::make_unique<Breakpoint>(id, SourceFileFilter {}, 1, false);
        breakpoint->locations_.insert(location);
        breakpoint->resolved_ = true;  // NOLINT(readability-identifier-naming)
        bpStorage_.breakpointLocations_.emplace(location, id);
        bpStorage_.breakpointStorage_.emplace(id, std::move(breakpoint));
        return id;
    }

    // Injects a resolved conditional breakpoint at an exact location (white-box).
    BreakpointId AddConditionalBreakpointAt(const PtLocation &location, const std::string &condition)
    {
        os::memory::WriteLockHolder lock(bpStorage_.lock_);
        auto id = bpStorage_.nextBreakpointId_++;
        auto breakpoint = std::make_unique<ConditionalBreakpoint>(id, SourceFileFilter {}, 1, &condition);
        breakpoint->location_ = location;
        breakpoint->resolved_ = true;  // NOLINT(readability-identifier-naming)
        bpStorage_.breakpointLocations_.emplace(location, id);
        bpStorage_.breakpointStorage_.emplace(id, std::move(breakpoint));
        return id;
    }

    // Pauses the thread at the given location via the PAUSE step kind.
    void PauseAt(const PtLocation &location)
    {
        state->Pause();
        state->OnSingleStep(location, source);
        ASSERT_TRUE(state->IsPaused());
    }

    // White-box accessors. TEST_F bodies are members of generated subclasses, so they
    // cannot use the friendship granted to ThreadStateTest directly; these helpers can.
    bool HasRecheckLocation() const
    {
        return state->recheckLocation_.has_value();
    }

    bool SnapshotHadPlainBp() const
    {
        return state->pausedLocHadPlainBp_;
    }
};

TEST_F(ThreadStateTest, FrameEventsDuringResumeModes)
{
    auto checkPassive = [this]() {
        EXPECT_FALSE(state->OnMethodEntry());
        state->OnFramePop();
        EXPECT_FALSE(state->IsPaused());
    };
    state->Reset();
    checkPassive();
    state->OnSingleStep(location0, source);
    EXPECT_FALSE(state->IsPaused());
    state->Continue();
    checkPassive();
    state->ContinueTo({location1});
    checkPassive();
    state->Pause();
    checkPassive();
    state->OnSingleStep(location0, source);
    EXPECT_TRUE(state->IsPaused());
    state->Pause();
    state->StepInto({});
    checkPassive();
    state->OnSingleStep(location1, nonUserFile);
    EXPECT_FALSE(state->IsPaused());
    state->Continue();
}

TEST_F(ThreadStateTest, NestedMethodsOnlyArmOneFramePop)
{
    PauseAt(location0);
    state->StepOver({});
    EXPECT_TRUE(state->OnMethodEntry());
    EXPECT_FALSE(state->OnMethodEntry());
    state->OnFramePop();
    state->OnSingleStep(location1, source);
    EXPECT_TRUE(state->IsPaused());
    state->StepOut();
    EXPECT_FALSE(state->OnMethodEntry());
    state->OnFramePop();
    state->OnSingleStep(location2, source);
    EXPECT_TRUE(state->IsPaused());
    state->Continue();
}

TEST_F(ThreadStateTest, SkipPausesSuppressesBreakpointsExceptionsAndPauseCommand)
{
    state->Continue();
    AddPlainBreakpointAt(location1);
    state->SetPauseOnExceptions(PauseOnExceptionsState::ALL);
    state->SetSkipAllPauses(true);
    state->Pause();
    state->OnException(true);
    EXPECT_FALSE(state->IsPaused());
    state->OnSingleStep(location1, source);
    EXPECT_FALSE(state->IsPaused());
    state->SetSkipAllPauses(false);
    state->OnSingleStep(location1, source);
    EXPECT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, DynamicStepPausesOnlyOnce)
{
    auto &stepper = HybridSingleStepper::GetInstance();
    state->Continue();
    stepper.SetHybridSingleStepFlag(HybridStepDirection::DYNAMIC_TO_STATIC, true);
    state->OnSingleStep(location0, source);
    EXPECT_TRUE(state->IsPaused());
    EXPECT_FALSE(state->IsPausedByBreakOnStart());
    EXPECT_FALSE(stepper.GetHybridSingleStepFlag(HybridStepDirection::DYNAMIC_TO_STATIC));
    state->Continue();
    state->OnSingleStep(location1, source);
    EXPECT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, BreakOnStart)
{
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(fake, source);
    ASSERT_FALSE(state->IsPaused());

    state->BreakOnStart();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, PauseAndContinue)
{
    state->Pause();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());
    state->Continue();
    state->OnSingleStep(fake, source);
    ASSERT_FALSE(state->IsPaused());

    state->Pause();
    ASSERT_FALSE(state->IsPaused());
    state->Continue();
    state->OnSingleStep(fake, source);
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepInto)
{
    state->Pause();
    state->OnSingleStep(fake, source);

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    locs.insert(location2);

    ASSERT_TRUE(state->IsPaused());
    state->StepInto(locs);
    state->OnSingleStep(location2, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location3, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepIntoWithFiltering)
{
    // break on start
    state->BreakOnStart();
    state->Pause();
    // testing non-user file
    state->OnSingleStep(fake, nonUserFile);
    ASSERT_TRUE(state->IsPaused());

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    locs.insert(location2);
    locs.insert(location3);

    // paused again
    state->Continue();
    state->Pause();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());

    // skip 2 pos and paused on location 0
    state->StepInto(locs);
    state->OnSingleStep(location2, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location3, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location0, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepIntoPausesOnAtsSource)
{
    state->Pause();
    state->OnSingleStep(fake, atsSource);
    ASSERT_TRUE(state->IsPaused());

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    locs.insert(location2);

    state->StepInto(locs);
    state->OnSingleStep(location2, atsSource);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location3, atsSource);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, ContinueTo)
{
    state->Pause();
    state->OnSingleStep(fake, source);

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    locs.insert(location2);

    ASSERT_TRUE(state->IsPaused());
    state->ContinueTo(locs);
    state->OnSingleStep(location0, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location1, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepOut)
{
    state->Pause();
    state->OnSingleStep(fake, source);

    ASSERT_TRUE(state->IsPaused());
    state->StepOut();
    state->OnSingleStep(location0, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location1, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnSingleStep(location2, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnFramePop();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepOver)
{
    state->Pause();
    state->OnSingleStep(fake, source);

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    locs.insert(location2);

    ASSERT_TRUE(state->IsPaused());
    state->StepOver(locs);
    state->OnSingleStep(location1, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnMethodEntry();
    state->OnSingleStep(fake, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnFramePop();
    state->OnSingleStep(location2, source);
    ASSERT_FALSE(state->IsPaused());
    state->OnFramePop();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, OnException)
{
    ASSERT_FALSE(state->IsPaused());

    state->SetPauseOnExceptions(PauseOnExceptionsState::NONE);
    state->OnException(false);
    ASSERT_FALSE(state->IsPaused());
    state->OnException(true);
    ASSERT_FALSE(state->IsPaused());

    state->SetPauseOnExceptions(PauseOnExceptionsState::CAUGHT);
    state->OnException(true);
    ASSERT_FALSE(state->IsPaused());
    state->OnException(false);
    ASSERT_TRUE(state->IsPaused());
    state->Continue();
    ASSERT_FALSE(state->IsPaused());

    state->SetPauseOnExceptions(PauseOnExceptionsState::UNCAUGHT);
    state->OnException(false);
    ASSERT_FALSE(state->IsPaused());
    state->OnException(true);
    ASSERT_TRUE(state->IsPaused());
    state->Continue();
    ASSERT_FALSE(state->IsPaused());

    state->SetPauseOnExceptions(PauseOnExceptionsState::ALL);
    state->OnException(false);
    ASSERT_TRUE(state->IsPaused());
    state->Continue();
    ASSERT_FALSE(state->IsPaused());
    state->OnException(true);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, OnSingleStepPausesOnNonPositiveLineNumber)
{
    PtLocation skipLocation = PtLocation("test.abc", panda_file::File::EntityId(1), 0, SKIP_LINE_NUMBER);
    PtLocation unknownLocation = PtLocation("test.abc", panda_file::File::EntityId(1), 0, UNKNOWN_LINE_NUMBER);

    state->Pause();
    state->OnSingleStep(skipLocation, source);
    ASSERT_TRUE(state->IsPaused());

    state->Continue();
    state->Pause();
    state->OnSingleStep(unknownLocation, source);
    ASSERT_TRUE(state->IsPaused());

    state->Continue();
    state->BreakOnStart();
    state->OnSingleStep(unknownLocation, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, UpdateLineNumberIgnoresSkipLineNumber)
{
    state->Pause();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);
    state->StepInto(locs);

    constexpr int32_t SOURCE_LINE = 5;
    PtLocation location1Line5 = PtLocation("test.abc", panda_file::File::EntityId(1), 1, SOURCE_LINE);
    PtLocation cctorSkipLine = PtLocation("test.abc", panda_file::File::EntityId(1), 0, SKIP_LINE_NUMBER);
    PtLocation location2Line5 = PtLocation("test.abc", panda_file::File::EntityId(1), 2, SOURCE_LINE);

    // Step onto line 5 (in stepLocations_): keeps stepping and records lastLineNumber_ = 5.
    state->OnSingleStep(location1Line5, source);
    ASSERT_FALSE(state->IsPaused());

    // The static cctor step carries SKIP_LINE_NUMBER and stays in stepLocations_, so it keeps
    // stepping; the guard keeps lastLineNumber_ = 5 instead of overwriting it with SKIP_LINE_NUMBER.
    locs.insert(cctorSkipLine);
    state->StepInto(locs);
    state->OnSingleStep(cctorSkipLine, source);
    ASSERT_FALSE(state->IsPaused());

    // Returning to the same source line (dynamic->static->dynamic round trip) is still
    // suppressed by the same-line guard, even outside stepLocations_.
    state->OnSingleStep(location2Line5, source);
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, StepIntoDoesNotPauseOnSameLineNumber)
{
    state->Pause();
    state->OnSingleStep(fake, source);

    std::unordered_set<PtLocation, HashLocation> locs;
    locs.insert(location1);

    ASSERT_TRUE(state->IsPaused());
    state->StepInto(locs);

    PtLocation location1Line5 = PtLocation("test.abc", panda_file::File::EntityId(1), 1, 5);
    PtLocation location2Line5 = PtLocation("test.abc", panda_file::File::EntityId(1), 2, 5);
    PtLocation location2Line6 = PtLocation("test.abc", panda_file::File::EntityId(1), 2, 6);

    // Stepping to location1 (in stepLocations_) on line 5 does not pause, but records
    // lastLineNumber_ = 5.
    state->OnSingleStep(location1Line5, source);
    ASSERT_FALSE(state->IsPaused());

    // A subsequent step to another location still on line 5 is suppressed by the same-line guard.
    state->OnSingleStep(location2Line5, source);
    ASSERT_FALSE(state->IsPaused());

    // A step onto a different line (6) re-enables pausing (location2 not in stepLocations_).
    state->OnSingleStep(location2Line6, source);
    ASSERT_TRUE(state->IsPaused());
}

TEST_F(ThreadStateTest, HasPlainBreakpointAtReturnsTrueForPlainBreakpoint)
{
    AddPlainBreakpointAt(location0);
    EXPECT_TRUE(bpStorage_.HasPlainBreakpointAt(location0));
    EXPECT_FALSE(bpStorage_.HasPlainBreakpointAt(location1));
}

TEST_F(ThreadStateTest, HasPlainBreakpointAtReturnsFalseForConditionalBreakpoint)
{
    AddConditionalBreakpointAt(location0, "true");
    EXPECT_FALSE(bpStorage_.HasPlainBreakpointAt(location0));
}

TEST_F(ThreadStateTest, HasPlainBreakpointAtReturnsFalseWhenBreakpointsInactive)
{
    AddPlainBreakpointAt(location0);
    bpStorage_.SetBreakpointsActive(false);
    EXPECT_FALSE(bpStorage_.HasPlainBreakpointAt(location0));
    bpStorage_.SetBreakpointsActive(true);
    EXPECT_TRUE(bpStorage_.HasPlainBreakpointAt(location0));
}

TEST_F(ThreadStateTest, HasPlainBreakpointAtIgnoreActiveReturnsTrueWhenInactive)
{
    AddPlainBreakpointAt(location0);
    bpStorage_.SetBreakpointsActive(false);
    EXPECT_TRUE(bpStorage_.HasPlainBreakpointAt(location0, true));
    EXPECT_FALSE(bpStorage_.HasPlainBreakpointAt(location0, false));
    bpStorage_.SetBreakpointsActive(true);
}

TEST_F(ThreadStateTest, TryContinueResumesWhenNoBreakpointAtPausedLocation)
{
    PauseAt(location0);
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, TryContinueDoesNotSwallowWhenPlainBreakpointExistedBeforePause)
{
    AddPlainBreakpointAt(location0);
    PauseAt(location0);  // pauses via HandleBreakpointHit, snapshot records hadPlainBp = true
    ASSERT_EQ(state->GetPauseReason(), PauseReason::OTHER);

    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, TryContinueSwallowIsOneShotAndRecoversOnNewPauseCycle)
{
    PauseAt(location0);
    auto id = AddPlainBreakpointAt(location0);
    ASSERT_FALSE(state->TryContinue());
    // Breakpoint still present: not swallowed a second time.
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());

    // New pause cycle without breakpoints restores the recheck capability.
    bpStorage_.RemoveBreakpoint(id);
    PauseAt(location0);
    AddPlainBreakpointAt(location0);
    ASSERT_FALSE(state->TryContinue());
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, TryContinueDoesNotSwallowForConditionalBreakpoint)
{
    PauseAt(location0);
    AddConditionalBreakpointAt(location0, "true");
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
}

TEST_F(ThreadStateTest, TryContinueDoesNotSwallowWhenSkipAllPauses)
{
    PauseAt(location0);
    AddPlainBreakpointAt(location0);
    state->SetSkipAllPauses(true);
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
    state->SetSkipAllPauses(false);
}

TEST_F(ThreadStateTest, TryContinueDoesNotSwallowWhenBreakpointsInactive)
{
    PauseAt(location0);
    AddPlainBreakpointAt(location0);
    bpStorage_.SetBreakpointsActive(false);
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
    bpStorage_.SetBreakpointsActive(true);
}

TEST_F(ThreadStateTest, ResetAndResumeMethodsClearPausedLocation)
{
    PauseAt(location0);
    AddPlainBreakpointAt(location0);
    ASSERT_TRUE(HasRecheckLocation());
    state->Reset();
    ASSERT_FALSE(HasRecheckLocation());
    ASSERT_FALSE(SnapshotHadPlainBp());
    // No swallow after Reset even with a matching breakpoint registered.
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());

    std::unordered_set<PtLocation, HashLocation> locs = {location2};
    PauseAt(location1);
    ASSERT_TRUE(HasRecheckLocation());
    state->ContinueTo(locs);
    ASSERT_FALSE(HasRecheckLocation());

    PauseAt(location1);
    state->StepInto(locs);
    ASSERT_FALSE(HasRecheckLocation());

    PauseAt(location1);
    state->StepOver(locs);
    ASSERT_FALSE(HasRecheckLocation());

    PauseAt(location1);
    state->StepOut();
    ASSERT_FALSE(HasRecheckLocation());

    PauseAt(location1);
    state->Continue();
    ASSERT_FALSE(HasRecheckLocation());
}

TEST_F(ThreadStateTest, PureBreakOnStartPauseSetsRoutingFlag)
{
    state->BreakOnStart();
    state->OnSingleStep(fake, source);
    ASSERT_TRUE(state->IsPaused());
    ASSERT_TRUE(state->IsPausedByBreakOnStart());
}

TEST_F(ThreadStateTest, BreakOnStartCollisionBranchIsNotBreakOnStartPause)
{
    AddPlainBreakpointAt(location0);
    state->BreakOnStart();
    state->OnSingleStep(location0, source);
    ASSERT_TRUE(state->IsPaused());
    ASSERT_EQ(state->GetPauseReason(), PauseReason::OTHER);
    ASSERT_FALSE(state->IsPausedByBreakOnStart());
}

TEST_F(ThreadStateTest, SwallowedResumeKeepsBreakOnStartRouting)
{
    state->BreakOnStart();
    state->OnSingleStep(location0, source);
    ASSERT_TRUE(state->IsPaused());
    ASSERT_EQ(state->GetPauseReason(), PauseReason::BREAK_ON_START);
    ASSERT_TRUE(state->IsPausedByBreakOnStart());

    AddPlainBreakpointAt(location0);

    ASSERT_FALSE(state->TryContinue());
    ASSERT_TRUE(state->IsPaused());
    ASSERT_EQ(state->GetPauseReason(), PauseReason::OTHER);
    ASSERT_TRUE(state->IsPausedByBreakOnStart());

    // Second continue actually resumes and clears the routing flag.
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
    ASSERT_FALSE(state->IsPausedByBreakOnStart());
}

TEST_F(ThreadStateTest, StepIntoTakesPrecedenceOverBreakOnStart)
{
    PauseAt(location0);
    state->StepInto({});
    state->BreakOnStart();
    state->OnSingleStep(location1, source);
    ASSERT_TRUE(state->IsPaused());
    EXPECT_FALSE(state->IsPausedByBreakOnStart());
    state->Continue();
}

TEST_F(ThreadStateTest, PauseStepIsNotBreakOnStartPause)
{
    PauseAt(location0);
    ASSERT_TRUE(state->IsPaused());
    ASSERT_FALSE(state->IsPausedByBreakOnStart());
}

TEST_F(ThreadStateTest, ResetClearsBreakOnStartRouting)
{
    state->BreakOnStart();
    state->OnSingleStep(location0, source);
    ASSERT_TRUE(state->IsPausedByBreakOnStart());
    state->Reset();
    ASSERT_FALSE(state->IsPausedByBreakOnStart());
}

TEST_F(ThreadStateTest, SnapshotIgnoresActiveSwitchForPreExistingBreakpoint)
{
    AddPlainBreakpointAt(location0);
    bpStorage_.SetBreakpointsActive(false);
    PauseAt(location0);
    ASSERT_TRUE(SnapshotHadPlainBp());

    bpStorage_.SetBreakpointsActive(true);
    ASSERT_TRUE(state->TryContinue());
    ASSERT_FALSE(state->IsPaused());
}

}  // namespace ark::tooling::inspector::test

// NOLINTEND
