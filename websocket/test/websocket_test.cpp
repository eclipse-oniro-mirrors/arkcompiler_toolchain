/**
 * Copyright (c) 2023-2026 Huawei Device Co., Ltd.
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

#include <algorithm>
#include <arpa/inet.h>
#include <climits>
#include <csignal>
#include <fcntl.h>
#ifdef WEBSOCKET_TEST_WRAP_IO
#include <chrono>
#include <future>
#include <thread>
#endif
#include <securec.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "gtest/gtest.h"
#include "client/websocket_client.h"
#include "common/log_wrapper.h"
#include "handshake_helper.h"
#include "server/websocket_server.h"

using namespace OHOS::ArkCompiler::Toolchain;

namespace panda::test {
class WebSocketTest : public testing::Test {
public:
    static void SetUpTestCase()
    {
        GTEST_LOG_(INFO) << "SetUpTestCase";
        if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
            GTEST_LOG_(ERROR) << "Reset SIGPIPE failed.";
        }
    }

    static void TearDownTestCase()
    {
        GTEST_LOG_(INFO) << "TearDownCase";
    }

    void SetUp() override
    {
    }

    void TearDown() override
    {
    }

#if defined(OHOS_PLATFORM)
    static constexpr char UNIX_DOMAIN_PATH_1[] = "server.sock_1";
    static constexpr char UNIX_DOMAIN_PATH_2[] = "server.sock_2";
    static constexpr char UNIX_DOMAIN_PATH_3[] = "server.sock_3";
#endif
    static constexpr char HELLO_SERVER[]    = "hello server";
    static constexpr char HELLO_CLIENT[]    = "hello client";
    static constexpr char SERVER_OK[]       = "server ok";
    static constexpr char CLIENT_OK[]       = "client ok";
    static constexpr char QUIT[]            = "quit";
    static constexpr char PING[]            = "ping";
    static constexpr int TCP_PORT           = 9230;
    static constexpr uint32_t timeoutSeconds = 5;
    static constexpr int portOffsetFdFail = 7;
    static constexpr rlim_t exhaustedFdLimit = 2;
    static const std::string LONG_MSG;
    static const std::string LONG_LONG_MSG;
};

const std::string WebSocketTest::LONG_MSG       = std::string(1000, 'f');
const std::string WebSocketTest::LONG_LONG_MSG  = std::string(0xfffff, 'f');

HWTEST_F(WebSocketTest, ConnectWebSocketTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket;
    bool ret = false;
#if defined(OHOS_PLATFORM)
    int appPid = getpid();
    ret = serverSocket.InitUnixWebSocket(UNIX_DOMAIN_PATH_1 + std::to_string(appPid), 5);
#else
    ret = serverSocket.InitTcpWebSocket(TCP_PORT, 5);
#endif
    ASSERT_TRUE(ret);
    pid_t pid = fork();
    if (pid == 0) {
        // subprocess, handle client connect and recv/send message
        // note: EXPECT/ASSERT produce errors in subprocess that can not lead to failure of testcase in mainprocess,
        //       so testcase still success finally.
        WebSocketClient clientSocket;
        bool retClient = false;
#if defined(OHOS_PLATFORM)
        retClient = clientSocket.InitToolchainWebSocketForSockName(UNIX_DOMAIN_PATH_1 + std::to_string(appPid), 5);
#else
        retClient = clientSocket.InitToolchainWebSocketForPort(TCP_PORT, 5);
#endif
        ASSERT_TRUE(retClient);
        retClient = clientSocket.ClientSendWSUpgradeReq();
        ASSERT_TRUE(retClient);
        retClient = clientSocket.ClientRecvWSUpgradeRsp();
        ASSERT_TRUE(retClient);
        retClient = clientSocket.SendReply(HELLO_SERVER);
        EXPECT_TRUE(retClient);
        std::string recv = clientSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), HELLO_CLIENT), 0);
        if (strcmp(recv.c_str(), HELLO_CLIENT) == 0) {
            retClient = clientSocket.SendReply(CLIENT_OK);
            EXPECT_TRUE(retClient);
        }
        retClient = clientSocket.SendReply(LONG_MSG);
        EXPECT_TRUE(retClient);
        recv = clientSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), SERVER_OK), 0);
        if (strcmp(recv.c_str(), SERVER_OK) == 0) {
            retClient = clientSocket.SendReply(CLIENT_OK);
            EXPECT_TRUE(retClient);
        }
        retClient = clientSocket.SendReply(LONG_LONG_MSG);
        EXPECT_TRUE(retClient);
        recv = clientSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), SERVER_OK), 0);
        if (strcmp(recv.c_str(), SERVER_OK) == 0) {
            retClient = clientSocket.SendReply(CLIENT_OK);
            EXPECT_TRUE(retClient);
        }
        retClient = clientSocket.SendReply(PING, FrameType::PING); // send a ping frame and wait for pong frame
        EXPECT_TRUE(retClient);
        recv = clientSocket.Decode(); // get the pong frame
        EXPECT_EQ(strcmp(recv.c_str(), ""), 0); // pong frame has no data
        retClient = clientSocket.SendReply(QUIT);
        EXPECT_TRUE(retClient);
        clientSocket.Close();
        exit(0);
    } else if (pid > 0) {
        // mainprocess, handle server connect and recv/send message
        auto openCallBack = []() -> void {
            GTEST_LOG_(INFO) << "ConnectWebSocketTest connection is open.";
        };
        serverSocket.SetOpenConnectionCallback(openCallBack);

        ret = serverSocket.AcceptNewConnection();
        ASSERT_TRUE(ret);
        std::string recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), HELLO_SERVER), 0);
        serverSocket.SendReply(HELLO_CLIENT);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), CLIENT_OK), 0);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), LONG_MSG.c_str()), 0);
        serverSocket.SendReply(SERVER_OK);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), CLIENT_OK), 0);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), LONG_LONG_MSG.c_str()), 0);
        serverSocket.SendReply(SERVER_OK);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), CLIENT_OK), 0);
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), PING), 0); // the ping frame has "PING" and send a pong frame
        recv = serverSocket.Decode();
        EXPECT_EQ(strcmp(recv.c_str(), QUIT), 0);
        serverSocket.Close();
    } else {
        std::cerr << "ConnectWebSocketTest::fork failed, error = "
                  << errno << ", desc = " << strerror(errno) << std::endl;
    }
}

HWTEST_F(WebSocketTest, ReConnectWebSocketTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket;
    bool ret = false;
#if defined(OHOS_PLATFORM)
    int appPid = getpid();
    ret = serverSocket.InitUnixWebSocket(UNIX_DOMAIN_PATH_2 + std::to_string(appPid), 5);
#else
    ret = serverSocket.InitTcpWebSocket(TCP_PORT, 5);
#endif
    ASSERT_TRUE(ret);
    for (int i = 0; i < 5; i++) {
        pid_t pid = fork();
        if (pid == 0) {
            // subprocess, handle client connect and recv/send message
            // note: EXPECT/ASSERT produce errors in subprocess that can not lead to failure of testcase in mainprocess,
            //       so testcase still success finally.
            WebSocketClient clientSocket;
            bool retClient = false;
#if defined(OHOS_PLATFORM)
            retClient = clientSocket.InitToolchainWebSocketForSockName(UNIX_DOMAIN_PATH_2 + std::to_string(appPid), 5);
#else
            retClient = clientSocket.InitToolchainWebSocketForPort(TCP_PORT, 5);
#endif
            ASSERT_TRUE(retClient);
            retClient = clientSocket.ClientSendWSUpgradeReq();
            ASSERT_TRUE(retClient);
            retClient = clientSocket.ClientRecvWSUpgradeRsp();
            ASSERT_TRUE(retClient);
            retClient = clientSocket.SendReply(HELLO_SERVER + std::to_string(i));
            EXPECT_TRUE(retClient);
            std::string recv = clientSocket.Decode();
            EXPECT_EQ(strcmp(recv.c_str(), (HELLO_CLIENT + std::to_string(i)).c_str()), 0);
            if (strcmp(recv.c_str(), (HELLO_CLIENT + std::to_string(i)).c_str()) == 0) {
                retClient = clientSocket.SendReply(CLIENT_OK + std::to_string(i));
                EXPECT_TRUE(retClient);
            }
            clientSocket.Close();
            exit(0);
        } else if (pid > 0) {
            // mainprocess, handle server connect and recv/send message
            ret = serverSocket.AcceptNewConnection();
            ASSERT_TRUE(ret);
            std::string recv = serverSocket.Decode();
            EXPECT_EQ(strcmp(recv.c_str(), (HELLO_SERVER + std::to_string(i)).c_str()), 0);
            serverSocket.SendReply(HELLO_CLIENT + std::to_string(i));
            recv = serverSocket.Decode();
            EXPECT_EQ(strcmp(recv.c_str(), (CLIENT_OK + std::to_string(i)).c_str()), 0);
            while (serverSocket.IsConnected()) {
                serverSocket.Decode();
            }
        } else {
            std::cerr << "ReConnectWebSocketTest::fork failed, error = "
                      << errno << ", desc = " << strerror(errno) << std::endl;
        }
    }
    serverSocket.Close();
}

HWTEST_F(WebSocketTest, ClientAbnormalTest, testing::ext::TestSize.Level0)
{
    WebSocketClient clientSocket;
    ASSERT_STREQ(clientSocket.GetSocketStateString().c_str(), "closed");
    ASSERT_FALSE(clientSocket.ClientSendWSUpgradeReq());
    ASSERT_FALSE(clientSocket.ClientRecvWSUpgradeRsp());
    ASSERT_FALSE(clientSocket.SendReply(HELLO_SERVER));
}

HWTEST_F(WebSocketTest, ServerAbnormalTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket;
    // No connection established, the function returns directly.
    serverSocket.Close();
    ASSERT_FALSE(serverSocket.AcceptNewConnection());

#if defined(OHOS_PLATFORM)
    int appPid = getpid();
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(UNIX_DOMAIN_PATH_3 + std::to_string(appPid), 5));
#else
    ASSERT_TRUE(serverSocket.InitTcpWebSocket(TCP_PORT, 5));
#endif
    pid_t pid = fork();
    if (pid == 0) {
        WebSocketClient clientSocket;
        auto closeCallBack = []() -> void {
            GTEST_LOG_(INFO) << "ServerAbnormalTest client connection is closed.";
        };
        clientSocket.SetCloseConnectionCallback(closeCallBack);

#if defined(OHOS_PLATFORM)
        ASSERT_TRUE(clientSocket.InitToolchainWebSocketForSockName(UNIX_DOMAIN_PATH_3 + std::to_string(appPid), 5));
        // state is not UNITED, the function returns directly.
        ASSERT_TRUE(clientSocket.InitToolchainWebSocketForSockName(UNIX_DOMAIN_PATH_3 + std::to_string(appPid), 5));
#else
        ASSERT_TRUE(clientSocket.InitToolchainWebSocketForPort(TCP_PORT, 5));
        // state is not UNITED, the function returns directly.
        ASSERT_TRUE(clientSocket.InitToolchainWebSocketForPort(TCP_PORT, 5));
#endif
        ASSERT_TRUE(clientSocket.ClientSendWSUpgradeReq());
        ASSERT_FALSE(clientSocket.ClientRecvWSUpgradeRsp());
        exit(0);
    } else if (pid > 0) {
        auto failCallBack = []() -> void {
            GTEST_LOG_(INFO) << "ServerAbnormalTest server connection is failed.";
        };
        serverSocket.SetFailConnectionCallback(failCallBack);
        auto notValidCallBack = [](const HttpRequest&) -> bool {
            GTEST_LOG_(INFO) << "ServerAbnormalTest server connection request is not valid.";
            return false;
        };
        serverSocket.SetValidateConnectionCallback(notValidCallBack);
        ASSERT_FALSE(serverSocket.AcceptNewConnection());
        int status;
        waitpid(pid, &status, 0);
        ASSERT_EQ(status, 0);
        serverSocket.Close();
    } else {
        std::cerr << "ServerAbnormalTest::fork failed, error = "
                  << errno << ", desc = " << strerror(errno) << std::endl;
    }
}

HWTEST_F(WebSocketTest, InitUnixWebSocketWithValidSocketfdTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer serverSocket;
    int sockfd[2];
    bool ret = false;
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ret = serverSocket.InitUnixWebSocket(sockfd[0]);
    ASSERT_TRUE(ret);
    ret = serverSocket.InitUnixWebSocket(sockfd[1]);
    ASSERT_TRUE(ret);
    serverSocket.Close();
    close(sockfd[0]);
    close(sockfd[1]);
#endif
}

HWTEST_F(WebSocketTest, InitUnixWebSocketWithInvalidFdTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer invalidFdServerSocket;
    bool ret = invalidFdServerSocket.InitUnixWebSocket(-1);
    ASSERT_FALSE(ret);
#endif
}

HWTEST_F(WebSocketTest, InitUnixWebSocketNormalInitCloseTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer normalServerSocket;
    int sockfd[2];
    bool ret = false;
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ret = normalServerSocket.InitUnixWebSocket(sockfd[0]);
    ASSERT_TRUE(ret);
    normalServerSocket.Close();
    close(sockfd[0]);
    close(sockfd[1]);
#endif
}

HWTEST_F(WebSocketTest, InitUnixWebSocketWithClosedFdTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer closedFdServerSocket;
    int closedFd = socket(AF_UNIX, SOCK_STREAM, 0);
    ASSERT_GE(closedFd, 0);
    close(closedFd);
    bool ret = closedFdServerSocket.InitUnixWebSocket(closedFd);
    ASSERT_FALSE(ret);
#endif
}

HWTEST_F(WebSocketTest, ConnectUnixWebSocketBySocketpairTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer serverSocket;
    int sockfd[2];
    bool ret = false;
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(sockfd[0]));
    pid_t pid = fork();
    if (pid == 0) {
        const char* upgradeRequest = "GET / HTTP/1.1\r\n"
                                     "Host: localhost\r\n"
                                     "Upgrade: websocket\r\n"
                                     "Connection: Upgrade\r\n"
                                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                     "Sec-WebSocket-Version: 13\r\n"
                                     "\r\n";
        ssize_t sent = send(sockfd[1], upgradeRequest, strlen(upgradeRequest), 0);
        ASSERT_EQ(sent, static_cast<ssize_t>(strlen(upgradeRequest)));
        char buffer[1024] = {0};
        ssize_t received = recv(sockfd[1], buffer, sizeof(buffer) - 1, 0);
        ASSERT_GT(received, 0);
        close(sockfd[1]);
        exit(0);
    } else if (pid > 0) {
        ret = serverSocket.ConnectUnixWebSocketBySocketpair();
        ASSERT_TRUE(ret);
        int status;
        waitpid(pid, &status, 0);
        ASSERT_EQ(status, 0);
        serverSocket.Close();
    } else {
        std::cerr << "ConnectUnixWebSocketBySocketpairTest::fork failed, error = "
                  << errno << ", desc = " << strerror(errno) << std::endl;
    }
    close(sockfd[0]);
#endif
}

HWTEST_F(WebSocketTest, ConnectUnixWebSocketBySocketpairFailedTest, testing::ext::TestSize.Level0)
{
#if defined(OHOS_PLATFORM)
    WebSocketServer serverSocket;
    int sockfd[2];
    bool ret = false;
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(sockfd[0]));
    pid_t pid = fork();
    if (pid == 0) {
        const char* invalidRequest = "GET / HTTP/1.1\r\n"
                                     "Host: localhost\r\n"
                                     "\r\n";
        ssize_t sent = send(sockfd[1], invalidRequest, strlen(invalidRequest), 0);
        ASSERT_EQ(sent, static_cast<ssize_t>(strlen(invalidRequest)));
        char buffer[1024] = {0};
        ssize_t received = recv(sockfd[1], buffer, sizeof(buffer) - 1, 0);
        ASSERT_GT(received, 0);
        close(sockfd[1]);
        exit(0);
    } else if (pid > 0) {
        ret = serverSocket.ConnectUnixWebSocketBySocketpair();
        ASSERT_FALSE(ret);
        int status;
        waitpid(pid, &status, 0);
        ASSERT_EQ(status, 0);
        serverSocket.Close();
    } else {
        std::cerr << "ConnectUnixWebSocketBySocketpairHandshakeFailedTest::fork failed, error = "
                  << errno << ", desc = " << strerror(errno) << std::endl;
    }
    close(sockfd[0]);
#endif
}

HWTEST_F(WebSocketTest, InitTcpWebSocketInvalidPortTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket;
    bool ret = false;
    ret = serverSocket.InitTcpWebSocket(-1, 5);
    ASSERT_FALSE(ret);
}

HWTEST_F(WebSocketTest, InitTcpWebSocketAlreadyInitedTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket;
    bool ret = false;
    ret = serverSocket.InitTcpWebSocket(TCP_PORT, 5);
    ASSERT_TRUE(ret);
    ret = serverSocket.InitTcpWebSocket(TCP_PORT, 5);
    ASSERT_TRUE(ret);
    serverSocket.Close();
}

HWTEST_F(WebSocketTest, InitTcpWebSocketPortInUseTest, testing::ext::TestSize.Level0)
{
    WebSocketServer serverSocket1;
    WebSocketServer serverSocket2;
    bool ret = false;
    ret = serverSocket1.InitTcpWebSocket(TCP_PORT + 2, 5);
    ASSERT_TRUE(ret);
    ret = serverSocket2.InitTcpWebSocket(TCP_PORT + 2, 5);
    ASSERT_FALSE(ret);
    serverSocket1.Close();
}

HWTEST_F(WebSocketTest, InitToolchainWebSocketForPortTest, testing::ext::TestSize.Level0)
{
    bool ret = false;
    WebSocketClient clientSocket1;
    ret = clientSocket1.InitToolchainWebSocketForPort(-1, 5);
    ASSERT_FALSE(ret);
    WebSocketClient clientSocket2;
    struct rlimit originalLimit;
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &originalLimit), 0);
    struct rlimit newLimit;
    newLimit.rlim_cur = 2;
    newLimit.rlim_max = originalLimit.rlim_max;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &newLimit), 0);
    std::vector<int> dummyFds;
    int fd;
    while ((fd = open("/dev/null", O_RDONLY)) >= 0) {
        dummyFds.push_back(fd);
    }
    ret = clientSocket2.InitToolchainWebSocketForPort(8080, 5);
    ASSERT_FALSE(ret);
    for (int dummyFd : dummyFds) {
        close(dummyFd);
    }
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &originalLimit), 0);
}

namespace {
/* A descriptor number at or above the soft limit can never be open, so it is invalid by construction. */
int NeverOpenedDescriptor()
{
    struct rlimit limit;
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0 || limit.rlim_cur == RLIM_INFINITY ||
        limit.rlim_cur > INT_MAX) {
        return INT_MAX;  // INT_MAX: fallback that is never a valid descriptor
    }
    return static_cast<int>(limit.rlim_cur);
}

constexpr char UNIX_SOCKET_FAIL_PATH[] = "server.sock_socket_fail";
constexpr char DEV_NULL_PATH[]           = "/dev/null";
constexpr char UNIX_BIND_FAIL_PATH[]   = "server.sock_bind_fail";

/* Lowers RLIMIT_NOFILE for the lifetime of the scope so a failed assertion cannot leak the limit. */
class ScopedFdLimit {
public:
    explicit ScopedFdLimit(rlim_t softLimit) : original_()
    {
        if (getrlimit(RLIMIT_NOFILE, &original_) == 0) {
            struct rlimit newLimit = original_;
            newLimit.rlim_cur = softLimit;
            (void)setrlimit(RLIMIT_NOFILE, &newLimit);
        }
    }

    ~ScopedFdLimit()
    {
        (void)setrlimit(RLIMIT_NOFILE, &original_);
    }

    ScopedFdLimit(const ScopedFdLimit&) = delete;
    ScopedFdLimit& operator=(const ScopedFdLimit&) = delete;

private:
    struct rlimit original_;
};

/* WebSocketBase keeps the error helpers protected, so a probe exposes them for testing. */
class WebSocketBaseProbe : public WebSocketBase {
public:
    using WebSocketBase::GetSocketError;
    using WebSocketBase::IsRetryableSocketError;

protected:
    bool ValidateIncomingFrame(const WebSocketFrame& wsFrame) const override
    {
        return wsFrame.mask == 1;
    }

    std::string CreateFrame([[maybe_unused]] bool isLast,
                            [[maybe_unused]] FrameType frameType) const override
    {
        return std::string();
    }

    std::string CreateFrame([[maybe_unused]] bool isLast,
                            [[maybe_unused]] FrameType frameType,
                            const std::string& payload) const override
    {
        return payload;
    }

    std::string CreateFrame([[maybe_unused]] bool isLast,
                            [[maybe_unused]] FrameType frameType,
                            std::string&& payload) const override
    {
        return payload;
    }

    bool DecodeMessage([[maybe_unused]] WebSocketFrame& wsFrame) const override
    {
        return true;
    }
};
}  // namespace

HWTEST_F(WebSocketTest, GetSocketErrorTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    errno = 0;
    char buf = 0;
    /* recv on a descriptor that was never opened must surface EBADF. */
    ASSERT_EQ(recv(NeverOpenedDescriptor(), &buf, sizeof(buf), 0), -1);
    ASSERT_EQ(WebSocketBaseProbe::GetSocketError(), EBADF);
#endif
}

HWTEST_F(WebSocketTest, IsRetryableSocketErrorTest, testing::ext::TestSize.Level1)
{
#if defined(WINDOWS_PLATFORM)
    ASSERT_TRUE(WebSocketBaseProbe::IsRetryableSocketError(WSAEINTR));
    ASSERT_TRUE(WebSocketBaseProbe::IsRetryableSocketError(WSAEWOULDBLOCK));
    ASSERT_FALSE(WebSocketBaseProbe::IsRetryableSocketError(WSAECONNRESET));
#else
    ASSERT_TRUE(WebSocketBaseProbe::IsRetryableSocketError(EINTR));
    ASSERT_TRUE(WebSocketBaseProbe::IsRetryableSocketError(EAGAIN));
    ASSERT_FALSE(WebSocketBaseProbe::IsRetryableSocketError(ECONNRESET));
    ASSERT_FALSE(WebSocketBaseProbe::IsRetryableSocketError(EACCES));
#endif
}

HWTEST_F(WebSocketTest, ConnectUnixWebSocketPeerClosedTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer serverSocket;
    int sockfd[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(sockfd[0]));
    /* Closing the peer makes recv report an orderly shutdown instead of an error. */
    close(sockfd[1]);
    ASSERT_FALSE(serverSocket.ConnectUnixWebSocketBySocketpair());
    serverSocket.Close();
#endif
}

HWTEST_F(WebSocketTest, ConnectUnixWebSocketNotSocketTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer serverSocket;
    int fd = open(DEV_NULL_PATH, O_RDONLY);
    ASSERT_GE(fd, 0);
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(fd));
    /* recv on a plain file descriptor fails with ENOTSOCK, which is not retryable. */
    ASSERT_FALSE(serverSocket.ConnectUnixWebSocketBySocketpair());
    serverSocket.Close();
#endif
}

HWTEST_F(WebSocketTest, InitTcpWebSocketWithNoFreeFdTest, testing::ext::TestSize.Level1)
{
    WebSocketServer serverSocket;
    {
        ScopedFdLimit minFdLimit(exhaustedFdLimit);
        /* Without a free descriptor socket() fails, and the code must still be reported. */
        ASSERT_FALSE(serverSocket.InitTcpWebSocket(TCP_PORT + portOffsetFdFail, timeoutSeconds));
    }
    ASSERT_TRUE(serverSocket.InitTcpWebSocket(TCP_PORT + portOffsetFdFail, timeoutSeconds));
    serverSocket.Close();
}

HWTEST_F(WebSocketTest, InitUnixWebSocketWithNoFreeFdTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer serverSocket;
    std::string path = std::string(UNIX_SOCKET_FAIL_PATH) + std::to_string(getpid());
    {
        ScopedFdLimit minFdLimit(exhaustedFdLimit);
        ASSERT_FALSE(serverSocket.InitUnixWebSocket(path, timeoutSeconds));
    }
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(path, timeoutSeconds));
    serverSocket.Close();
#endif
}

HWTEST_F(WebSocketTest, InitUnixWebSocketBindFailedTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer firstSocket;
    WebSocketServer secondSocket;
    std::string path = std::string(UNIX_BIND_FAIL_PATH) + std::to_string(getpid());
    ASSERT_TRUE(firstSocket.InitUnixWebSocket(path, timeoutSeconds));
    /* Abstract socket names collide, so the second bind reports the address in use. */
    ASSERT_FALSE(secondSocket.InitUnixWebSocket(path, timeoutSeconds));
    firstSocket.Close();
#endif
}

HWTEST_F(WebSocketTest, InitUnixWebSocketFcntlFailedTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer serverSocket;
    /* fcntl on a descriptor that was never opened fails, and strerror receives that code. */
    ASSERT_FALSE(serverSocket.InitUnixWebSocket(NeverOpenedDescriptor()));
#endif
}

HWTEST_F(WebSocketTest, CloseServerSocketFailedTest, testing::ext::TestSize.Level1)
{
#if !defined(WINDOWS_PLATFORM)
    WebSocketServer serverSocket;
    int sockfd[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockfd), 0);
    ASSERT_TRUE(serverSocket.InitUnixWebSocket(sockfd[0]));
    /* This init path keeps serverFd_ unset, so Close reports the shutdown failure. */
    serverSocket.Close();
    /* Close leaves the connection fd to the destructor, so only the peer is closed here. */
    ASSERT_EQ(close(sockfd[1]), 0);
#endif
}

}  // namespace panda::test

namespace OHOS::ArkCompiler::Toolchain {
std::string StripFormatString(const char *fmt);

namespace {
#ifdef WEBSOCKET_TEST_WRAP_IO
// Faults affect only the next matching operation on the test thread.
enum class SocketFault { NONE, RANDOM, ENCODE, RECEIVE, RETRY, SEND, OPTION, LISTEN, ADDRESS };
thread_local SocketFault g_fault = SocketFault::NONE;
thread_local int g_option = 0;
thread_local std::promise<void> *g_handshakeRead = nullptr;

class ScopedSocketFault {
public:
    explicit ScopedSocketFault(SocketFault fault, int option = 0)
    {
        g_fault = fault;
        g_option = option;
    }

    ~ScopedSocketFault()
    {
        g_fault = SocketFault::NONE;
    }
};

bool ConsumeFault(SocketFault fault)
{
    if (g_fault != fault) {
        return false;
    }
    g_fault = SocketFault::NONE;
    errno = EIO;
    return true;
}

extern "C" int RealRandom(unsigned char *, int) __asm__("__real_RAND_bytes");
extern "C" int WrapRandom(unsigned char *, int) __asm__("__wrap_RAND_bytes");
extern "C" int WrapRandom(unsigned char *bytes, int length)
{
    return ConsumeFault(SocketFault::RANDOM) ? 0 : RealRandom(bytes, length);
}

extern "C" int RealEncode(unsigned char *, const unsigned char *, int) __asm__("__real_EVP_EncodeBlock");
extern "C" int WrapEncode(unsigned char *, const unsigned char *, int) __asm__("__wrap_EVP_EncodeBlock");
extern "C" int WrapEncode(unsigned char *dst, const unsigned char *src, int length)
{
    return ConsumeFault(SocketFault::ENCODE) ? -1 : RealEncode(dst, src, length);
}

extern "C" ssize_t RealRecv(int, void *, size_t, int) __asm__("__real_recv");
extern "C" ssize_t WrapRecv(int, void *, size_t, int) __asm__("__wrap_recv");
extern "C" ssize_t WrapRecv(int fd, void *buffer, size_t length, int flags)
{
    if (g_handshakeRead != nullptr) {
        g_handshakeRead->set_value();
        g_handshakeRead = nullptr;
    }
    if (ConsumeFault(SocketFault::RETRY)) {
        errno = g_option;
        return -1;
    }
    return ConsumeFault(SocketFault::RECEIVE) ? -1 : RealRecv(fd, buffer, length, flags);
}

extern "C" ssize_t RealSend(int, const void *, size_t, int) __asm__("__real_send");
extern "C" ssize_t WrapSend(int, const void *, size_t, int) __asm__("__wrap_send");
extern "C" ssize_t WrapSend(int fd, const void *buffer, size_t length, int flags)
{
    return ConsumeFault(SocketFault::SEND) ? -1 : RealSend(fd, buffer, length, flags);
}

extern "C" int RealSetOption(int, int, int, const void *, socklen_t) __asm__("__real_setsockopt");
extern "C" int WrapSetOption(int, int, int, const void *, socklen_t) __asm__("__wrap_setsockopt");
extern "C" int WrapSetOption(int fd, int level, int option, const void *value, socklen_t length)
{
    if (option == g_option && ConsumeFault(SocketFault::OPTION)) {
        return -1;
    }
    return RealSetOption(fd, level, option, value, length);
}

extern "C" int RealListen(int, int) __asm__("__real_listen");
extern "C" int WrapListen(int, int) __asm__("__wrap_listen");
extern "C" int WrapListen(int fd, int backlog)
{
    return ConsumeFault(SocketFault::LISTEN) ? -1 : RealListen(fd, backlog);
}

extern "C" int RealParseAddress(int, const char *, void *) __asm__("__real_inet_pton");
extern "C" int WrapParseAddress(int, const char *, void *) __asm__("__wrap_inet_pton");
extern "C" int WrapParseAddress(int family, const char *address, void *result)
{
    return ConsumeFault(SocketFault::ADDRESS) ? 0 : RealParseAddress(family, address, result);
}
#endif

constexpr char UPGRADE[] = "GET / HTTP/1.1\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
                           "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
class HandshakeTest : public testing::Test {
protected:
    void SetUp() override
    {
        int sockets[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
        peer_ = sockets[1];
        ASSERT_TRUE(server_.InitUnixWebSocket(sockets[0]));
    }

    void TearDown() override
    {
        server_.Close();
        if (peer_ >= 0) {
            close(peer_);
            peer_ = -1;
        }
    }

    WebSocketServer server_;
    int peer_ {-1};
};

TEST_F(HandshakeTest, BothKeyEncodersMatchHandshakeExample)
{
    using Encoder = WebSocketKeyEncoder;
    unsigned char key[Encoder::KEY_LENGTH + 1] = "dGhlIHNhbXBsZSBub25jZQ==";
    unsigned char encoded[Encoder::ENCODED_KEY_LEN + 1] {};
    ASSERT_TRUE(Encoder::EncodeKey(key, encoded));
    EXPECT_STREQ(reinterpret_cast<char *>(encoded), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    unsigned char fromView[Encoder::ENCODED_KEY_LEN + 1] {};
    ASSERT_TRUE(Encoder::EncodeKey("dGhlIHNhbXBsZSBub25jZQ==", fromView));
    EXPECT_STREQ(reinterpret_cast<char *>(encoded), reinterpret_cast<char *>(fromView));
    char generated[Encoder::KEY_LENGTH + 1] {};
    ASSERT_TRUE(Encoder::GenerateRandomSecWSKey(generated));
    EXPECT_EQ(std::string(generated).size(), Encoder::KEY_LENGTH);
}

TEST_F(HandshakeTest, AcceptWithoutListenerPreservesSocketPairForUpgrade)
{
    EXPECT_FALSE(server_.AcceptNewConnection());
    EXPECT_FALSE(server_.IsConnected());
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_FALSE(server_.AcceptNewConnection());
    EXPECT_TRUE(server_.IsConnected());
}

TEST_F(HandshakeTest, DestroyingListenerReleasesLocalName)
{
    std::string name = "ark-ws-release-" + std::to_string(getpid());
    {
        WebSocketServer listener;
        ASSERT_TRUE(listener.InitUnixWebSocket(name));
    }
    WebSocketServer replacement;
    EXPECT_TRUE(replacement.InitUnixWebSocket(name));
    replacement.Close();
}

TEST_F(HandshakeTest, ClosingServerFromCloseCallbackIsIdempotent)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    int closed = 0;
    server_.SetCloseConnectionCallback([this, &closed]() {
        ++closed;
        EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
        server_.Close();
    });
    EXPECT_TRUE(server_.CloseConnection(CloseStatusCode::NORMAL));
    EXPECT_FALSE(server_.CloseConnection(CloseStatusCode::NORMAL));
    EXPECT_EQ(closed, 1);
    EXPECT_FALSE(server_.IsConnected());
    server_.SetCloseConnectionCallback(nullptr);
}

#ifdef WEBSOCKET_TEST_WRAP_IO
TEST_F(HandshakeTest, ClosingServerInterruptsHandshakeRead)
{
    std::promise<void> reading;
    auto ready = reading.get_future();
    bool connected = false;
    std::thread reader([this, &reading, &connected]() {
        g_handshakeRead = &reading;
        connected = server_.ConnectUnixWebSocketBySocketpair();
        g_handshakeRead = nullptr;
    });
    // Do not send a request. Close must unblock the pending handshake on the accepted socket.
    constexpr auto timeout = std::chrono::seconds(5);
    if (ready.wait_for(timeout) == std::future_status::ready) {
        EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    } else {
        ADD_FAILURE() << "Reader did not reach the handshake";
    }
    server_.Close();
    reader.join();
    EXPECT_FALSE(connected);
    EXPECT_FALSE(server_.IsConnected());
}

TEST_F(HandshakeTest, EncodingFailureInvalidatesKey)
{
    using Encoder = WebSocketKeyEncoder;
    char key[Encoder::KEY_LENGTH + 1] = "old key";
    ScopedSocketFault fault(SocketFault::ENCODE);
    EXPECT_FALSE(Encoder::GenerateRandomSecWSKey(key));
    EXPECT_EQ(key[0], '\0');
    EXPECT_TRUE(Encoder::GenerateRandomSecWSKey(key));
}

TEST_F(HandshakeTest, ServerRetriesInterruptedUpgrade)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    server_.SetValidateConnectionCallback([](const HttpRequest &request) { return request.version == "HTTP/1.1"; });
    ScopedSocketFault retry(SocketFault::RETRY, EINTR);
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    ScopedSocketFault writeError(SocketFault::SEND);
    EXPECT_FALSE(server_.SendReply("lost"));
    EXPECT_TRUE(server_.SendReply("next"));
}

class UpgradeFailureTest : public HandshakeTest, public testing::WithParamInterface<SocketFault> {};

TEST_P(UpgradeFailureTest, ResponseFailureKeepsServerDisconnected)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ScopedSocketFault fault(GetParam());
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_FALSE(server_.IsConnected());
    EXPECT_EQ(g_fault, SocketFault::NONE);
}

INSTANTIATE_TEST_SUITE_P(ResponseErrors, UpgradeFailureTest, testing::Values(SocketFault::ENCODE, SocketFault::SEND));

TEST_F(HandshakeTest, InvalidRequestWithFailedErrorResponse)
{
    ASSERT_TRUE(Send(peer_, "GET / HTTP/1.0\r\n\r\n", 0));
    ScopedSocketFault fault(SocketFault::SEND);
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_EQ(g_fault, SocketFault::NONE);
}

TEST_F(HandshakeTest, ServerSetupReleasesDescriptorOnFailure)
{
    WebSocketServer listener;
    EXPECT_FALSE(listener.InitUnixWebSocket(-1));
    for (int option : {SO_REUSEADDR, SO_SNDTIMEO, SO_RCVTIMEO}) {
        ScopedSocketFault fault(SocketFault::OPTION, option);
        EXPECT_FALSE(listener.InitTcpWebSocket(0, 1));
        EXPECT_EQ(g_fault, SocketFault::NONE);
    }
    for (auto failure : {SocketFault::ADDRESS, SocketFault::LISTEN}) {
        ScopedSocketFault fault(failure);
        EXPECT_FALSE(listener.InitTcpWebSocket(0));
        EXPECT_EQ(g_fault, SocketFault::NONE);
    }
    auto name = "ark-init-" + std::to_string(getpid());
    for (auto failure : {SocketFault::OPTION, SocketFault::LISTEN}) {
        ScopedSocketFault fault(failure, SO_RCVTIMEO);
        EXPECT_FALSE(listener.InitUnixWebSocket(name, 1));
        EXPECT_EQ(g_fault, SocketFault::NONE);
    }
    ASSERT_TRUE(listener.InitUnixWebSocket(name));
    EXPECT_TRUE(listener.InitUnixWebSocket(name));
    EXPECT_TRUE(listener.InitUnixWebSocket(-1));
    listener.Close();
}

TEST_F(HandshakeTest, ClientSetupRejectsSocketErrors)
{
    WebSocketClient client;
    for (auto failure : {SocketFault::OPTION, SocketFault::ADDRESS}) {
        ScopedSocketFault fault(failure, SO_SNDTIMEO);
        EXPECT_FALSE(client.InitToolchainWebSocketForPort(0));
        EXPECT_EQ(g_fault, SocketFault::NONE);
    }
    ScopedSocketFault fault(SocketFault::OPTION, SO_RCVTIMEO);
    EXPECT_FALSE(client.InitToolchainWebSocketForSockName("missing-socket"));
    EXPECT_EQ(g_fault, SocketFault::NONE);
    EXPECT_FALSE(client.InitToolchainWebSocketForSockName("missing-socket-" + std::to_string(getpid())));
    EXPECT_EQ(client.GetSocketStateString(), "closed");
}
#endif

TEST_F(HandshakeTest, FailedReadsClearBuffer)
{
    std::string buffer;
    EXPECT_FALSE(Recv(peer_, buffer, 0));
    constexpr size_t readSize = 4;
    buffer.resize(readSize);
    EXPECT_FALSE(Recv(-1, buffer, 0));
    EXPECT_TRUE(buffer.empty());
    EXPECT_FALSE(Send(-1, std::string("abc"), 0));
    uint8_t bytes[] = {0x80, 0x01, 0xff};
    EXPECT_EQ(NetToHostLongLong(nullptr, 1), 0U);
    EXPECT_EQ(NetToHostLongLong(bytes, 0), 0U);
    EXPECT_EQ(NetToHostLongLong(bytes, sizeof(bytes)), 0x8001ffU);
}

TEST_F(HandshakeTest, ValidationVetoDoesNotOpenConnection)
{
    int failures = 0;
    server_.SetFailConnectionCallback([&failures]() { ++failures; });
    server_.SetValidateConnectionCallback([](const HttpRequest &request) {
        EXPECT_EQ(request.version, "HTTP/1.1");
        return false;
    });
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_FALSE(server_.IsConnected());
    EXPECT_EQ(failures, 1);
}

TEST_F(HandshakeTest, RejectsObsoleteHttpVersion)
{
    ASSERT_TRUE(Send(peer_, "GET / HTTP/1.0\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n\r\n", 0));
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    char reply[256] {};
    auto count = recv(peer_, reply, sizeof(reply), MSG_DONTWAIT);
    ASSERT_GT(count, 0);
    EXPECT_NE(std::string(reply, count).find("400"), std::string::npos);
}

TEST_F(HandshakeTest, UnmaskedClientFrameClosesConnectionOnce)
{
    int opens = 0;
    int closes = 0;
    server_.SetOpenConnectionCallback([&opens]() { ++opens; });
    server_.SetCloseConnectionCallback([&closes]() { ++closes; });
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_EQ(opens, 1);
    constexpr char unmaskedFrame[] = "\x81\x00";
    ASSERT_TRUE(Send(peer_, unmaskedFrame, sizeof(unmaskedFrame) - 1, 0));
    EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(server_.Decode()));
    EXPECT_FALSE(server_.IsConnected());
    EXPECT_FALSE(server_.SendReply("closed"));
    EXPECT_TRUE(server_.Decode().empty());
    server_.Close();
    EXPECT_EQ(closes, 1);
}

TEST_F(HandshakeTest, TruncatedMaskedPingDisconnects)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    constexpr char pingWithoutPayload[] = "\x89\x81\x01\x02\x03\x04";
    ASSERT_TRUE(Send(peer_, pingWithoutPayload, sizeof(pingWithoutPayload) - 1, 0));
    ASSERT_EQ(shutdown(peer_, SHUT_WR), 0);
    EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(server_.Decode()));
    EXPECT_FALSE(server_.IsConnected());
}

TEST_F(HandshakeTest, UnsupportedDataFrameLeavesConnectionOpen)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    constexpr char frames[] = "\x82\x80\x81\x80";
    ASSERT_TRUE(Send(peer_, frames, sizeof(frames) - 1, 0));
    EXPECT_TRUE(server_.Decode().empty());
    EXPECT_TRUE(server_.Decode().empty());
    EXPECT_TRUE(server_.IsConnected());
}

class TruncatedFrameTest : public HandshakeTest, public testing::WithParamInterface<const char *> {};

TEST_P(TruncatedFrameTest, IncompleteLengthOrMaskDisconnects)
{
    ASSERT_TRUE(Send(peer_, UPGRADE, 0));
    ASSERT_TRUE(server_.ConnectUnixWebSocketBySocketpair());
    ASSERT_TRUE(Send(peer_, GetParam(), 2, 0));
    ASSERT_EQ(shutdown(peer_, SHUT_WR), 0);
    EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(server_.Decode()));
    EXPECT_FALSE(server_.IsConnected());
}

INSTANTIATE_TEST_SUITE_P(MissingBytes, TruncatedFrameTest, testing::Values("\x81\xfe", "\x81\xff", "\x81\x81"));

class InvalidRequestTest : public HandshakeTest, public testing::WithParamInterface<const char *> {};

TEST_P(InvalidRequestTest, MissingUpgradeHeadersFailOnce)
{
    int failures = 0;
    server_.SetFailConnectionCallback([&failures]() { ++failures; });
    ASSERT_TRUE(Send(peer_, std::string(GetParam()), 0));
    EXPECT_FALSE(server_.ConnectUnixWebSocketBySocketpair());
    EXPECT_FALSE(server_.IsConnected());
    EXPECT_EQ(failures, 1);
}

INSTANTIATE_TEST_SUITE_P(InvalidRequest, InvalidRequestTest, testing::Values(
    "POST / HTTP/1.1\r\n\r\n", "GET / HTTP/1.1\r\nUpgrade: websocket\r\n\r\n",
    "GET / HTTP/1.1\r\nConnection: Upgrade\r\n\r\n"));

TEST_F(HandshakeTest, ClosedClientRejectsUpgradeAndOversizeSocketName)
{
    WebSocketClient client;
    EXPECT_FALSE(client.ClientSendWSUpgradeReq());
    EXPECT_FALSE(client.ClientRecvWSUpgradeRsp());
    std::string longName(sizeof(sockaddr_un::sun_path), 'x');
    EXPECT_FALSE(client.InitToolchainWebSocketForSockName(longName));
    EXPECT_EQ(client.GetSocketStateString(), "closed");
    WebSocketServer listener;
    EXPECT_FALSE(listener.InitUnixWebSocket(longName));
    EXPECT_FALSE(listener.AcceptNewConnection());
}

#if defined(__linux__)
class ClientUpgradeTest : public testing::Test {
protected:
    void SetUp() override
    {
        listener_ = socket(AF_UNIX, SOCK_STREAM, 0);
        ASSERT_GE(listener_, 0);
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
        std::string name = "ark-upgrade-" + std::to_string(getpid());
        ASSERT_LT(name.size(), sizeof(address.sun_path) - 1);
        std::copy(name.begin(), name.end(), address.sun_path + 1);
        const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size() + 1);
        ASSERT_EQ(bind(listener_, reinterpret_cast<sockaddr *>(&address), length), 0);
        ASSERT_EQ(listen(listener_, 1), 0);
        ASSERT_TRUE(client_.InitToolchainWebSocketForSockName(name));
        ASSERT_TRUE(client_.InitToolchainWebSocketForSockName(name));
        EXPECT_EQ(client_.GetSocketStateString(), "connecting");
        peer_ = accept(listener_, nullptr, nullptr);
        ASSERT_GE(peer_, 0);
        ASSERT_TRUE(client_.ClientSendWSUpgradeReq());
    }

    void TearDown() override
    {
        client_.Close();
        if (peer_ >= 0) {
            close(peer_);
            peer_ = -1;
        }
        if (listener_ >= 0) {
            close(listener_);
            listener_ = -1;
        }
    }

    int listener_ {-1};
    int peer_ {-1};
    WebSocketClient client_;
};

#ifdef WEBSOCKET_TEST_WRAP_IO
class ClientRequestFailureTest : public ClientUpgradeTest, public testing::WithParamInterface<SocketFault> {};

TEST_P(ClientRequestFailureTest, FailedUpgradeRequestPreservesRetryOnlyBeforeSend)
{
    ScopedSocketFault fault(GetParam());
    EXPECT_FALSE(client_.ClientSendWSUpgradeReq());
    if (GetParam() == SocketFault::RANDOM) {
        EXPECT_EQ(client_.GetSocketStateString(), "connecting");
        EXPECT_TRUE(client_.ClientSendWSUpgradeReq());
    } else {
        EXPECT_EQ(client_.GetSocketStateString(), "closed");
    }
}

INSTANTIATE_TEST_SUITE_P(RequestErrors, ClientRequestFailureTest,
                         testing::Values(SocketFault::RANDOM, SocketFault::SEND));

class ClientReadErrorTest : public ClientUpgradeTest, public testing::WithParamInterface<int> {};

TEST_P(ClientReadErrorTest, RetryThenDecodeEmptyAndTruncatedFrames)
{
    WebSocketServer server;
    ASSERT_TRUE(server.InitUnixWebSocket(peer_));
    const int fd = peer_;
    peer_ = -1;
    ASSERT_TRUE(server.ConnectUnixWebSocketBySocketpair());
    ScopedSocketFault retry(SocketFault::RETRY, GetParam());
    ASSERT_TRUE(client_.ClientRecvWSUpgradeRsp());
    constexpr char frames[] = "\x81\x00\x81\x02x";
    ASSERT_TRUE(Send(fd, frames, sizeof(frames) - 1, 0));
    ASSERT_EQ(shutdown(fd, SHUT_WR), 0);
    EXPECT_TRUE(client_.Decode().empty());
    EXPECT_TRUE(client_.IsConnected());
    EXPECT_TRUE(WebSocketBase::IsDecodeDisconnectMsg(client_.Decode()));
    EXPECT_FALSE(client_.IsConnected());
}

INSTANTIATE_TEST_SUITE_P(Retryable, ClientReadErrorTest, testing::Values(EINTR, EAGAIN));

TEST_F(ClientUpgradeTest, NonRetryableReadErrorClosesConnection)
{
    ScopedSocketFault fault(SocketFault::RECEIVE);
    EXPECT_FALSE(client_.ClientRecvWSUpgradeRsp());
    EXPECT_EQ(client_.GetSocketStateString(), "closed");
}

TEST_F(ClientUpgradeTest, CannotValidateResponseWithoutAcceptDigest)
{
    WebSocketServer server;
    ASSERT_TRUE(server.InitUnixWebSocket(peer_));
    peer_ = -1;
    ASSERT_TRUE(server.ConnectUnixWebSocketBySocketpair());
    ScopedSocketFault fault(SocketFault::ENCODE);
    EXPECT_FALSE(client_.ClientRecvWSUpgradeRsp());
    EXPECT_EQ(g_fault, SocketFault::NONE);
    EXPECT_FALSE(client_.IsConnected());
}
#endif

class InvalidUpgradeTest : public ClientUpgradeTest, public testing::WithParamInterface<const char *> {};

TEST_P(InvalidUpgradeTest, ClosesOnInvalidResponse)
{
    std::string reply = GetParam();
    if (!reply.empty()) {
        ASSERT_TRUE(Send(peer_, reply, 0));
    }
    ASSERT_EQ(shutdown(peer_, SHUT_WR), 0);
    EXPECT_FALSE(client_.ClientRecvWSUpgradeRsp());
    EXPECT_FALSE(client_.IsConnected());
    EXPECT_EQ(client_.GetSocketStateString(), "closed");
}

INSTANTIATE_TEST_SUITE_P(
    ServerResponse, InvalidUpgradeTest,
    testing::Values("", "invalid", "HTTP/1.1 200 OK\r\n\r\n",
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: h2c\r\nConnection: Upgrade\r\n\r\n",
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: close\r\n\r\n",
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n",
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: WebSocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: 0123456789012345678901234567\r\n\r\n"));

TEST_F(ClientUpgradeTest, RepeatedUpgradePreservesOpenConnection)
{
    WebSocketServer server;
    ASSERT_TRUE(server.InitUnixWebSocket(peer_));
    peer_ = -1;  // The server now owns the accepted socket.
    ASSERT_TRUE(server.ConnectUnixWebSocketBySocketpair());
    ASSERT_TRUE(client_.ClientRecvWSUpgradeRsp());
    EXPECT_TRUE(client_.InitToolchainWebSocketForPort(0));
    EXPECT_TRUE(client_.ClientSendWSUpgradeReq());
    EXPECT_TRUE(client_.ClientRecvWSUpgradeRsp());
    EXPECT_EQ(client_.GetSocketStateString(), "open");
    ASSERT_TRUE(server.SendReply("first"));
    EXPECT_EQ(client_.Decode(), "first");
    client_.Close();
    EXPECT_FALSE(client_.IsConnected());
}
#endif

TEST_F(HandshakeTest, LogFormatPreservesArgumentsAndStripsRepeatedMarkers)
{
    EXPECT_EQ(StripFormatString("plain %s"), "plain %s");
    EXPECT_EQ(StripFormatString("%{public}s-%{private}d-%{public}s"), "%s-%d-%s");
    EXPECT_EQ(StripFormatString("{private}{private}{public}"), "");
}

#if defined(LINUX_PLATFORM) && !defined(ENABLE_HILOG) && GTEST_HAS_STREAM_REDIRECTION
TEST_F(HandshakeTest, StandardLoggerRemovesPrivacyMarkers)
{
    constexpr int sampleValue = 42;
    testing::internal::CaptureStdout();
    for (auto level : {LogLevel::DEBUG, LogLevel::INFO, LogLevel::WARN, LogLevel::ERROR, LogLevel::FATAL,
                       LogLevel::UNKNOWN}) {
        StdLog::PrintLog(level, "%{public}s-%{private}d-%{public}s", "test", sampleValue, "end");
    }
    auto output = testing::internal::GetCapturedStdout();
    for (const auto *tag : {"[DEBUG]", "[INFO]", "[WARN]", "[ERROR]", "[FATAL]", "[DEFAULT]"}) {
        EXPECT_NE(output.find(tag), std::string::npos);
    }
    EXPECT_NE(output.find("test-42-end"), std::string::npos);
    EXPECT_EQ(output.find("{public}"), std::string::npos);
    EXPECT_EQ(output.find("{private}"), std::string::npos);
}
#endif
}  // namespace
}  // namespace OHOS::ArkCompiler::Toolchain
