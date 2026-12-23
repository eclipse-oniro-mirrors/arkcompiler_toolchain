# WebSocket 传输

> 本目录新增结构或功能、调整协议或构建目标时，必须同步本指南、根指南及对应知识文档。

## 1. 项目定位

按 RFC 6455 为 IDE 与运行时提供阻塞式传输。该模块通过静态库和 source set 链入 Inspector 与连接服务。

## 2. 目录与职责

| 任务 | 实现入口 | 修改风险 |
|---|---|---|
| 连接与收发 | websocket_base.h 管理连接状态、帧编解码与同步；server/ 接受 TCP 或 Unix 域连接，client/ 发起握手。 | 🔴 重连期间的收发归属 |
| 握手或协议变更 | handshake_helper.cpp、http.cpp 处理 HTTP Upgrade；web_socket_frame.h、frame_builder.cpp 定义帧与构造逻辑，检查掩码、续帧、PING/PONG 和 CLOSE。 | 🔴 客户端握手兼容性 |
| 套接字与连接时序 | network.cpp 封装底层操作；参见 [服务端时序](server/README.md)。 | 🔴 底层套接字生命周期 |

## 3. 知识路由

先读[WebSocket 传输子系统说明](../docs/knowledge/WebSocket-Subsystem.md)，再按任务定位。

| 任务 | 修改路径 | 术语 | 先核对 |
|---|---|---|---|
| 服务端接入 | [server/websocket_server.cpp](server/websocket_server.cpp) | `AcceptNewConnection` | 接受连接与读取帧的线程约束 |
| 客户端接入 | [client/websocket_client.cpp](client/websocket_client.cpp) | `WebSocketClient` | 握手和掩码方向 |
| 消息发送 | [websocket_base.cpp](websocket_base.cpp) | `SendReply` | 重连期间的消息归属 |

### 3.1 握手、读循环与关闭

| 阶段 | 实现约定 |
|---|---|
| 建连 | AcceptNewConnection 将 CLOSED 原子切换为 CONNECTING，再检查 serverUp_。HTTP/1.1 握手检查 Connection 和 Upgrade 的值，按大小写无关方式匹配。服务端接收带掩码的客户端帧，客户端拒绝带掩码的服务端帧。 |
| 读循环 | 同一连接串行 Decode。入口状态非 OPEN 可返回空串，读帧或校验失败可返回 disconnect。参照 WsServer 同时检查 IsConnected()，避免关闭后空转。 |
| 发送 | SendReply 支持 TEXT、BINARY、CONTINUATION，并由进程级 g_sendReplymutex 串行化。PONG 回显 PING 负载；PONG/CLOSE 走 SendUnderLock，使用连接级共享锁。为避免消息发到新连接，应错开接入与业务发送。 |
| 关闭 | CloseConnection 执行 OPEN → CLOSING。CloseConnectionSocket 先通知 close/fail 回调，再 shutdown、关闭套接字并切到 CLOSED。回调注册在启动前完成，重连或销毁须等关闭流程结束。 |

## 4. 约束与边界

服务端线程依次 AcceptNewConnection、Decode。AcceptNewConnection 须与自身、SendReply、Decode 错开。外部线程调用 SendReply 时，应通过关闭与失败回调同步连接生命周期，防止向重连后的客户端发送旧消息。

编辑前声明、需先确认的变更以及技能调用场景见[根指南](../AGENTS.md)。

### 4.1 禁止项（Do not）

- ❌ 不要让 AcceptNewConnection 与 Decode 并发。

### 4.2 需确认项（Ask before）

- 改变连接关闭回调或收发线程契约时，先确认 Inspector 调用方。

## 5. 验证与完成标准

test/ 下的 websocket_test.cpp、frame_builder_test.cpp、http_decoder_test.cpp、web_socket_frame_test.cpp 分别检查连接、组帧、HTTP 解码和帧结构。fork 类用例的父进程分支须 `waitpid` 回收子进程并断言其退出状态，再 `Close()` server socket（参照 websocket_test.cpp 的 ServerAbnormalTest），避免僵尸进程与句柄泄漏影响 host UT 连跑。

在 OpenHarmony 源码根目录执行

```bash
./build.sh --product-name rk3568 --build-target ark_debugger
./build.sh --product-name rk3568 --build-target connectserver_debugger
```

OHOS 设备和 Linux 主机的 `WebSocketTest` 在 `test/BUILD.gn` 同时开启 `WEBSOCKET_TEST_WRAP_IO` 和对应的 `--wrap` 选项。故障注入仅作用于指定线程的下一次匹配调用。日志格式测试直接检查隐私标记的移除结果，在启用 HiLog 的设备上无需捕获标准输出。

在已有 rk3568 构建图的 Linux x86_64 主机上，从 OpenHarmony 源码根目录运行单测

```bash
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 arkcompiler/toolchain/websocket/test:WebSocketTestActionWithoutQemu
```

在已配置的 ark_standalone_build 根目录执行

```bash
python ark.py x64.debug WebSocketTestAction
python ark.py x64.release ut
```

当 run_with_qemu=true 时，普通 *Action 组的依赖可能为空。需要主机结果时使用 *ActionWithoutQemu，并核对实际测试日志。

按根指南 §5.3 报告构建与测试各自的结果、未验证项及原因。不得将未执行的验证描述为已通过。

## 6. 技能调用

| 场景 | 调用技能 |
|---|---|
| 已合入变更的缺陷复核（环境已安装时） | ai-quality-harness-audit |

## 7. 历史记录

| 版本 | 日期 | 变更 |
|---|---|---|
| 1.0 | 2026-11-24 | 统一中文指南，补充模块风险、修改约束、知识路由与主机单测入口。 |
| 1.1 | 2026-12-09 | 复核 PR !1440：补充 fork 类用例 waitpid 回收与 Close 的 host UT 惯例。 |
