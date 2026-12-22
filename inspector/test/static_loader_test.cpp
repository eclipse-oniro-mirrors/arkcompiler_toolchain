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

#if defined(LINUX_PLATFORM) || defined(OHOS_PLATFORM)

#include <array>
#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <string_view>
#include <thread>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "gtest/gtest.h"
#include "inspector/init_static.h"
#include "inspector/inspector.h"
#include "inspector_test_state.h"

// The coverage runtime is absent from regular unit test builds.
extern "C" void DumpCoverage() __asm__("__gcov_dump") __attribute__((weak));

namespace OHOS::ArkCompiler::Toolchain {
namespace {
struct Loader {
    bool active {false};
    bool available {false};
    std::string_view missing;
    size_t loads {0};
    std::vector<std::string_view> symbols;
    std::vector<std::string> calls;
    std::shared_ptr<void> endpoint;
    char response[3] {"ok"};
};

Loader g_loader;

void Initialize(std::shared_ptr<void> endpoint)
{
    g_loader.endpoint = std::move(endpoint);
}

void Start(uint32_t port)
{
    g_loader.calls.emplace_back(std::to_string(port));
}

void Handle(std::string &&message)
{
    g_loader.calls.emplace_back(std::move(message));
}

DebugResponse GetFrames()
{
    return {2, g_loader.response};
}

DebugResponse Operate(const char *message)
{
    g_loader.calls.emplace_back(message);
    return GetFrames();
}

const std::array<std::pair<std::string_view, void *>, 9> SYMBOLS {{
    {"InitializeInspector", reinterpret_cast<void *>(Initialize)},
    {"StartDebugger", reinterpret_cast<void *>(Start)},
    {"StopDebugger", reinterpret_cast<void *>(+[]() { g_loader.calls.emplace_back("stop"); })},
    {"HandleMessage", reinterpret_cast<void *>(Handle)},
    {"StopInspector", reinterpret_cast<void *>(+[]() { g_loader.calls.emplace_back("close"); })},
    {"WaitForDebugger", reinterpret_cast<void *>(+[]() { g_loader.calls.emplace_back("wait"); })},
    {"GetStaticCallFrames", reinterpret_cast<void *>(GetFrames)},
    {"OperateJsDebugMessageForStatic", reinterpret_cast<void *>(Operate)},
    {"IsStaticRuntimeOnCurrentThread", reinterpret_cast<void *>(+[]() { return true; })},
}};
struct DynamicLoader {
    bool active {false};
    bool available {true};
    void *handle {nullptr};
    std::string_view missing;
    std::vector<std::string_view> symbols;
    std::vector<std::string> calls;
    int dispatchStatus {0};
    bool wakeOnNextPoll {false};
};
DynamicLoader g_dynamic;

void InitDynamic(void *vm, const std::function<void(const void *, const std::string &)> &reply, bool hybrid)
{
    g_dynamic.calls.emplace_back(hybrid ? "hybrid" : "dynamic");
    // A second initialization may race the worker opening its transport.
    // Only send the initial greeting before that worker is created.
    if (g_dynamic.calls.size() == 1) {
        reply(vm, "ready");
    }
}

using DynamicSymbol = std::pair<std::string_view, void *>;
const std::array<DynamicSymbol, 9> DYNAMIC_SYMBOLS {{
    {"InitializeDebugger", reinterpret_cast<void *>(InitDynamic)},
    {"UninitializeDebugger", reinterpret_cast<void *>(+[](void *) { g_dynamic.calls.emplace_back("stop"); })},
    {"WaitForDebugger", reinterpret_cast<void *>(+[](void *) { g_dynamic.calls.emplace_back("wait"); })},
    {"OnMessage", reinterpret_cast<void *>(+[](void *, std::string &&message) {
        g_dynamic.calls.emplace_back(std::move(message));
    })},
    {"GetDispatchStatus", reinterpret_cast<void *>(+[](void *) {
        int status = g_dynamic.dispatchStatus;
        if (g_dynamic.wakeOnNextPoll) {
            g_dynamic.dispatchStatus = 1;
            g_dynamic.wakeOnNextPoll = false;
        }
        return status;
    })},
    {"ProcessMessage", reinterpret_cast<void *>(+[](void *) { g_dynamic.calls.emplace_back("process"); })},
    {"GetCallFrames", reinterpret_cast<void *>(+[](void *) { return GetFrames(); })},
    {"OperateDebugMessage", reinterpret_cast<void *>(+[](void *, const char *msg) { return Operate(msg); })},
    {"SetDebugApp", reinterpret_cast<void *>(+[](void *) { g_dynamic.calls.emplace_back("app"); })},
}};

// Linker-provided entry points for the unchanged loader calls.
extern "C" void *RealDlopen(const char *name, int flags) __asm__("__real_dlopen");
#if defined(OHOS_PLATFORM) && defined(_REDIR_TIME64) && _REDIR_TIME64
extern "C" void *RealDlsym(void *handle, const char *symbol) __asm__("__real___dlsym_time64");
#else
extern "C" void *RealDlsym(void *handle, const char *symbol) __asm__("__real_dlsym");
#endif
}  // namespace

// The linker selects these symbols for calls from the production loader in this test binary.
extern "C" void *WrapDlopen(const char *name, int flags) __asm__("__wrap_dlopen");
#if defined(OHOS_PLATFORM) && defined(_REDIR_TIME64) && _REDIR_TIME64
extern "C" void *WrapDlsym(void *handle, const char *symbol) __asm__("__wrap___dlsym_time64");
#else
extern "C" void *WrapDlsym(void *handle, const char *symbol) __asm__("__wrap_dlsym");
#endif

extern "C" void *WrapDlopen(const char *name, int flags)
{
    if (g_dynamic.active && name != nullptr && std::string_view(name) == "libark_tooling.so") {
        // Resolution failures close the handle, so supply a real reference owned by this child.
        g_dynamic.handle = RealDlopen(g_dynamic.available ? nullptr : "no-such-dynamic-test-library.so", flags);
        return g_dynamic.handle;
    }
    if (!g_loader.active || name == nullptr || std::string_view(name) != "libarkinspector.so") {
        return RealDlopen(name, flags);
    }
    ++g_loader.loads;
    if (g_loader.available) {
        return &g_loader;
    }
    return RealDlopen("no-such-static-inspector-test-library.so", flags);
}

extern "C" void *WrapDlsym(void *handle, const char *symbol)
{
    if (g_dynamic.active && handle != nullptr && handle == g_dynamic.handle) {
        for (const auto &[name, address] : DYNAMIC_SYMBOLS) {
            if (name == symbol) {
                g_dynamic.symbols.emplace_back(name);
                return name == g_dynamic.missing ? RealDlsym(handle, "MissingDynamicDebuggerSymbol") : address;
            }
        }
    }
    if (!g_loader.active || handle != &g_loader) {
        return RealDlsym(handle, symbol);
    }
    g_loader.symbols.emplace_back(symbol);
    for (const auto &[name, address] : SYMBOLS) {
        if (name == symbol && name != g_loader.missing) {
            return address;
        }
    }
    return RealDlsym(RTLD_DEFAULT, "NoSuchStaticInspectorTestSymbol");
}

namespace {
void CheckStaticInspectorForwarding()
{
    g_loader.active = true;
    EXPECT_FALSE(IsStaticRuntimeOnCurrentThreadForStatic());
    EXPECT_EQ(GetStaticCallFramesForStatic().response, nullptr);
    EXPECT_EQ(OperateJsDebugMessageForStatic("{}").size, 0U);
    EXPECT_FALSE(InitializeArkFunctionsForStatic());
    EXPECT_TRUE(g_loader.symbols.empty());
    g_loader.available = true;
    ASSERT_TRUE(InitializeArkFunctionsForStatic());
    EXPECT_TRUE(InitializeArkFunctionsForStatic());
    EXPECT_EQ(g_loader.symbols.size(), SYMBOLS.size());
    auto endpoint = std::make_shared<int>(7);
    EXPECT_TRUE(StartDebuggerForStatic(nullptr));
    EXPECT_EQ(g_loader.endpoint, nullptr);
    EXPECT_TRUE(StartDebuggerForStatic(endpoint));
    EXPECT_EQ(g_loader.endpoint, endpoint);
    constexpr uint32_t debuggerPort = 1234;
    EXPECT_EQ(StartDebuggerInitForStatic(debuggerPort), 1);
    WaitForDebuggerForStatic();
    OnMessageStatic("event");
    EXPECT_TRUE(IsStaticRuntimeOnCurrentThreadForStatic());
    for (auto response : {GetStaticCallFramesForStatic(), OperateJsDebugMessageForStatic("request")}) {
        EXPECT_EQ(response.size, 2U);
        EXPECT_EQ(response.response, g_loader.response);
    }
    EXPECT_EQ(StopDebuggerInitForStatic(), 1);
    EXPECT_EQ(StopDebuggerForStatic(), 0);
    const std::vector<std::string> expectedCalls {std::to_string(debuggerPort), "wait", "event",
                                                  "request", "stop", "close"};
    EXPECT_EQ(g_loader.calls, expectedCalls);
    EXPECT_EQ(g_loader.loads, 2U);
}
}  // namespace

// Isolate real and simulated loader state regardless of test order.
void CheckInChild(const std::function<void()> &check, const std::function<void()> &parent)
{
    pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        check();
        // _Exit skips the normal coverage writer in the isolated child.
        if (DumpCoverage != nullptr) {
            DumpCoverage();
        }
        std::_Exit(testing::Test::HasFailure() ? EXIT_FAILURE : EXIT_SUCCESS);
    }

    if (parent) {
        parent();
    }
    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited == -1 && errno == EINTR);
    ASSERT_EQ(waited, pid);
    ASSERT_TRUE(WIFEXITED(status)) << "Child signal: " << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    EXPECT_EQ(WEXITSTATUS(status), EXIT_SUCCESS);
}

namespace {
TEST(DynamicLoaderTest, RejectsUnavailableLibraryAndIncompleteInterfaces)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        g_dynamic.available = false;
        EXPECT_FALSE(InitializeDebuggerForSocketpair(&g_dynamic));
        EXPECT_FALSE(StartDebug("test", &g_dynamic, false, 0, nullptr, -1));
        EXPECT_TRUE(g_dynamic.symbols.empty());
        g_dynamic.available = true;
        g_dynamic.missing = "WaitForDebugger";
        EXPECT_FALSE(StartDebug("test", &g_dynamic, false, 0, nullptr, -1));
        EXPECT_TRUE(g_dynamic.calls.empty());
    });
    for (const auto &entry : DYNAMIC_SYMBOLS) {
        SCOPED_TRACE(std::string(entry.first));
        CheckInChild([&entry]() {
            g_dynamic.active = true;
            g_dynamic.missing = entry.first;
            EXPECT_FALSE(InitializeDebuggerForSocketpair(&g_dynamic));
            ASSERT_FALSE(g_dynamic.symbols.empty());
            EXPECT_EQ(g_dynamic.symbols.back(), entry.first);
            EXPECT_TRUE(g_dynamic.calls.empty());
        });
    }
}

TEST(DynamicLoaderTest, HybridSessionRoutingAndIdleDispatch)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        g_loader.active = true;
        g_loader.available = true;
        Inspector inspector;
        inspector.vm_ = &g_dynamic;
        inspector.tid_ = pthread_self();
        ASSERT_TRUE(InitializeDebuggerForSocketpair(inspector.vm_));
        ASSERT_TRUE(InitializeDebuggerForSocketpair(inspector.vm_, true));
        EXPECT_EQ(g_dynamic.symbols.size(), DYNAMIC_SYMBOLS.size());
        WaitForDebugger(inspector.vm_);
        inspector.OnMessage(R"({"sessionId":""})", true);
        inspector.OnMessage(R"({"sessionId":"42"})", true);
        inspector.OnMessage(R"({"sessionId":"invalid"})", true);
        EXPECT_EQ(g_loader.calls, (std::vector<std::string> {R"({"sessionId":""})", R"({"sessionId":"42"})"}));

        inspector.OnMessage("idle");
        inspector.debuggerPostTask_ = [](std::function<void()> &&task) { task(); };
        inspector.OnMessage("{}", true);
        g_dynamic.wakeOnNextPoll = true;
        inspector.OnMessage("waking");
        inspector.OnMessage("busy");
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {
            "dynamic", "app", "hybrid", "wait", "idle", "{}", "process", "waking", "busy"}));
    });
}

TEST(DynamicLoaderTest, DispatchRejectsTasksOnAnotherThread)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        Inspector inspector;
        inspector.vm_ = &g_dynamic;
        inspector.tid_ = pthread_self();
        ASSERT_TRUE(InitializeDebuggerForSocketpair(inspector.vm_));
        inspector.debuggerPostTask_ = [](std::function<void()> &&task) { std::thread(std::move(task)).join(); };
        inspector.OnMessage("off-thread");
        inspector.tidForSocketPair_ = -1;
        inspector.OnMessage("socketpair");
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic", "off-thread", "socketpair"}));
    });
}

#if defined(OHOS_PLATFORM)
TEST(DynamicLoaderTest, SocketPairDispatchUsesRegisteredThreadAndRuntime)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        Inspector inspector;
        inspector.vm_ = &g_dynamic;
        inspector.tidForSocketPair_ = static_cast<int>(Inspector::GetThreadOrTaskId());
        ASSERT_NE(inspector.tidForSocketPair_, 0);
        StoreDebuggerInfo(inspector.tidForSocketPair_, inspector.vm_, nullptr);
        EXPECT_EQ(GetJsBacktraceV1().response, nullptr);
        EXPECT_EQ(OperateJsDebugMessageV1("before initialization").response, nullptr);
        ASSERT_TRUE(InitializeDebuggerForSocketpair(inspector.vm_));
        inspector.debuggerPostTask_ = [](std::function<void()> &&task) { task(); };
        inspector.OnMessage("dispatch");
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic", "dispatch", "process"}));
        EXPECT_STREQ(GetJsBacktrace(), "ok");
        EXPECT_STREQ(OperateJsDebugMessage("dynamic request"), "ok");
        EXPECT_EQ(g_loader.calls, (std::vector<std::string> {"dynamic request"}));
        g_loader.active = true;
        g_loader.available = true;
        ASSERT_TRUE(InitializeDebuggerForSocketpair(inspector.vm_, true));
        EXPECT_EQ(GetJsBacktraceV1().response, g_loader.response);
        EXPECT_EQ(OperateJsDebugMessageV1("static request").response, g_loader.response);
        EXPECT_EQ(g_loader.calls.back(), "static request");
        EXPECT_EQ(OperateJsDebugMessageV1(nullptr).response, nullptr);
    });
}
#endif

TEST(DynamicLoaderTest, RepeatedStartupUsesOneInspectorAndReleasesLibrary)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        void *vm = &g_dynamic;
        constexpr int tid = 37;
        StoreDebuggerInfo(tid, vm, nullptr);
        StopOldDebug(tid, "test");
        // An invalid descriptor prevents a real listener on both platforms.
        ASSERT_TRUE(StartDebugForSocketpair(tid, -1));
        ASSERT_TRUE(StartDebug("test", vm, true, 0, nullptr, 1));
        EXPECT_EQ(g_dynamic.symbols.size(), DYNAMIC_SYMBOLS.size());
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic", "dynamic", "wait"}));
        StopOldDebug(tid, "test");
        ASSERT_TRUE(StartDebugForSocketpair(tid, -1));
        StopDebug(vm);
        StopDebug(vm);
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic", "dynamic", "wait", "dynamic", "stop"}));
        ASSERT_TRUE(InitializeDebuggerForSocketpair(vm));
        EXPECT_EQ(g_dynamic.symbols.size(), 2 * DYNAMIC_SYMBOLS.size());
    });
}

TEST(DynamicLoaderTest, PostTaskTracksRegistrationAndReplacement)
{
    CheckInChild([]() {
        constexpr int tid = 41;
        EXPECT_FALSE(GetDebuggerPostTask(tid));
        EXPECT_FALSE(GetDebuggerPostTask(tid));
        bool posted = false;
        StoreDebuggerInfo(tid, &g_dynamic, [](std::function<void()> &&task) { task(); });
        ASSERT_TRUE(GetDebuggerPostTask(tid));
        GetDebuggerPostTask(tid)([&posted]() { posted = true; });
        EXPECT_TRUE(posted);
        StoreDebuggerInfo(tid, &g_dynamic, nullptr);
        EXPECT_FALSE(GetDebuggerPostTask(tid));
    });
}

#if defined(OHOS_PLATFORM)
TEST(StaticLoaderTest, HybridSocketPublishesEndpointBeforeHandshake)
{
    CheckInChild([]() {
        g_loader.active = true;
        g_loader.available = true;
        ASSERT_TRUE(InitializeArkFunctionsForStatic());
        int sockets[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
        DebugInfo info;
        info.socketfd = sockets[0];
        close(sockets[1]);
        WsServer server(info, [](std::string &&) { ADD_FAILURE(); });
        server.RunServer(true);
        EXPECT_NE(g_loader.endpoint, nullptr);
        g_loader.endpoint.reset();
    });
}
#endif

TEST(DynamicLoaderTest, WorkerFailurePreventsWaitingForDebugger)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        RejectNextWorkerCreation();
        EXPECT_FALSE(StartDebug("test", &g_dynamic, true, 0, nullptr, 1));
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic"}));
    });
    CheckInChild([]() {
        g_dynamic.active = true;
        constexpr int tid = 39;
        StoreDebuggerInfo(tid, &g_dynamic, nullptr);
        RejectNextWorkerCreation();
        EXPECT_FALSE(StartDebugForSocketpair(tid, -1));
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic"}));
    });
}

TEST(DynamicLoaderTest, PreviewWaitRequiresDebugModeAndPositivePort)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        constexpr int tid = 40;
        StoreDebuggerInfo(tid, &g_dynamic, nullptr);
        ASSERT_TRUE(StartDebugForSocketpair(tid, -1));
        EXPECT_TRUE(StartDebug("test", &g_dynamic, false, 0, nullptr, 1));
        EXPECT_TRUE(StartDebug("test", &g_dynamic, true, 0, nullptr, 0));
        StopDebug(&g_dynamic);
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"dynamic", "dynamic", "dynamic", "stop"}));
    });
}

TEST(DynamicLoaderTest, HybridStartupRequiresBothLibraries)
{
    CheckInChild([]() {
        g_dynamic.active = true;
        g_loader.active = true;
        constexpr int tid = 38;
        StoreDebuggerInfo(tid, &g_dynamic, nullptr);
        EXPECT_FALSE(StartDebugForSocketpair(tid, -1, true));
        EXPECT_TRUE(g_dynamic.calls.empty());
        g_loader.available = true;
        ASSERT_TRUE(StartDebugForSocketpair(tid, -1, true));
        StopDebug(&g_dynamic, true);
        EXPECT_EQ(g_dynamic.calls, (std::vector<std::string> {"app", "hybrid", "stop"}));
        EXPECT_EQ(g_loader.calls, (std::vector<std::string> {"close"}));
    });
}

TEST(StaticLoaderTest, PublicEntryPointsForwardPortAndStop)
{
    CheckInChild([]() {
        g_loader.active = true;
        g_loader.available = true;
        EXPECT_EQ(StartDebugger(1234), 1);
        EXPECT_EQ(StopDebugger(), 1);
        EXPECT_EQ(g_loader.calls, (std::vector<std::string> {"1234", "stop"}));
    });
}

TEST(StaticLoaderTest, StopsAtEachMissingSymbol)
{
    for (const auto &entry : SYMBOLS) {
        SCOPED_TRACE(std::string(entry.first));
        CheckInChild([&entry]() {
            g_loader.active = true;
            g_loader.available = true;
            g_loader.missing = entry.first;
            EXPECT_FALSE(InitializeArkFunctionsForStatic());
            ASSERT_FALSE(g_loader.symbols.empty());
            EXPECT_EQ(g_loader.symbols.back(), g_loader.missing);
        });
    }
}

TEST(StaticLoaderTest, ResolvesOnceAndForwardsCalls)
{
    CheckInChild(CheckStaticInspectorForwarding);
}
}  // namespace
}  // namespace OHOS::ArkCompiler::Toolchain

#endif
