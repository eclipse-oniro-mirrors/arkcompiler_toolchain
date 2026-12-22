# ArkCompiler Toolchain

> 维护要求：使用 Agent 新增代码结构、功能特性，或调整协议、目录、构建目标时，必须同步更新本指南、受影响的嵌套指南与对应知识文档。

## 1. 项目定位

本仓为 DevEco Studio 提供 ArkTS 动态、静态和混合调试的协议接入、会话转发与运行时调试工具。

```
DevEco Studio
      |
      v
WebSocket 通信层 (websocket/)
      |
      v
Inspector 层 (inspector/)  <-- 会话管理与消息转发
      |
      v
Tooling 层 (tooling/)
      |
      +-- ArkTS-Dyn (dynamic/)  <-- 运行时调试与性能调优
      +-- ArkTS-Sta (static/)    <-- 静态调试
      +-- 混合调试 (hybrid_step/)
```

工具链与 ArkCompiler Runtime 协作，提供运行时信息并执行调试/调优命令。

## 2. 目录与职责

| 路径 | 职责与修改入口 | 风险及原因 |
|---|---|---|
| [inspector/](inspector/AGENTS.md) | 会话创建、动态库加载、消息分派 | 🔴 路由错误会把消息交给错误的 VM |
| [websocket/](websocket/AGENTS.md) | 握手、帧编解码和连接生命周期 | 🔴 收包与连接切换有线程约束 |
| [tooling/dynamic/](tooling/dynamic/AGENTS.md) | EcmaVM 协议域、调试钩子、客户端 | 🔴 状态切换依赖 VM 线程 |
| [tooling/static/](tooling/static/AGENTS.md) | 静态运行时断点、求值、对象检视 | 🔴 对象访问受线程与锁约束 |
| [tooling/hybrid_step/](tooling/hybrid_step/frame_info_extractor.cpp) | 混合步进、跨运行时帧提取 | 🔴 帧类型与 VM 决定 provider 的选择 |
| [common/](common/log_wrapper.h) | 日志封装与公共宏，改宏时查调用方和 common/BUILD.gn | 🟡 多个组件共享接口 |
| [platform/](platform/file.h) | 以 file.h 为接口，对照 unix/file.cpp 与 windows/file.cpp 修改并分别验证 | 🟡 单平台构建无法覆盖另一实现 |
| [test/](test/test_helper.gni) | ut 单测、autotest 自动化、fuzztest 模糊测试、resource 测试输入；从对应 BUILD.gn 查注册关系。`run_with_qemu` 默认 false，`host_unittest_action` 在全量 OHOS 构建（非仅 standalone）也生成 `*ActionWithoutQemu`；其 LD_LIBRARY_PATH 已含 arkui/napi 与 hmosbundlemanager/zlib_override | 🟡 资源或目标漏接会遗漏回归 |
| [adapter/](adapter/BUILD.gn) | 按模拟器或预览器检查 copy_simulator_debug、copy_previewer_debug 的输入与输出 | 🟡 复制规则决定调试产物的交付位置 |
| BUILD.gn、bundle.json、toolchain.gni、toolchain_config.gni | 部件依赖、目标及构建选项 | 🔴 影响主机或设备产物 |
| docs/、figures/ | 调试文档与图示 | 🟢 修改后检查链接与源码对应关系 |

### 2.1 嵌套指南

| 子路径 | 适用范围 |
|---|---|
| [inspector/AGENTS.md](inspector/AGENTS.md) | Inspector 会话管理 |
| [tooling/dynamic/AGENTS.md](tooling/dynamic/AGENTS.md) | ArkTS 动态调试 |
| [tooling/static/AGENTS.md](tooling/static/AGENTS.md) | ArkTS 静态调试 |
| [websocket/AGENTS.md](websocket/AGENTS.md) | WebSocket 传输 |

### 2.2 常见任务速查

| 任务 | 起点 |
|---|---|
| 修改调试服务接口 | [inspector/inspector.h](inspector/inspector.h) |
| 修改会话启停 | [inspector/inspector.cpp](inspector/inspector.cpp) |
| 修改会话注册回调 | [inspector/connect_inspector.cpp](inspector/connect_inspector.cpp) |
| 修改动态协议分派 | [tooling/dynamic/dispatcher.cpp](tooling/dynamic/dispatcher.cpp) |
| 修改静态协议分派 | [tooling/static/inspector_server.cpp](tooling/static/inspector_server.cpp) |
| 修改 WebSocket 握手 | [websocket/handshake_helper.cpp](websocket/handshake_helper.cpp) |
| 修改帧编码 | [websocket/frame_builder.cpp](websocket/frame_builder.cpp) |
| 修改混合帧提取 | [tooling/hybrid_step/frame_info_extractor.cpp](tooling/hybrid_step/frame_info_extractor.cpp) |
| 修改公共日志 | [common/log_wrapper.cpp](common/log_wrapper.cpp) |
| 修改平台文件句柄 | [platform/file.h](platform/file.h) |
| 修改构建或测试配置 | BUILD.gn、test/test_helper.gni |

## 3. 知识路由（SDD）

子系统知识文档（SDD）位于 `docs/knowledge/`，是 AGENTS.md 之上的一层路由索引 + 不变式。进入对应子系统目录前，先读相关 SDD。

### 3.1 基于任务的路由

| 任务 | 先读入口 |
|---|---|
| 断点、单步、对象检视、表达式求值、InspectorServer、PtHooks、条件断点、StaticFrameProvider、ArkTS-Sta 调试变更 | 阅读 [ArkTS-Sta-Subsystem.md](docs/knowledge/ArkTS-Sta-Subsystem.md) + [AGENTS.md](tooling/static/AGENTS.md) |
| ArkTS-Dyn（动态调试）变更 | 阅读 [ArkTS-Dyn-Subsystem.md](docs/knowledge/ArkTS-Dyn-Subsystem.md) + [AGENTS.md](tooling/dynamic/AGENTS.md) |
| Inspector 会话/消息路由/动态库加载变更 | 阅读 [Inspector-Subsystem.md](docs/knowledge/Inspector-Subsystem.md) + [AGENTS.md](inspector/AGENTS.md) |
| WebSocket 帧协议/连接/握手变更 | 阅读 [WebSocket-Subsystem.md](docs/knowledge/WebSocket-Subsystem.md) + [AGENTS.md](websocket/AGENTS.md) |
| 混合调试帧协调/步进标志变更 | [帧提取与单步](docs/knowledge/Hybrid-Step.md) |
| 构建系统变更 | 根目录 [BUILD.gn](BUILD.gn) + [bundle.json](bundle.json) + [toolchain.gni](toolchain.gni) |
| 共享日志或宏变更 | [日志接口](common/log_wrapper.h)、[公共宏](common/macros.h) |
| 修改文件描述符的所有权或关闭逻辑 | [平台接口](platform/file.h)、[Unix 实现](platform/unix/file.cpp)、[Windows 实现](platform/windows/file.cpp) |
| 修改模拟器或预览器交付产物 | [复制规则](adapter/BUILD.gn) |
| 测试用例或资源变更 | 对照 test/test_helper.gni 和模块测试清单 |

### 3.2 基于路径的路由

| 路径 | 先读入口 |
|---|---|
| `tooling/static/` | 静态 ArkTS 调试子系统；先读 [ArkTS-Sta-Subsystem.md](docs/knowledge/ArkTS-Sta-Subsystem.md) |
| `tooling/dynamic/` | 动态 ArkTS 调试子系统；先读 [ArkTS-Dyn-Subsystem.md](docs/knowledge/ArkTS-Dyn-Subsystem.md) |
| `tooling/hybrid_step/` | 混合调试帧提取；先读[混合调试指南](docs/knowledge/Hybrid-Step.md) |
| `inspector/` | 仓库根会话转发层；先读 [Inspector-Subsystem.md](docs/knowledge/Inspector-Subsystem.md) |
| `websocket/` | WebSocket 帧协议；先读 [WebSocket-Subsystem.md](docs/knowledge/WebSocket-Subsystem.md) |

### 3.3 基于术语的路由

| 术语 | 风险提示 | SDD |
|---|---|---|
| PtHooks / InspectorServer / BreakpointStorage / ConditionalBreakpoint / DebuggableThread / ThreadState / ObjectRepository / EvaluationEngine / DebugInfoCache / StaticFrameProvider / CheckVmDead / PANDA_TOOLING_ASIO | ArkTS-Sta 调试；ObjectRepository 须在应用线程持 mutator lock、VM 死亡须 CheckVmDead 守卫、连接后端构建期固定 | [ArkTS-Sta-Subsystem.md](docs/knowledge/ArkTS-Sta-Subsystem.md) |
| JSPtHooks / JsDebuggerManager / EcmaVM / SingleStepper / DebuggerImpl / ProtocolHandler / Dispatcher / debugger_executor / pauseOnNextByteCode_ / DebuggerState | ArkTS-Dyn 调试；DebuggerState 无 mutex 保护（全在 VM 线程切换）、步进/恢复须 PAUSED 状态、pauseOnNextByteCode_ 是一次性标志 | [ArkTS-Dyn-Subsystem.md](docs/knowledge/ArkTS-Dyn-Subsystem.md) |
| WsServer / ConnectServer / LibraryLoader / init_static / g_handle / g_inspectors / debuggerPostTask_ | Inspector 会话转发；g_handle 是 thread_local（执行初始化的线程持有，初始化标志和函数指针进程级共享）、g_inspectors 按 VM 指针 1:1 映射、混合模式按 sessionId 路由 | [Inspector-Subsystem.md](docs/knowledge/Inspector-Subsystem.md) |
| WebSocketBase / WebSocketServer / WebSocketClient / AcceptNewConnection / Decode / SendReply / connectionState_ / g_sendReplymutex | WebSocket 帧协议；AcceptNewConnection 不可与自身、SendReply 或 Decode 并发；g_sendReplymutex 串行化业务发送 | [WebSocket-Subsystem.md](docs/knowledge/WebSocket-Subsystem.md) |
| 混合调试 / HybridStep / FrameInfoExtractor / IFrameInfoProvider / UnifiedFrameInfo / STATIC_TO_DYNAMIC / DYNAMIC_TO_STATIC | 混合调试帧协调；StaticFrameProvider 的 isStaticFrame=true 不可误标、步进标志在目标调试器消费时重置 | [混合调试指南](docs/knowledge/Hybrid-Step.md) |

## 4. 约束与边界

### 4.1 编辑前声明

编辑前说明任务类别、已读文档路径、适用的禁止或先确认条款，以及计划执行的验证命令。

### 4.2 需先确认（Ask before）

- 修改 CDP 请求、响应或扩展协议列表前，确认 IDE 调用方的兼容策略。
- 修改 CDP/JRPC 错误码或错误结构前，确认客户端如何识别失败。
- 更换连接后端、引入第三方依赖前，确认构建平台与依赖范围。
- 改变线程归属、锁契约或回调生命周期前，确认调用方和退出流程。
- 调整混合帧布局、导出符号或 GN 特性开关默认值前，先与调用方确认 ABI 和目标平台。

### 4.3 架构不变式

1. ArkTS-Sta 的 ObjectRepository 操作必须在应用线程持 mutator lock 时进行；VM 死亡后任何 Inspector 操作前必须经 `CheckVmDead()` 守卫，连接后端（ASIO/OHOS WebSocket）构建期固定不可运行时切换。详见 `docs/knowledge/ArkTS-Sta-Subsystem.md`。
2. ArkTS-Sta 与 ArkTS-Dyn 是两套独立调试实现，不可共用 inspector 状态——IsStaticRuntimeOnCurrentThread 按线程归属分发消息，混线程会跨运行时状态污染。
3. ArkTS-Dyn 的 DebuggerState 状态机无 mutex 保护——所有状态转换在 VM 线程上进行，步进/恢复操作须在 PAUSED 状态。
4. Inspector 层 g_inspectors 按 VM 指针 1:1 映射——同一 VM 不可创建两个 Inspector。
5. WebSocket 的 AcceptNewConnection() 不可与自身、SendReply() 或 Decode() 并发调用。调用方须同步接入与收发，避免连接 fd 竞态。
6. 混合帧提取由 FrameInfoExtractor 串行保护 provider 注册、注销与提取。静态帧使用单个 staticProvider_，动态帧按 VM 查找，UnregisterProvider 只删除该 VM 的动态条目。提取时先写入 isStaticFrame；缺少 provider 时设置 hasInfo=false 并返回 false。修改后验证静态帧、两个不同 VM 的动态帧和注销后的查询。
7. Inspector 关闭动态库句柄必须同步重置初始化标志——`ResetServiceLocked(isCloseHandle=true)` 与 `StopDebug` 在 `CloseHandle(g_handle)` 后置 `g_hasArkFuncsInited=false`；否则同进程二次初始化（host UT 多套件连跑）会跳过加载，进程级函数指针指向已卸载库。详见 [Inspector-Subsystem.md](docs/knowledge/Inspector-Subsystem.md)。

### 4.4 不要做（Do not）

- ❌ 不要在非应用线程或未持 mutator lock 时操作 ObjectRepository——历史坑：HandleScope/VMHandle 依赖 mutator 锁，悬空致崩溃
- ❌ 不要在 Reset() 中清除 ArkTS-Sta 的 BREAK_ON_START——该步类跨重连保留断起点语义
- ❌ 不要跨线程调用 DebuggableThread 的 server 线程方法（Continue/StepInto/IsPaused）或 app 线程方法（OnMethodEntry/OnSingleStep/OnException）——mutex_ 状态机按线程归属设计
- ❌ 不要在 ArkTS-Dyn 非 PAUSED 状态下调用步进/恢复方法——原因：状态机会拒绝
- ❌ 不要忘记在新增 CDP 扩展协议时将 methodName 加入对应域的 ProtocolsList——原因：IDE 依赖 Enable 响应中的扩展协议列表
- ❌ 不要为通过测试删除日志、错误码或绕过 CheckVmDead/mutator lock 守卫
- ❌ 不要引入新第三方依赖未经评审
- ❌ 不要改 CDP 协议响应格式或 JRPC 错误码结构而不确认 IDE 侧兼容性
- ❌ 不要从 debug 线程自身调用 StopDebug()——会 pthread_join 自身导致死锁
- ❌ 不要关闭 g_handle 后只置空句柄而不重置 g_hasArkFuncsInited——同进程再次 StartDebug 会跳过初始化，函数指针悬空（host UT 连跑即触发）
- ❌ 不要无条件释放 GetJsBacktrace/OperateJsDebugMessage 的返回值；先按 [Inspector 指南](inspector/AGENTS.md) 确认返回路径和分配方式。

## 5. 验证闭环

### 5.1 最小验证

从含 build.sh 的 OpenHarmony 源码根目录执行。在 Linux x86_64 主机上，若 Ninja 未加入 PATH，可先执行 `export PATH="$PWD/prebuilts/build-tools/linux-x86/bin:$PATH"`。

- 构建：`./build.sh --product-name rk3568 --build-target libarkinspector_plus`（ArkTS-Sta 调试共享库）或 `./build.sh --product-name rk3568 --build-target libark_ecma_debugger`（ArkTS-Dyn 调试库）
- Linux 主机产物：`./build.sh --product-name rk3568 --build-target ark_toolchain_dynamic_host_packages`（动态调试模块 4 个产物：libark_tooling.so、libark_client.so、arkdb、ark_multi；client 类 host UT 的构建图已含 libark_ecma_debugger host 依赖，正常构建 UT 即自动产出 libark_tooling.so，无需手动前置）
- 全量测试：`./build.sh --product-name rk3568 --build-target ark_toolchain_host_unittest`（主机 UT，含 inspector/websocket/tooling 各目录；单模块可用 `ninja -w dupbuild=warn -C out/rk3568 'arkcompiler/toolchain/tooling/dynamic/test:host_unittest'` 直跑）
- OHOS 设备和 Linux 主机上，`WebSocketTest` 和 `DebuggerClientTest` 用链接器包装函数验证网络异常或替换固定监听端口。`InspectorConnectTest` 用同一机制模拟线程创建和调试库加载失败。真实和模拟调试库的加载在独立子进程中执行。单独编译测试文件时需保留相应测试目标的链接选项。
- 静态检查：编译即检查（`-Werror` 在 `ark_toolchain_common_config` 中，任何 warning 构建失败）

### 5.2 任务级验证

| 变更类型 | 最小验证 |
|---|---|
| ArkTS-Sta 调试变更 | 构建 `libarkinspector_plus` + 跑 `arkinspector_tests` |
| ArkTS-Dyn 调试变更 | 构建 `libark_ecma_debugger` + 跑 `DebuggerTest`；主机回归 `ninja -w dupbuild=warn -C out/rk3568 'arkcompiler/toolchain/tooling/dynamic/test:host_unittest'`（记录实际运行的套件） |
| Inspector 会话变更 | 构建 `ark_debugger` + 跑 `InspectorConnectTest` |
| WebSocket 变更 | 构建 `ark_debugger` + 跑 `WebSocketTest` |
| 混合调试变更 | 构建 `arkhybridstep`，运行 DebuggerTest，再按[混合调试指南](docs/knowledge/Hybrid-Step.md)验证双向步进 |
| connection 后端变更 | ASIO 与 OHOS 两平台各构建一次 |
| 仅修改指南或知识文档 | 检查相对链接、源码符号及 GN 目标，运行 `git -C arkcompiler/toolchain diff --check` |
| 构建配置变更 | `./build.sh --product-name rk3568 --build-target ark_toolchain_packages` |

### 5.3 完成标准（Done）

- 已实现请求的行为，或已逐项核对文档与源码。
- 已检查 diff，仅包含任务范围内的改动。
- 已按变更类型选择验证，区分构建成功和测试实际运行。
- 验证失败时记录原因，修正后重跑失败项及相关回归。
- 已核对协议兼容性、错误处理和线程守卫，并同步受影响的指南。
- 最终回复列出变更文件、实际命令与结果、未验证项及原因、兼容性影响和遗留风险。不得将未执行的验证描述为已通过。

### 5.4 技能调用

| 场景 | 调用技能 |
|---|---|
| 编写 ODK 交付设计（环境已安装时） | ohos-delivery-kit:odk-design |
| 复核已合入变更（环境已安装时） | ai-quality-harness-audit |


## 6. 历史记录

| 版本 | 日期 | 变更 |
|---|---|---|
| 1.0 | 2026-11-24 | 完善目录风险、任务路由和编辑约束，补充混合调试入口与验证方法。 |
| 1.1 | 2026-12-09 | 补充 g_hasArkFuncsInited 重置不变式与禁止项、test_helper.gni 的 run_with_qemu 语义。 |
