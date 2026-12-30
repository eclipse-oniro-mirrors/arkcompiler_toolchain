/**
 * Copyright (c) 2022-2026 Huawei Device Co., Ltd.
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

#include "inspector.h"

#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "include/method.h"

#include "debugger/breakpoint.h"
#include "debugger/object_repository.h"
#include "libarkbase/macros.h"
#include "libarkbase/os/mutex.h"
#include "include/runtime.h"
#include "libarkbase/utils/json_builder.h"
#include "libarkbase/utils/logger.h"
#include "plugins/ets/runtime/interop_js/tooling/internal_api.h"
#include "types/scope.h"

#include "error.h"
#include "evaluation/base64.h"
#include "source_file.h"
#include "tooling/sampler/samples_record.h"
#include "tooling/inspector/debugger_arkapi.h"
#include "types/remote_object.h"
#include "types/scope.h"
#include "plugins/ets/hprof/heap_profiler.h"
#include "plugins/ets/runtime/ani/ani.h"
#include "plugins/ets/runtime/ets_vm.h"
#if defined(ENABLE_DUMP_IN_FAULTLOG)
#include "faultloggerd_client.h"
#endif

using namespace std::placeholders;  // NOLINT(google-build-using-namespace)

namespace ark::tooling::inspector {
static void LogDebuggerNotPaused(std::string_view methodName)
{
    LOG(WARNING, DEBUGGER) << "Inspector method '" << methodName << "' must be called on pause";
}

// Helper function to convert UnifiedScope::Type to static Scope::Type
static Scope::Type ConvertUnifiedScopeType(panda::tooling::hybrid_step::UnifiedScope::Type unifiedType)
{
    switch (unifiedType) {
        case panda::tooling::hybrid_step::UnifiedScope::Type::GLOBAL:
            return Scope::Type::GLOBAL;
        case panda::tooling::hybrid_step::UnifiedScope::Type::LOCAL:
        case panda::tooling::hybrid_step::UnifiedScope::Type::CLOSURE:
        case panda::tooling::hybrid_step::UnifiedScope::Type::WITH:
        case panda::tooling::hybrid_step::UnifiedScope::Type::CATCH:
        case panda::tooling::hybrid_step::UnifiedScope::Type::BLOCK:
        case panda::tooling::hybrid_step::UnifiedScope::Type::MODULE:
        default:
            return Scope::Type::LOCAL;
    }
}

// Helper function to convert UnifiedRemoteObject to static RemoteObject
static RemoteObject ConvertFromUnifiedRemoteObject(const panda::tooling::hybrid_step::UnifiedRemoteObject &unifiedObj)
{
    using namespace panda::tooling::hybrid_step;

    switch (unifiedObj.type) {
        case UnifiedRemoteObject::Type::UNDEFINED:
            return RemoteObject::Undefined();
        case UnifiedRemoteObject::Type::NULL_VALUE:
            return RemoteObject::Null();
        case UnifiedRemoteObject::Type::BOOLEAN:
            if (unifiedObj.booleanValue.has_value()) {
                return RemoteObject::Boolean(unifiedObj.booleanValue.value());
            }
            return RemoteObject::Boolean(false);
        case UnifiedRemoteObject::Type::NUMBER:
            if (unifiedObj.numberValue.has_value()) {
                return RemoteObject::Number(unifiedObj.numberValue.value());
            }
            return RemoteObject::Number(0);
        case UnifiedRemoteObject::Type::STRING:
            if (unifiedObj.stringValue.has_value()) {
                return RemoteObject::String(unifiedObj.stringValue.value());
            }
            return RemoteObject::String("");
        case UnifiedRemoteObject::Type::OBJECT:
            return RemoteObject::Object(unifiedObj.className.empty() ? "Object" : unifiedObj.className,
                                        unifiedObj.objectId.has_value()
                                            ? std::optional<RemoteObjectId>(unifiedObj.objectId.value())
                                            : std::nullopt,
                                        unifiedObj.description);
        case UnifiedRemoteObject::Type::FUNCTION:
            return RemoteObject::Function(unifiedObj.className.empty() ? "Function" : unifiedObj.className,
                                          "",  // function name - not available in UnifiedRemoteObject
                                          0,   // length - not available in UnifiedRemoteObject
                                          unifiedObj.objectId.has_value()
                                              ? std::optional<RemoteObjectId>(unifiedObj.objectId.value())
                                              : std::nullopt);
        case UnifiedRemoteObject::Type::ARRAY:
            return RemoteObject::Array(unifiedObj.className.empty() ? "Array" : unifiedObj.className,
                                       0,  // length - not available in UnifiedRemoteObject
                                       unifiedObj.objectId.has_value()
                                           ? std::optional<RemoteObjectId>(unifiedObj.objectId.value())
                                           : std::nullopt);
        default:
            return RemoteObject::Undefined();
    }
}


Inspector::Inspector(Server &server, DebugInterface &debugger)
    : inspectorServer_(server), debugger_(debugger)
{
    if (!HandleError(debugger_.RegisterHooks(this))) {
        return;
    }

    // acquire lock to later release it either in `OnOpen` or `OnFail` callbacks
    inspectorServer_.OnValidate([this]() NO_THREAD_SAFETY_ANALYSIS {
        ASSERT(!connecting_);  // NOLINT(bugprone-lambda-function-name)
        debuggerEventsLock_.WriteLock();
        connecting_ = true;
    });
    inspectorServer_.OnOpen([this]() NO_THREAD_SAFETY_ANALYSIS {
        ASSERT(connecting_);  // NOLINT(bugprone-lambda-function-name)
        connecting_ = false;
        debuggerEventsLock_.Unlock();
    });
    inspectorServer_.OnFail([this]() NO_THREAD_SAFETY_ANALYSIS {
        if (connecting_) {
            connecting_ = false;
            debuggerEventsLock_.Unlock();
        }
    });

    // Register static frame provider with hybrid step coordinator
    panda::tooling::hybrid_step::FrameInfoExtractor::Get().RegisterProvider(
        true,  // isStaticFrame
        nullptr, std::make_unique<StaticFrameProvider>(debugInfoCache_));

    RegisterMethodHandlers();
}

Inspector::~Inspector()
{
    // Current implementation destroys `Inspector` after server connection is closed,
    // hence no need to notify client
    inspectorServer_.Kill();
    HandleError(debugger_.UnregisterHooks());
}

void Inspector::CollectModules()
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);
    Runtime::GetCurrent()->GetClassLinker()->EnumeratePandaFiles([this](auto &file) {
        debugInfoCache_.AddPandaFile(file);
        // Do not call server, cause no connection at this stage
        return true;
    });
}

void Inspector::Run(const std::string &msg)
{
    inspectorServer_.Run(msg);
}

void Inspector::Stop()
{
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
}

void Inspector::ConsoleCall(PtThread thread, ConsoleCallType type, uint64_t timestamp,
                            const PandaVector<TypedValue> &arguments)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        inspectorServer_.CallRuntimeConsoleApiCalled(thread, type, timestamp,
                                                     debuggableThread->OnConsoleCall(arguments));
    }
}

// CC-OFFNXT(G.FUN.01-CPP) Decreasing the number of arguments will decrease the clarity of the code.
void Inspector::Exception(PtThread thread, Method * /* method */, const PtLocation & /* location */,
                          ObjectHeader * /* exception */, Method * /* catch_method */, const PtLocation &catchLocation)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        debuggableThread->OnException(catchLocation.GetBytecodeOffset() == panda_file::INVALID_OFFSET);
    }
}

void Inspector::FramePop(PtThread thread, Method * /* method */, bool /* was_popped_by_exception */)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        debuggableThread->OnFramePop();
    }
}

void Inspector::MethodEntry(PtThread thread, Method *method)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    auto *debuggableThread = GetDebuggableThread(thread);
    auto stack = StackWalker::Create(thread.GetManagedThread());
    if (stack.IsCFrame()) {
        return;
    }
    if (debuggableThread == nullptr) {
        return;
    }

    // Check if this source file has triggered BREAK_ON_START (shared across all threads)
    auto sourceFile = debugInfoCache_.GetUserSourceFile(method);
    if (sourceFile != nullptr) {
        std::string_view file = sourceFile;
        if (sourceFiles_.find(file) == sourceFiles_.end()) {
            os::memory::LockHolder sourceFilesLock(sourceFilesMutex_);
            sourceFiles_.emplace(file, true);
            if (IsArkTsSourceFile(file) && !debuggableThread->IsEvaluating()) {
                debuggableThread->BreakOnStart();
            }
        }
    }

    if (debuggableThread->OnMethodEntry()) {
        HandleError(debugger_.NotifyFramePop(thread, 0));
    }
}

void Inspector::SourceNameInsert(const panda_file::DebugInfoExtractor *extractor, std::string_view scriptIdentity)
{
    const auto &methodList = extractor->GetMethodIdList();
    std::unordered_set<std::string> sourceNames;
    for (const auto &method : methodList) {
        sourceNames.insert(extractor->GetSourceFile(method));
    }
    for (const auto &sourceName : sourceNames) {
        // Get src file name
        auto [scriptId, isNew] = inspectorServer_.GetSourceManager().GetScriptId(sourceName, scriptIdentity);
        inspectorServer_.CallDebuggerScriptParsed(scriptId, sourceName);
    }
}

void Inspector::LoadModule(std::string_view fileName)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    Runtime::GetCurrent()->GetClassLinker()->EnumeratePandaFiles(
        [this, fileName](auto &file) {
            if (file.GetFilename() == fileName) {
                debugInfoCache_.AddPandaFile(file, true);
            }

            return true;
        },
        !fileName.empty());
}

void Inspector::ResolveBreakpoints(const panda_file::File &file, const panda_file::DebugInfoExtractor *debugInfo)
{
    breakpointStorage_.ResolveBreakpoints(file, debugInfo);
}

bool Inspector::NeedSkippedForSingleStep(Method *method)
{
    auto methodName = std::string(utf::Mutf8AsCString(method->GetName().data));
    auto className = std::string(utf::Mutf8AsCString(method->GetClassName().data));
    // NOTE: skip class constructor for ETSGLOBAL and constructor for UI component
    if ((methodName == "<cctor>" && className.find("ETSGLOBAL") != std::string::npos) ||
        (methodName == "<ctor>" && className.find("__EntryWrapper") != std::string::npos)) {
        return true;
    }
    // NOTE: skip lambda-lambda-invoke_X function for any singleStep operation
    if (methodName == "<ctor>" && className.find("lambda-lambda_invoke") != std::string::npos) {
        LOG(DEBUG, DEBUGGER) << "Skipping SingleStep of methodName: " << methodName << " className: " << className;
        return true;
    }

    return false;
}

void Inspector::SingleStep(PtThread thread, Method *method, const PtLocation &location)
{
    os::memory::ReadLockHolder lock(debuggerEventsLock_);

    auto sourceFile = debugInfoCache_.GetUserSourceFile(method);
    // NOTE(fangting, #IC98Z2): etsstdlib.ets / etsstdlib.ats should not call loadModule in pytest.
    if ((sourceFile == nullptr) || (strcmp(sourceFile, "etsstdlib.ets") == 0) ||
        (strcmp(sourceFile, "etsstdlib.ats") == 0)) {
        return;
    }

    std::string_view file = sourceFile;
    // Skip single step if not loaded file
    if (sourceFiles_.find(file) == sourceFiles_.end()) {
        return;
    }
    // if need break on start on this file, set the flag to false
    // and go on the single step
    if (sourceFiles_[file]) {
        os::memory::LockHolder sourceFilesLock(sourceFilesMutex_);
        sourceFiles_[file] = false;
    } else {
        // if need to skip in special cases, skip it.
        if (NeedSkippedForSingleStep(method)) {
            return;
        }
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        auto lineNumberOpt = debugInfoCache_.GetLocationLineNumber(method, location);
        PtLocation locationWithLineNumber(location.GetPandaFile(), location.GetMethodId(),
                                          location.GetBytecodeOffset(), lineNumberOpt.value_or(SKIP_LINE_NUMBER));
        debuggableThread->OnSingleStep(locationWithLineNumber, sourceFile);
    }
}

void Inspector::ThreadStart(PtThread thread)
{
    os::memory::WriteLockHolder lock(debuggerEventsLock_);

    if (thread != PtThread::NONE) {
        inspectorServer_.CallTargetAttachedToTarget(thread);  // IDE not adjusted
    }

    // NOLINTBEGIN(modernize-avoid-bind)
    auto callbacks = DebuggableThread::SuspensionCallbacks {
        [](auto &, auto &, auto) {},
        std::bind(&Inspector::DebuggableThreadPostSuspend, this, thread, _1, _2, _3, _4),
        [this]() NO_THREAD_SAFETY_ANALYSIS { debuggerEventsLock_.Unlock(); },
        [this]() NO_THREAD_SAFETY_ANALYSIS { debuggerEventsLock_.ReadLock(); },
        []() {},
        [this, thread]() { inspectorServer_.CallDebuggerResumed(thread); }};
    // NOLINTEND(modernize-avoid-bind)
    auto [it, inserted] = threads_.emplace(
        std::piecewise_construct, std::forward_as_tuple(thread),
        std::forward_as_tuple(thread.GetManagedThread(), &debugger_, std::move(callbacks), breakpointStorage_));
    (void)inserted;
    ASSERT(inserted);
}

void Inspector::ThreadEnd(PtThread thread)
{
    os::memory::WriteLockHolder lock(debuggerEventsLock_);

    if (thread != PtThread::NONE) {
        inspectorServer_.CallTargetDetachedFromTarget(thread);
    }

    [[maybe_unused]] auto erased = threads_.erase(thread);
    ASSERT(erased == 1);
}

void Inspector::PauseOtherThreads(PtThread thread)
{
    auto threadId = thread.GetId();
    for (auto &[threadTmp, dbgThread] : threads_) {
        if (threadTmp.GetId() == threadId) {
            continue;
        }
        dbgThread.Pause();
    }
}

void Inspector::VmDeath()
{
    os::memory::WriteLockHolder lock(vmDeathLock_);

    ASSERT(!isVmDead_);
    isVmDead_ = true;

    NotifyExecutionEnded();
}

void Inspector::RuntimeEnable(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    inspectorServer_.CallRuntimeExecutionContextCreated(thread);
}

void Inspector::RunIfWaitingForDebugger(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        debuggableThread->Touch();
    }

    os::memory::LockHolder<os::memory::Mutex> lockHolder(waitDebuggerMutex_);
    waitDebuggerCond_.Signal();
}

// For Hybrid it was not used, instead it use 1.0 waitForDebugger
void Inspector::WaitForDebugger()
{
    os::memory::LockHolder<os::memory::Mutex> lock(waitDebuggerMutex_);
    waitDebuggerCond_.Wait(&waitDebuggerMutex_);
}

void Inspector::Pause(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    (void)thread;

    for (auto &[_, dbgThread] : threads_) {
        dbgThread.Pause();
    }
}

void Inspector::Continue(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if ((debuggableThread != nullptr) && debuggableThread->IsPausedByBreakOnStart()) {
        for (auto &[ptThread, dbgThread] : threads_) {
            if (&dbgThread != debuggableThread && dbgThread.IsPausedByBreakPoint()) {
                LOG(INFO, DEBUGGER) << "other debuggableThread is paused by breakpoint";
                return;
            }
        }
        debuggableThread->Continue();
        return;
    }

    for (auto &[_, dbgThread] : threads_) {
        dbgThread.Continue();
    }
}

void Inspector::SetBreakpointsActive([[maybe_unused]] PtThread thread, bool active)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    breakpointStorage_.SetBreakpointsActive(active);
}

void Inspector::SetSkipAllPauses(PtThread thread, bool skip)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        debuggableThread->SetSkipAllPauses(skip);
    }
}

void Inspector::SetMixedDebugEnabled(bool mixedDebugEnabled)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    mixedDebugEnabled_.store(mixedDebugEnabled, std::memory_order_relaxed);
}

std::set<int32_t> Inspector::GetPossibleBreakpoints(std::string_view sourceFile, std::string_view scriptIdentity,
                                                    int32_t startLine, int32_t endLine, bool restrictToFunction)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return {};
    }

    return debugInfoCache_.GetValidLineNumbers(sourceFile, scriptIdentity, startLine, endLine, restrictToFunction);
}

std::optional<BreakpointId> Inspector::SetBreakpoint([[maybe_unused]] PtThread thread,
                                                     SourceFileFilter &&sourceFilesFilter, int32_t lineNumber,
                                                     SourceFileSet &sourceFiles, const std::string *condition)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return {};
    }

    std::string optBytecode;
    if (condition != nullptr) {
        if (condition->empty()) {
            // Some debugger clients send empty condition by default
            condition = nullptr;
        } else {
            Base64Decoder::Decode(*condition, optBytecode);
            condition = &optBytecode;
        }
    }

    return breakpointStorage_.SetBreakpoint(std::move(sourceFilesFilter), lineNumber, sourceFiles, condition,
                                            debugInfoCache_);
}

void Inspector::RemoveBreakpoint([[maybe_unused]] PtThread thread, BreakpointId id)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    breakpointStorage_.RemoveBreakpoint(id);
}

void Inspector::RemoveBreakpointsByUrl(PtThread thread, const char *url,
                                       [[maybe_unused]] const SourceFileFilter &sourceFilesFilter)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    if (url == nullptr || strlen(url) == 0) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread == nullptr) {
        return;
    }

    breakpointStorage_.RemoveBreakpoints([this, url](const auto &loc) {
        const auto *debugInfo = debugInfoCache_.GetDebugInfoByFilename(loc.GetPandaFile());
        if (debugInfo == nullptr) {
            return false;
        }
        const char *sourceFile = debugInfo->GetSourceFile(loc.GetMethodId());
        return sourceFile != nullptr && std::strcmp(sourceFile, url) == 0;
    });
}

void Inspector::SetPauseOnExceptions(PtThread thread, PauseOnExceptionsState state)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        debuggableThread->SetPauseOnExceptions(state);
    }
}

void Inspector::StepInto(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        if (UNLIKELY(!debuggableThread->IsPaused())) {
            LogDebuggerNotPaused("stepInto");
            return;
        }

        auto frame = debugger_.GetCurrentFrame(thread);
        if (!frame) {
            HandleError(frame.Error());
            return;
        }

        debuggableThread->StepInto(debugInfoCache_.GetCurrentLineLocations(*frame.Value()));
    }
}

void Inspector::StepOver(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        if (UNLIKELY(!debuggableThread->IsPaused())) {
            LogDebuggerNotPaused("stepOver");
            return;
        }

        auto frame = debugger_.GetCurrentFrame(thread);
        if (!frame) {
            HandleError(frame.Error());
            return;
        }

        debuggableThread->StepOver(debugInfoCache_.GetCurrentLineLocations(*frame.Value()));
    }
}

void Inspector::StepOut(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        if (UNLIKELY(!debuggableThread->IsPaused())) {
            LogDebuggerNotPaused("stepOut");
            return;
        }

        HandleError(debugger_.NotifyFramePop(thread, 0));
        debuggableThread->StepOut();
    }
}

void Inspector::ContinueToLocation(PtThread thread, std::string_view sourceFile, std::string_view scriptIdentity,
                                   int32_t lineNumber)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        if (UNLIKELY(!debuggableThread->IsPaused())) {
            LogDebuggerNotPaused("continueToLocation");
            return;
        }

        debuggableThread->ContinueTo(debugInfoCache_.GetContinueToLocations(sourceFile, scriptIdentity, lineNumber));
    }
}

void Inspector::RestartFrame(PtThread thread, FrameId frameId)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        if (UNLIKELY(!debuggableThread->IsPaused())) {
            LogDebuggerNotPaused("restartFrame");
            return;
        }

        if (auto error = debugger_.RestartFrame(thread, frameId)) {
            HandleError(*error);
            return;
        }

        debuggableThread->StepInto({});
    }
}

std::vector<PropertyDescriptor> Inspector::GetProperties(PtThread thread, RemoteObjectId objectId, bool generatePreview)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return {};
    }

    std::optional<std::vector<PropertyDescriptor>> properties;

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread != nullptr) {
        bool requestOk = debuggableThread->RequestToObjectRepository(
            [objectId, generatePreview, &properties](auto &objectRepository) {
                properties = objectRepository.GetProperties(objectId, generatePreview);
            });
        if (!requestOk) {
            auto *objectRepository = debuggableThread->GetObjectRepository();
            if (objectRepository != nullptr) {
                properties = objectRepository->GetProperties(objectId, generatePreview);
            }
        }
    }

    if (!properties) {
        LOG(INFO, DEBUGGER) << "Failed to resolve object id: " << objectId;
        return {};
    }

    return *properties;
}

std::string Inspector::GetSourceCode(std::string_view sourceFile, std::string_view scriptIdentity)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return {};
    }

    return debugInfoCache_.GetSourceCode(sourceFile, scriptIdentity);
}

static void ProcessStaticFrame(const PtFrame *ptFrame, DebugInfoCache &debugInfoCache,
                               ObjectRepository &objectRepository, FrameEnumerationState &state,
                               const InspectorServer::FrameInfoHandler &handler)
{
    auto *method = ptFrame->GetMethod();
    if (method == nullptr) {
        return;
    }

    std::string_view sourceFile;
    std::string_view methodName;
    int32_t lineNumber;
    debugInfoCache.GetSourceLocation(*ptFrame, sourceFile, methodName, lineNumber);
    if (sourceFile.empty()) {
        return;
    }

    if (state.refresh) {
        // Rebuild the frame snapshot in place so that a subsequent
        // getProperties on the frame scope returns post-evaluate values
        // callFrameIndex tracks the CDP frameNumber; frameObjectIndex tracks
        // the static-only snapshot index in frameObjectIds_.
        if (!state.targetFrameIndex.has_value() || state.callFrameIndex == *state.targetFrameIndex) {
            state.targetHit = true;
            if (!objectRepository.RefreshFrameObject(state.frameObjectIndex, debugInfoCache.GetLocals(*ptFrame))) {
                state.refreshFailed = true;
            }
        }
        ++state.callFrameIndex;
        ++state.frameObjectIndex;
        return;
    }

    std::optional<RemoteObject> objThis;
    auto frameObject = objectRepository.CreateFrameObject(*ptFrame, debugInfoCache.GetLocals(*ptFrame), objThis);
    ++state.frameObjectIndex;
    ++state.callFrameIndex;
    auto scopeChain = std::vector {Scope(Scope::Type::LOCAL, std::move(frameObject)),
                                   Scope(Scope::Type::GLOBAL, objectRepository.CreateGlobalObject())};

    auto *pandaFile = method->GetPandaFile();
    std::string_view scriptIdentity = pandaFile == nullptr ? std::string_view {} : pandaFile->GetFilename();
    handler(state.frameId++, methodName, sourceFile, scriptIdentity, lineNumber, scopeChain, objThis, true);
}

// CC-OFFNXT(G.CNS.04-CPP) state is mutated when frame info is reported
static void ProcessDynamicFrame(const void *vm, const void *frame, FrameEnumerationState &state,
                                const InspectorServer::FrameInfoHandler &handler)
{
    panda::tooling::hybrid_step::UnifiedFrameInfo frameInfo;
    auto &frameInfoExtractor = panda::tooling::hybrid_step::FrameInfoExtractor::Get();
    if (!frameInfoExtractor.ExtractDynamicFrameInfo(vm, frame, frameInfo) || !frameInfo.hasInfo) {
        return;
    }

    ++state.callFrameIndex;
    if (state.refresh) {
        // Dynamic frames have no snapshot to refresh; counting them keeps
        // callFrameIndex aligned with CDP frameNumber.
        return;
    }

    std::vector<Scope> scopeChain;
    scopeChain.reserve(frameInfo.scopeChain.size());

    for (const auto &unifiedScope : frameInfo.scopeChain) {
        Scope::Type scopeType = ConvertUnifiedScopeType(unifiedScope.type);
        RemoteObject scopeObject = ConvertFromUnifiedRemoteObject(unifiedScope.object);

        if (unifiedScope.name.has_value()) {
            scopeChain.emplace_back(scopeType, std::move(scopeObject), unifiedScope.name.value());
        } else {
            scopeChain.emplace_back(scopeType, std::move(scopeObject));
        }
    }

    std::optional<RemoteObject> objThis;
    if (frameInfo.thisObject.has_value()) {
        objThis = ConvertFromUnifiedRemoteObject(frameInfo.thisObject.value());
    }

    handler(state.frameId++, frameInfo.methodName, frameInfo.sourceFile, {}, frameInfo.lineNumber + 1,
            scopeChain, objThis, false);
}

// CC-OFFNXT(G.CNS.04-CPP) objectRepository and state are mutated by ProcessStaticFrame
void Inspector::EnumerateStaticFrames(PtThread thread, ObjectRepository &objectRepository,
                                      FrameEnumerationState &state, const InspectorServer::FrameInfoHandler &handler)
{
    bool stopAfterTarget = false;
    auto enumerateResult = debugger_.EnumerateFrames(
        thread, [this, &objectRepository, &state, &handler, &stopAfterTarget](const PtFrame &frame) {
            ProcessStaticFrame(&frame, debugInfoCache_, objectRepository, state, handler);
            // Stop the enumeration early if we just processed the target frame.
            if (state.targetFrameIndex.has_value() &&
                state.callFrameIndex > *state.targetFrameIndex) {
                stopAfterTarget = true;
                return false;
            }
            return true;
        });
    bool enumFailed = !HandleError(std::move(enumerateResult));
    // Early stop (callback returned false) is not a real error.
    if (enumFailed && !stopAfterTarget) {
        state.refreshFailed = true;
    }
}

void Inspector::EnumerateHybridFrames(ObjectRepository &objectRepository, FrameEnumerationState &state,
                                      const InspectorServer::FrameInfoHandler &handler)
{
    const void *vm = ets::interop::js::GetEcmaVM();
    struct InspectorFrameData {
        const void *vm;
        DebugInfoCache &debugInfoCache;
        ObjectRepository &objectRepository;
        const InspectorServer::FrameInfoHandler &handler;
        FrameEnumerationState &state;
    } frameData {vm, debugInfoCache_, objectRepository, handler, state};
    ets::interop::js::ForEachFrameInUnionStack(
        [](const void *frame, bool isStaticFrame, void *userData) {
            auto *d = static_cast<InspectorFrameData *>(userData);
            if (isStaticFrame) {
                auto *staticFrame = static_cast<const arkplatform::StaticFrameInfo *>(frame);
                auto *method = static_cast<Method *>(staticFrame->methodPtr);
                auto *interpFrame = static_cast<Frame *>(staticFrame->framePtr);
                tooling::PtDebugFrame ptFrame(method, interpFrame);
                ProcessStaticFrame(&ptFrame, d->debugInfoCache, d->objectRepository, d->state, d->handler);
            } else {
                ProcessDynamicFrame(d->vm, frame, d->state, d->handler);
            }
        },
        &frameData);
}

// Rebuilds the static frame snapshots created on suspension so that a
// subsequent getProperties on a frame scope returns post-evaluate (setvalue)
// values for the target frame only. Dynamic frames are counted toward
// callFrameIndex in hybrid enumeration but have no snapshot to refresh.
// The enumeration walks the same path as on creation but stops after
// processing the target frame; other frames' snapshots are left untouched.
// CC-OFFNXT(G.CNS.04-CPP) objectRepository is mutated through the frame enumeration helpers below
bool Inspector::RefreshFrame(PtThread thread, ObjectRepository &objectRepository, size_t frameNumber)
{
    FrameEnumerationState state;
    state.refresh = true;
    state.targetFrameIndex = frameNumber;
    bool isEmpty = true;
    ets::interop::js::UnionStackIsEmpty(&isEmpty);
    // `handler` is not used in refresh mode; pass a dummy one
    auto dummyHandler = [](FrameId, std::string_view, std::string_view, std::string_view, size_t,
                           const std::vector<Scope> &, const std::optional<RemoteObject> &, bool) {};
    if (isEmpty) {
        EnumerateStaticFrames(thread, objectRepository, state, dummyHandler);
    } else {
        EnumerateHybridFrames(objectRepository, state, dummyHandler);
    }
    // Return false if the target frame was never found (e.g. it is a dynamic
    // frame, which has no snapshot to refresh) or the snapshot rebuild failed.
    return state.targetHit && !state.refreshFailed;
}

// Refreshes the frame snapshot for the evaluated frame only after a successful
// evaluate (setvalue), so a subsequent getProperties on that frame scope
// returns the post-evaluate values with the same RemoteObjectId. This also
// covers the managed-exception case: an assignment before the throw has
// already taken effect. Engine-level errors do not reach this path (no user
// code was executed), so no refresh is performed.
void Inspector::RefreshFrameSnapshots(PtThread thread, DebuggableThread &debuggableThread, size_t frameNumber)
{
    bool refreshOk = false;
    bool requestOk = debuggableThread.RequestToObjectRepository(
        [this, thread, frameNumber, &refreshOk](ObjectRepository &objectRepository) {
            refreshOk = RefreshFrame(thread, objectRepository, frameNumber);
        });
    if (!requestOk || !refreshOk) {
        LOG(WARNING, DEBUGGER) << "Evaluate: frame snapshot refresh failed (requestOk=" << requestOk
                               << ", refreshOk=" << refreshOk << ")";
    }
}

void Inspector::DebuggableThreadPostSuspend(PtThread thread, ObjectRepository &objectRepository,
                                            const std::vector<BreakpointId> &hitBreakpoints, ObjectHeader *exception,
                                            PauseReason pauseReason)
{
    auto exceptionRemoteObject = exception != nullptr ? objectRepository.CreateObject(TypedValue::Reference(exception))
                                                      : std::optional<RemoteObject>();
    bool isEmpty = true;
    ets::interop::js::UnionStackIsEmpty(&isEmpty);
    auto asyncStackSnapshotView = debugger_.CreateCurrentAsyncStackSnapshotView();
    auto resolveAsyncFrame = [this](const AsyncStackFrameView &frame) {
        return debugInfoCache_.GetAsyncFrameSourceLocation(frame.pandaFile, frame.methodId, frame.bytecodeOffset);
    };
    auto asyncStackTrace = asyncStackSnapshotView == nullptr
                               ? nullptr
                               : inspectorServer_.CreateAsyncStackTrace(*asyncStackSnapshotView, resolveAsyncFrame);
    inspectorServer_.CallDebuggerPaused(
        {thread, hitBreakpoints, exceptionRemoteObject, pauseReason,
         [this, thread, isEmpty, &objectRepository](auto &handler) {
             FrameEnumerationState state;
             if (isEmpty) {
                 EnumerateStaticFrames(thread, objectRepository, state, handler);
             } else {
                 EnumerateHybridFrames(objectRepository, state, handler);
             }
         },
         asyncStackTrace.get()});

    if (!hitBreakpoints.empty()) {
        PauseOtherThreads(thread);
    }
}

void Inspector::NotifyExecutionEnded()
{
    inspectorServer_.CallRuntimeExecutionContextsCleared();
}

Expected<EvaluationResult, std::string> Inspector::Evaluate(PtThread thread, const std::string &bytecodeBase64,
                                                            size_t frameNumber)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return Unexpected(std::string("Fatal, VM is dead"));
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread == nullptr) {
        return Unexpected(std::string("No thread found"));
    }

    if (UNLIKELY(!debuggableThread->IsPaused())) {
        LogDebuggerNotPaused("evaluate");
        return Unexpected(std::string("Expression evaluation can be done only on pause"));
    }

    std::string bytecode;
    Base64Decoder::Decode(bytecodeBase64, bytecode);

    auto optResult = debuggableThread->EvaluateExpression(frameNumber, bytecode);
    if (optResult) {
        RefreshFrameSnapshots(thread, *debuggableThread, frameNumber);
    }

    if (!optResult) {
        return Unexpected(std::move(optResult.Error()));
    }
    auto &[result, optException, excMessage] = *optResult;
    if (optException) {
        std::string errorMsg;
        auto *objT = std::get_if<RemoteObjectType::ObjectT>(&optException->GetValue());
        if (objT != nullptr) {
            errorMsg = objT->className;
        }
        if (!excMessage.empty()) {
            if (!errorMsg.empty()) {
                errorMsg += ": ";
                errorMsg += std::move(excMessage);
            } else {
                errorMsg = std::move(excMessage);
            }
        }
        if (errorMsg.empty()) {
            errorMsg = "Unknown error";
        }
        return Unexpected(std::move(errorMsg));
    }
    return EvaluationResult(std::move(result), std::nullopt);
}

std::optional<ExceptionDetails> Inspector::CreateExceptionDetails(PtThread thread, RemoteObject &&exception)
{
    auto frame = debugger_.GetCurrentFrame(thread);
    if (!frame) {
        HandleError(frame.Error());
        return {};
    }

    std::string_view sourceFile;
    std::string_view methodName;
    int32_t lineNumber;
    debugInfoCache_.GetSourceLocation(*frame.Value(), sourceFile, methodName, lineNumber);

    ExceptionDetails exceptionDetails(GetNewExceptionId(), "", lineNumber, 0);
    return exceptionDetails.SetUrl(sourceFile).SetExceptionObject(std::move(exception));
}

size_t Inspector::GetNewExceptionId()
{
    // Atomic with relaxed order reason: data race on concurrent exceptions happening in conditional breakpoints.
    return currentExceptionId_.fetch_add(1, std::memory_order_relaxed);
}

DebuggableThread *Inspector::GetDebuggableThread(PtThread thread)
{
    auto it = threads_.find(thread);
    return it != threads_.end() ? &it->second : nullptr;
}

void Inspector::Disable(PtThread thread)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return;
    }

    auto *debuggableThread = GetDebuggableThread(thread);
    if (debuggableThread == nullptr) {
        return;
    }
    debuggableThread->Reset();
    debuggableThread->Continue();
}

void Inspector::ClientDisconnect(PtThread thread)
{
    (void)thread;
}

void Inspector::SetAsyncCallStackDepth(PtThread thread, uint32_t maxDepth)
{
    (void)thread;
    auto error = debugger_.SetAsyncCallStackDepth(maxDepth);
    if (error) {
        LOG(ERROR, DEBUGGER) << "Failed to set async call stack depth: " << error->GetMessage();
    }
}

void Inspector::SetBlackboxPatterns(PtThread thread)
{
    (void)thread;
}

void Inspector::SmartStepInto(PtThread thread)
{
    (void)thread;
}

void Inspector::DropFrame(PtThread thread)
{
    (void)thread;
}

void Inspector::SetNativeRange(PtThread thread)
{
    (void)thread;
}

void Inspector::NativeMethodCall(PtThread thread, const void *nativeAddress)
{
    if (!mixedDebugEnabled_.load(std::memory_order_relaxed)) {
        LOG(DEBUG, DEBUGGER) << "NativeMethodCall mixed debug is disabled, skip sending nativeCalling";
        return;
    }

    {
        os::memory::ReadLockHolder lock(debuggerEventsLock_);
        auto *debuggableThread = GetDebuggableThread(thread);
        if (debuggableThread == nullptr) {
            return;
        }

        if (debuggableThread->IsEvaluating()) {
            return;
        }

        if (!debuggableThread->IsStepInto()) {
            LOG(DEBUG, DEBUGGER) << "NativeMethodCall is not in StepInto state";
            return;
        }
    }

    inspectorServer_.SendNativeMethodCallEvent(thread, nativeAddress, true);

    std::unique_lock<std::mutex> waitLock(nativeMethodCallMutex_);
    nativeMethodCallWaiting_ = true;
    while (nativeMethodCallWaiting_) {
        nativeMethodCallCond_.wait(waitLock);
    }
}

void Inspector::ReplyNativeMethodCall(PtThread thread, bool userCode)
{
    if (userCode) {
        Continue(thread);
    }

    std::lock_guard<std::mutex> lock(nativeMethodCallMutex_);
    nativeMethodCallWaiting_ = false;
    nativeMethodCallCond_.notify_one();
}

void Inspector::ProfilerSetSamplingInterval(int32_t interval)
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead() || interval < 0)) {
        return;
    }
    samplingInterval_ = static_cast<uint32_t>(interval);
}

Expected<bool, std::string> Inspector::ProfilerStart()
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return Unexpected(std::string("Fatal, VM is dead"));
    }
    if (ArkDebugNativeAPI::IsProfilerRunning()) {
        return Unexpected(std::string("Fatal, profiling operation is already running."));
    }
    if (!ArkDebugNativeAPI::StartProfilingSession(samplingInterval_)) {
        return Unexpected(std::string("Fatal, profiling operation failed to start."));
    }
    return true;
}

Expected<Profile, std::string> Inspector::ProfilerStop()
{
    os::memory::ReadLockHolder lock(vmDeathLock_);
    if (UNLIKELY(CheckVmDead())) {
        return Unexpected(std::string("Fatal, VM is dead"));
    }

    auto buffer = ArkDebugNativeAPI::StopProfilingSession();
    if (buffer == nullptr) {
        return Unexpected(std::string("Fatal, profiler inactive"));
    }

    auto profileInfoPtr = buffer->GetAllThreadsProfileInfos();
    if (!profileInfoPtr) {
        return Unexpected(std::string("Fatal, profiler info is empty"));
    }
    return Profile(std::move(profileInfoPtr));
}

Expected<bool, std::string> Inspector::DumpHeapSnapshot([[maybe_unused]] PtThread thread)
{
#if defined(ENABLE_DUMP_IN_FAULTLOG)
    if (thread.GetManagedThread()->GetVM()->GetLanguageContext().GetLanguage() != SourceLanguage::ETS) {
        return Unexpected(std::string("DumpHeapSnapshot: current source language is not ETS"));
    }
    auto *vm = static_cast<ets::PandaEtsVM *>(thread.GetManagedThread()->GetVM());
    ani_env *env {nullptr};
    vm->AttachCurrentThread(nullptr, ANI_VERSION_1, &env);
    ark::ets::hprof::DumpSnapShotOption option;
    int32_t fd = RequestFileDescriptor(static_cast<int32_t>(FaultLoggerType::JS_HEAP_SNAPSHOT));
    bool result = ark::ets::hprof::HeapProfiler::DumpHeapSnapshot(option, fd);
    if (!result) {
        return Unexpected(std::string("DumpHeapSnapshot failed"));
    }
    return true;
#else
    return Unexpected(std::string("DumpHeapSnapshot unsupported"));
#endif
}

void Inspector::DebuggerEnable()
{
    os::memory::WriteLockHolder lock(debuggerEventsLock_);
    for (auto &[_, dbgThread] : threads_) {
        (void)_;
        dbgThread.Reset();
    }
    breakpointStorage_.Reset();
}

void Inspector::RegisterMethodHandlers()
{
    // NOLINTBEGIN(modernize-avoid-bind)
    inspectorServer_.OnCallDebuggerContinueToLocation(std::bind(&Inspector::ContinueToLocation, this, _1, _2, _3, _4));
    inspectorServer_.OnCallDebuggerEnable(std::bind(&Inspector::DebuggerEnable, this));
    inspectorServer_.OnCallDebuggerGetPossibleBreakpoints(
        std::bind(&Inspector::GetPossibleBreakpoints, this, _1, _2, _3, _4, _5));
    inspectorServer_.OnCallDebuggerGetScriptSource(std::bind(&Inspector::GetSourceCode, this, _1, _2));
    inspectorServer_.OnCallDebuggerPause(std::bind(&Inspector::Pause, this, _1));
    inspectorServer_.OnCallDebuggerRemoveBreakpoint(std::bind(&Inspector::RemoveBreakpoint, this, _1, _2));
    inspectorServer_.OnCallDebuggerRemoveBreakpointsByUrl(
        std::bind(&Inspector::RemoveBreakpointsByUrl, this, _1, _2, _3));
    inspectorServer_.OnCallDebuggerRestartFrame(std::bind(&Inspector::RestartFrame, this, _1, _2));
    inspectorServer_.OnCallDebuggerResume(std::bind(&Inspector::Continue, this, _1));
    inspectorServer_.OnCallDebuggerSetAsyncCallStackDepth(std::bind(&Inspector::SetAsyncCallStackDepth, this, _1, _2));
    inspectorServer_.OnCallDebuggerSetBlackboxPatterns(std::bind(&Inspector::SetBlackboxPatterns, this, _1));
    inspectorServer_.OnCallDebuggerSmartStepInto(std::bind(&Inspector::SmartStepInto, this, _1));
    inspectorServer_.OnCallDebuggerSetBreakpoint(std::bind(&Inspector::SetBreakpoint, this, _1, _2, _3, _4, _5));
    inspectorServer_.OnCallDebuggerSetBreakpointByUrl(std::bind(&Inspector::SetBreakpoint, this, _1, _2, _3, _4, _5));
    inspectorServer_.OnCallDebuggerGetPossibleAndSetBreakpointByUrl(
        std::bind(&Inspector::SetBreakpoint, this, _1, _2, _3, _4, _5));
    inspectorServer_.OnCallDebuggerSetBreakpointsActive(std::bind(&Inspector::SetBreakpointsActive, this, _1, _2));
    inspectorServer_.OnCallDebuggerSetSkipAllPauses(std::bind(&Inspector::SetSkipAllPauses, this, _1, _2));
    inspectorServer_.OnCallDebuggerSetPauseOnExceptions(std::bind(&Inspector::SetPauseOnExceptions, this, _1, _2));
    inspectorServer_.OnCallDebuggerStepInto(std::bind(&Inspector::StepInto, this, _1));
    inspectorServer_.OnCallDebuggerStepOut(std::bind(&Inspector::StepOut, this, _1));
    inspectorServer_.OnCallDebuggerStepOver(std::bind(&Inspector::StepOver, this, _1));
    inspectorServer_.OnCallDebuggerEvaluateOnCallFrame(std::bind(&Inspector::Evaluate, this, _1, _2, _3));
    inspectorServer_.OnCallDebuggerDisable(std::bind(&Inspector::Disable, this, _1));
    inspectorServer_.OnCallDebuggerClientDisconnect(std::bind(&Inspector::ClientDisconnect, this, _1));
    inspectorServer_.OnCallDebuggerDropFrame(std::bind(&Inspector::DropFrame, this, _1));
    inspectorServer_.OnCallDebuggerSetNativeRange(std::bind(&Inspector::SetNativeRange, this, _1));
    inspectorServer_.OnCallDebuggerReplyNativeMethodCall(std::bind(&Inspector::ReplyNativeMethodCall, this, _1, _2));
    inspectorServer_.OnCallDebuggerCallFunctionOn(std::bind(&Inspector::Evaluate, this, _1, _2, _3));
    inspectorServer_.OnCallDebuggerSetMixedDebugEnabled(std::bind(&Inspector::SetMixedDebugEnabled, this, _1));
    inspectorServer_.OnCallRuntimeEnable(std::bind(&Inspector::RuntimeEnable, this, _1));
    inspectorServer_.OnCallRuntimeGetProperties(std::bind(&Inspector::GetProperties, this, _1, _2, _3));
    inspectorServer_.OnCallRuntimeRunIfWaitingForDebugger(std::bind(&Inspector::RunIfWaitingForDebugger, this, _1));
    inspectorServer_.OnCallRuntimeEvaluate(std::bind(&Inspector::Evaluate, this, _1, _2, 0));
    inspectorServer_.OnCallProfilerEnable();
    inspectorServer_.OnCallProfilerDisable();
    inspectorServer_.OnCallProfilerSetSamplingInterval(std::bind(&Inspector::ProfilerSetSamplingInterval, this, _1));
    inspectorServer_.OnCallProfilerStart(std::bind(&Inspector::ProfilerStart, this));
    inspectorServer_.OnCallProfilerStop(std::bind(&Inspector::ProfilerStop, this));
    inspectorServer_.OnCallDumpHeapSnapshot(std::bind(&Inspector::DumpHeapSnapshot, this, _1));
    // NOLINTEND(modernize-avoid-bind)
}

namespace {
std::string BuildCallFrameJson(ObjectRepository &objectRepository, const DebugInfoCache &debugInfoCache,
                               SourceManager &sourceManager, const ark::tooling::PtFrame &frame, uint32_t frameIndex)
{
    auto *method = frame.GetMethod();
    if (method == nullptr) {
        return "";
    }

    std::string_view sourceFile;
    std::string_view methodName;
    int32_t lineNumber = 0;
    debugInfoCache.GetSourceLocation(frame, sourceFile, methodName, lineNumber);
    if (sourceFile.empty()) {
        return "";
    }

    auto *pandaFile = method->GetPandaFile();
    auto scriptIdResult =
        sourceManager.GetScriptId(sourceFile, pandaFile == nullptr ? std::string_view {} : pandaFile->GetFilename());
    auto scriptId = scriptIdResult.first;

    std::optional<RemoteObject> objThis;
    auto locals = debugInfoCache.GetLocals(frame);
    auto frameObject = objectRepository.CreateFrameObject(frame, locals, objThis);
    auto globalObject = objectRepository.CreateGlobalObject();

    JsonObjectBuilder builder;
    builder.AddProperty("callFrameId", std::to_string(frameIndex));
    builder.AddProperty("functionName", std::string(methodName));
    builder.AddProperty("location", [&](JsonObjectBuilder &loc) {
        loc.AddProperty("scriptId", std::to_string(scriptId));
        loc.AddProperty("lineNumber", std::to_string(lineNumber));
        loc.AddProperty("columnNumber", "0");
    });
    builder.AddProperty("url", std::string(sourceFile));
    builder.AddProperty("scopeChain", [&](JsonArrayBuilder &scopeChain) {
        scopeChain.Add([&](JsonObjectBuilder &scope) {
            scope.AddProperty("type", "local");
            scope.AddProperty("object", frameObject);
        });
        scopeChain.Add([&](JsonObjectBuilder &scope) {
            scope.AddProperty("type", "global");
            scope.AddProperty("object", globalObject);
        });
    });
    builder.AddProperty("this", objThis.value_or(RemoteObject::Undefined()));
    return std::move(builder).Build();
}

DebugResponse AllocateResponse(const std::string &json)
{
    size_t size = json.size();
    if (size == 0 || size > SIZE_MAX - 1) {
        return {0, nullptr};
    }
    char *response = static_cast<char *>(malloc(size + 1));
    if (response == nullptr) {
        return {0, nullptr};
    }
    if (strncpy_s(response, size + 1, json.c_str(), size) != 0) {
        free(response);
        return {0, nullptr};
    }
    return {size, response};
}
}  // namespace

Inspector::StaticCallFramesData Inspector::CollectStaticCallFrames(PtThread ptThread,
                                                                   ObjectRepository &objectRepository)
{
    StaticCallFramesData data;
    uint32_t frameIndex = 0;
    std::string npSep;
    std::string framesSep;

    debugger_.EnumerateFrames(ptThread, [&](const ark::tooling::PtFrame &frame) {
        auto *method = frame.GetMethod();
        if (method == nullptr) {
            return true;
        }
        if (method->IsNative()) {
            data.nativePointerJson += npSep + std::to_string(reinterpret_cast<intptr_t>(method->GetNativePointer()));
            npSep = ",";
            return true;
        }
        auto callFrame = BuildCallFrameJson(objectRepository, debugInfoCache_, inspectorServer_.GetSourceManager(),
                                            frame, frameIndex);
        if (callFrame.empty()) {
            return true;
        }
        data.framesJson += framesSep + callFrame;
        data.nativePointerJson += npSep + "0";
        framesSep = ",";
        npSep = ",";
        frameIndex++;
        return true;
    });
    return data;
}

DebugResponse Inspector::GetStaticCallFrames()
{
    auto *thread = ark::ManagedThread::GetCurrent();
    if (thread == nullptr) {
        return {0, nullptr};
    }

    auto ptThread = ark::tooling::PtThread(thread);
    auto *debuggableThread = GetDebuggableThread(ptThread);
    if (debuggableThread == nullptr) {
        return {0, nullptr};
    }

    debuggableThread->ResetObjectRepository();
    auto *objectRepository = debuggableThread->GetObjectRepository();
    if (objectRepository == nullptr) {
        return {0, nullptr};
    }
    auto frames = CollectStaticCallFrames(ptThread, *objectRepository);
    return AllocateResponse(
        "{\"method\":\"Debugger.mixedStack\","
        "\"params\":{\"sessionId\":\"" +
        inspectorServer_.GetSessionIdByThread(ptThread) +
        "\","
        "\"nativePointer\":[" +
        frames.nativePointerJson +
        "],"
        "\"callFrames\":[" +
        frames.framesJson + "]}}");
}

DebugResponse Inspector::OperateJsDebugMessageForStatic(const char *message)
{
    if (message == nullptr) {
        return {0, nullptr};
    }
    std::string response = inspectorServer_.RunSync(message);
    if (response.empty()) {
        return {0, nullptr};
    }
    return AllocateResponse(response);
}
}  // namespace ark::tooling::inspector
