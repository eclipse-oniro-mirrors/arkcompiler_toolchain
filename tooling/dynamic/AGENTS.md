# ArkTS 动态调试

> 本目录新增结构或功能、调整协议或构建目标时，必须同步本指南、根指南及对应知识文档。

## 1. 项目定位

针对 EcmaVM 实现 CDP 调试和调优；静态类型 ArkTS 的实现见相邻 static/。

## 2. 目录与职责

| 任务 | 实现入口 | 修改风险 |
|---|---|---|
| 接入命令、回复和事件 | debugger_service.cpp 管理生命周期；ProtocolHandler 对接 JsDebuggerManager，Dispatcher 按协议域分派。 | 🔴 消息投递的线程归属 |
| 修改协议域 | agent/ 下 DebuggerImpl 管理断点、步进和调用栈，RuntimeImpl 管理对象与求值；性能采样、堆快照、页面与追踪由各域处理。base/ 提供 PtParams、PtReturns、PtEvents 和 JSON 编解码。 | 🔴 IDE 依赖的协议格式 |
| VM 钩子与变量 | backend/js_pt_hooks.cpp 将 VM 事件交给调试器；debugger_executor.cpp 读写暂停上下文中的局部、词法、模块和全局变量。 | 🔴 暂停上下文的有效期 |
| 排查单步 | 从 Debugger.stepOver 跟到 DebuggerImpl、backend/js_single_stepper.cpp，再从 JSPtHooks 的单步回调检查字节码位置、栈深与暂停事件。 | 🔴 单步暂停位置 |
| 客户端 | client/ 提供 arkdb 和 ark_multi 所用的客户端代码。 | 🟡 命令行与协议的兼容性 |

## 3. 知识路由

先读[ArkTS 动态调试子系统说明](../../docs/knowledge/ArkTS-Dyn-Subsystem.md)，再按任务定位。

| 任务 | 修改路径 | 术语 | 先核对 |
|---|---|---|---|
| 路由命令 | [dispatcher.cpp](dispatcher.cpp) | `Dispatcher` | 协议域与方法的匹配 |
| 暂停与恢复 | [agent/debugger_impl.cpp](agent/debugger_impl.cpp) | `DebuggerState` | 步进前的暂停条件 |
| 处理单步 | [backend/js_pt_hooks.cpp](backend/js_pt_hooks.cpp) | `JSPtHooks` | 跨运行时暂停的触发位置 |

### 3.1 消息、暂停与异步栈

| 入口 | 修改时核对 |
|---|---|
| InitializeDebugger、ProtocolHandler | 已安装 handler 的 VM 跳过重复初始化。Inspector 线程通过 DispatchCommand 入队，VM 线程在 DebuggerManagedScope 内由 ProcessCommand 批量分派并保存、恢复异常状态。响应和通知经 ProtocolChannel 回传。 |
| Dispatcher | Runtime、Debugger、DOM、CSS、Overlay、Target、Page、Animation 为常规域。CPU 采样、堆分析和 Tracing 分别受对应 ECMASCRIPT_SUPPORT_* 开关控制。 |
| JSPtHooks、DebuggerExecutor | 创建临时 JS 句柄、解析脚本或发送暂停通知的 VM 回调需要 LocalScope。变量求值须成对设置和清除 EvalFrameHandler。 |
| DebuggerImpl、RuntimeImpl | Enable 可直接进入 ENABLED，Debugger.pause 在运行态也会读取状态。步进或恢复要求 PAUSED；暂停周期的清理须覆盖帧句柄与全局对象句柄。 |
| hybrid/dynamic_frame_provider.cpp | 保留帧身份、作用域及 null、undefined、函数、对象的类型差异。双向步进标志的验证见[混合调试专题](../../docs/knowledge/Hybrid-Step.md)。 |
| GenerateAsyncFrames、Paused::ToJson | 从 VM 栈生成 AsyncStack，并序列化为 asyncStackTrace。改变父链时核对 Debugger.setAsyncCallStackDepth 对输出深度的控制。 |

## 4. 约束与边界

DebuggerState 的状态转换在 VM 线程进行。步进和恢复以 PAUSED 为前提。扩展 CDP 命令时同步对应域的 ProtocolsList。

编辑前声明、需先确认的变更以及技能调用场景见[根指南](../../AGENTS.md)。

### 4.1 禁止项（Do not）

- ❌ 不要在未暂停时发起步进。

### 4.2 需确认项（Ask before）

- 改变协议返回值或 VM 线程的状态转换时，先确认 IDE 和运行时调用方。

## 5. 验证与完成标准

test/BUILD.gn 定义 DebuggerTest 等套件。按修改点选择调试器、分派、JSON 或 VM 钩子用例。已有 out/rk3568 构建图时可用下列 Ninja 目标执行主机单测。

在 OpenHarmony 源码根目录执行

```bash
./build.sh --product-name rk3568 --build-target libark_ecma_debugger
./build.sh --product-name rk3568 --build-target arkdb
./build.sh --product-name rk3568 --build-target ark_multi
```

在 OpenHarmony 源码根目录执行

```bash
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 'arkcompiler/toolchain/tooling/dynamic/test:host_unittest'
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 \
    'arkcompiler/toolchain/tooling/dynamic/test:DebuggerTestActionWithoutQemu'
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 'arkcompiler/toolchain:ark_toolchain_dynamic_host_packages'
```

`DebuggerClientTest` 通过 `runtime_properties.abc` 检查容器属性、分页和不同类型的 this 值。原生回调中通过 `ThreadManagedScope` 保护栈遍历和句柄创建。调整脚本时核对 `test/BUILD.gn` 和仓库根目录的 `test/resource/tooling/ohos_test.xml`。`tcp_server_test.cpp` 直接列入 `sources`，在 OHOS 设备和 Linux 主机上使用本地套接字对，避免占用固定 TCP 端口。多会话用例记录实际创建的工作线程，在删除会话前等待它退出。

主机套件分别覆盖核心调试（DebuggerTest）、入口（DebuggerEntryTest）、C 解释器（DebuggerCInterpTest）及两种客户端（DebuggerClientTest、DebuggerCIntClientTest）。client 类 UT 的 fork 子进程建会话使用 test/client_utils/test_util.cpp 的 `CreateSessionWithRetry`（先等待 debugger 就绪，失败按间隔重试），不得改回单次失败即 FATAL——host 侧调试器就绪时序不稳定。

在已配置的 ark_standalone_build 根目录执行

```bash
python ark.py x64.debug DebuggerTestAction
python ark.py x64.debug DebuggerEntryTestAction
python ark.py x64.debug DebuggerClientTestAction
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
| 1.1 | 2026-12-09 | 复核 PR !1440：补充 client 类 UT 建会话重试（CreateSessionWithRetry）惯例。 |
