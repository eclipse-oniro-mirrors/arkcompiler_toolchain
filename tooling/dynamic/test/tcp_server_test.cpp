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

#if defined(OHOS_PLATFORM) || defined(LINUX_PLATFORM)

#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>

#include "gtest/gtest.h"
#include "tooling/dynamic/client/session/session.h"
#include "tooling/dynamic/client/tcpServer/tcp_server.h"

#include "tcp_server_test_state.h"

namespace OHOS::ArkCompiler::Toolchain {
namespace {
// Replace the fixed external listening port with a connected local pair for this thread only.
enum class Fault { NONE, SOCKET, BIND, LISTEN, ACCEPT, READ, COPY };

struct CommandSocket {
    int listener {-1};
    int accepted {-1};
    std::string event;
    bool received {false};
    Fault fault {Fault::NONE};

    bool FailAt(Fault operation, int error)
    {
        if (operation != fault) {
            return false;
        }
        fault = Fault::NONE;
        errno = error;
        return true;
    }
};
thread_local CommandSocket *g_commandSocket = nullptr;

extern "C" int RealCopy(char *, size_t, const char *, size_t) __asm__("__real_strncpy_s");
extern "C" int WrapCopy(char *, size_t, const char *, size_t) __asm__("__wrap_strncpy_s");
extern "C" int WrapCopy(char *dest, size_t size, const char *src, size_t count)
{
    if (g_commandSocket != nullptr && g_commandSocket->fault == Fault::COPY &&
        g_commandSocket->received && src != nullptr && g_inputStr == src) {
        g_commandSocket->fault = Fault::NONE;
        return EINVAL;
    }
    return RealCopy(dest, size, src, count);
}

extern "C" int RealSocket(int, int, int) __asm__("__real_socket");
extern "C" int WrapSocket(int, int, int) __asm__("__wrap_socket");
extern "C" int WrapSocket(int domain, int type, int protocol)
{
    if (g_commandSocket != nullptr && domain == AF_INET && g_commandSocket->FailAt(Fault::SOCKET, EMFILE)) {
        return -1;
    }
    return RealSocket(domain, type, protocol);
}

extern "C" int RealBind(int, const sockaddr *, socklen_t) __asm__("__real_bind");
extern "C" int WrapBind(int, const sockaddr *, socklen_t) __asm__("__wrap_bind");
extern "C" int WrapBind(int fd, const sockaddr *address, socklen_t length)
{
    if (g_commandSocket == nullptr || address->sa_family != AF_INET) {
        return RealBind(fd, address, length);
    }
    g_commandSocket->listener = fd;
    return g_commandSocket->FailAt(Fault::BIND, EADDRINUSE) ? -1 : 0;
}

extern "C" int RealListen(int, int) __asm__("__real_listen");
extern "C" int WrapListen(int, int) __asm__("__wrap_listen");
extern "C" int WrapListen(int fd, int backlog)
{
    if (g_commandSocket == nullptr || g_commandSocket->listener != fd) {
        return RealListen(fd, backlog);
    }
    return g_commandSocket->FailAt(Fault::LISTEN, EOPNOTSUPP) ? -1 : 0;
}

extern "C" int RealAccept(int, sockaddr *, socklen_t *) __asm__("__real_accept");
extern "C" int WrapAccept(int, sockaddr *, socklen_t *) __asm__("__wrap_accept");
extern "C" int WrapAccept(int fd, sockaddr *address, socklen_t *length)
{
    if (g_commandSocket == nullptr || fd != g_commandSocket->listener) {
        return RealAccept(fd, address, length);
    }
    return g_commandSocket->FailAt(Fault::ACCEPT, EINTR) ? -1 : g_commandSocket->accepted;
}

extern "C" ssize_t RealRead(int, void *, size_t) __asm__("__real_read");
extern "C" ssize_t WrapRead(int, void *, size_t) __asm__("__wrap_read");
extern "C" ssize_t WrapRead(int fd, void *buffer, size_t size)
{
    if (g_commandSocket != nullptr && fd == g_commandSocket->accepted && fd >= 0) {
        if (g_commandSocket->FailAt(Fault::READ, ECONNRESET)) {
            return -1;
        }
        // Deliver the event after the command was parsed and before reading EOF.
        if (g_commandSocket->received) {
            TcpServer::getInstance().TcpServerWrite(g_commandSocket->event);
        }
        g_commandSocket->received = true;
    }
    return RealRead(fd, buffer, size);
}

class TcpServerTest : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_EQ(uv_loop_init(&loop_), 0);
        auto release = [](uv_async_t *handle) {
            *static_cast<bool *>(handle->data) = true;
        };
        ASSERT_EQ(uv_async_init(&loop_, &release_, release), 0);
        release_.data = &released_;
        ASSERT_EQ(uv_async_init(&loop_, &input_, [](uv_async_t *) {}), 0);
        g_inputSignal = &input_;
        g_releaseHandle = &release_;
    }

    void TearDown() override
    {
        g_inputSignal = previousInput_;
        g_releaseHandle = previousRelease_;
        g_inputStr.clear();
        TcpServer::getInstance().SetServerState(false);
        uv_walk(&loop_, [](uv_handle_t *handle, void *) { uv_close(handle, nullptr); }, nullptr);
        uv_run(&loop_, UV_RUN_DEFAULT);
        EXPECT_EQ(uv_loop_close(&loop_), 0);
    }

    void CheckCommand(const std::string &command, const std::string &event, const std::string &expected,
                      Fault fault = Fault::NONE)
    {
        SCOPED_TRACE(command + " / " + event);
        int pair[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
        ASSERT_EQ(write(pair[1], command.data(), command.size()), static_cast<ssize_t>(command.size()));
        ASSERT_EQ(shutdown(pair[1], SHUT_WR), 0);
        CommandSocket connection {-1, pair[0], event, false, fault};
        g_commandSocket = &connection;
        TcpServer::getInstance().StartTcpServer(nullptr);
        g_commandSocket = nullptr;
        EXPECT_TRUE(connection.received);
        EXPECT_TRUE(TcpServer::getInstance().IsServerActive());
        char reply[128] {};
        auto bytes = recv(pair[1], reply, sizeof(reply), MSG_DONTWAIT);
        close(pair[1]);
        EXPECT_GT(bytes, 0);
        EXPECT_EQ(std::string(reply), "connect success" + expected);
        EXPECT_EQ(connection.fault, Fault::NONE);
        if (fault == Fault::NONE && uv_is_active(reinterpret_cast<uv_handle_t *>(&input_))) {
            EXPECT_STREQ(static_cast<const char *>(input_.data), command.c_str());
        } else {
            EXPECT_EQ(input_.data, nullptr);
        }
        free(input_.data);
        input_.data = nullptr;
        g_inputStr.clear();
    }

    bool released_ {false};
    uv_loop_t loop_ {};
    uv_async_t release_ {};
    uv_async_t input_ {};
    uv_async_t *previousInput_ {g_inputSignal};
    uv_async_t *previousRelease_ {g_releaseHandle};
};

TEST_F(TcpServerTest, ConnectionFailuresSignalRelease)
{
    auto checkFailure = [this](Fault fault) {
        SCOPED_TRACE(static_cast<int>(fault));
        CommandSocket connection;
        connection.fault = fault;
        released_ = false;
        g_commandSocket = &connection;
        TcpServer::getInstance().StartTcpServer(nullptr);
        g_commandSocket = nullptr;
        uv_run(&loop_, UV_RUN_NOWAIT);
        ASSERT_EQ(connection.fault, Fault::NONE);
        EXPECT_TRUE(released_);
        EXPECT_EQ(input_.data, nullptr);
    };

    // Only accept assigns cfd. Confirm that it returned -1 before testing failures that leave cfd untouched.
    ASSERT_NO_FATAL_FAILURE(checkFailure(Fault::ACCEPT));
    for (auto fault : {Fault::LISTEN, Fault::BIND, Fault::SOCKET}) {
        checkFailure(fault);
    }
}

TEST_F(TcpServerTest, ReadFailureAndEmptyMessageDoNotSubmitCommands)
{
    for (auto fault : {Fault::READ, Fault::NONE}) {
        int pair[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
        if (fault == Fault::NONE) {
            ASSERT_EQ(write(pair[1], "", 1), 1);
        }
        ASSERT_EQ(shutdown(pair[1], SHUT_WR), 0);
        CommandSocket connection {-1, pair[0], "", false, fault};
        released_ = false;
        g_commandSocket = &connection;
        TcpServer::getInstance().StartTcpServer(nullptr);
        g_commandSocket = nullptr;
        close(pair[1]);
        uv_run(&loop_, UV_RUN_NOWAIT);
        EXPECT_EQ(connection.fault, Fault::NONE);
        EXPECT_EQ(connection.received, fault == Fault::NONE);
        EXPECT_TRUE(released_);
        EXPECT_EQ(input_.data, nullptr);
    }
}

TEST_F(TcpServerTest, InactiveHandlesDoNotQueueInputOrReleaseCallbacks)
{
    uv_close(reinterpret_cast<uv_handle_t *>(&input_), nullptr);
    uv_close(reinterpret_cast<uv_handle_t *>(&release_), nullptr);
    ASSERT_EQ(uv_run(&loop_, UV_RUN_DEFAULT), 0);
    CheckCommand("list 1", "InputOnMessage", "list 1");
    EXPECT_EQ(uv_run(&loop_, UV_RUN_NOWAIT), 0);
    EXPECT_FALSE(released_);
}

TEST_F(TcpServerTest, NumericSessionRejectsSocketCreationFailure)
{
    std::string port = "12345";
    Session session(0, port);
    CommandSocket connection;
    connection.fault = Fault::SOCKET;
    g_commandSocket = &connection;
    int result = session.CreateSocket();
    g_commandSocket = nullptr;
    EXPECT_EQ(connection.fault, Fault::NONE);
    EXPECT_EQ(result, -1);
    EXPECT_EQ(session.GetSocketStateString(), "closed");
}

TEST_F(TcpServerTest, FailedCommandCopyLeavesInputEmpty)
{
    CheckCommand("list 1", "unexpected", "", Fault::COPY);
    uv_run(&loop_, UV_RUN_NOWAIT);
    EXPECT_TRUE(released_);
    EXPECT_EQ(input_.data, nullptr);
}

TEST_F(TcpServerTest, RepliesFollowCommandOwner)
{
    CheckCommand("bad-command", "inner", "error cmd");
    CheckCommand("cp-stop", "inner", "cp-stop");
    CheckCommand("list 1", "InputOnMessage", "list 1");
    CheckCommand("list 1", "SocketOnMessage", "");
    CheckCommand("run", "InputOnMessage", "");
    CheckCommand("run", "SocketOnMessage", "run");
    CheckCommand("run", "unexpected", "");
}
}  // namespace
}  // namespace OHOS::ArkCompiler::Toolchain

#endif
