# Inspector 会话管理

> 本目录新增结构或功能、调整协议或构建目标时，必须同步本指南、根指南及对应知识文档。

## 1. 项目定位

接收 DevEco Studio 的调试和调优命令，将 WebSocket 消息转交给相应运行时。

## 2. 目录与职责

| 任务 | 实现入口 | 修改风险 |
|---|---|---|
| 会话启动与退出 | inspector.cpp 管理 VM 与 Inspector 的映射，ws_server.cpp 管理连接和消息回调。 | 🔴 会话与 VM 绑定 |
| 多会话与协议域注册 | connect_server.cpp、connect_inspector.cpp 注册 ArkUI、WMS 等回调。 | 🔴 协议域回调生命周期 |
| 加载与静态分派 | library_loader.cpp 封装跨平台动态库加载，init_static.cpp 接入静态运行时。 | 🔴 运行时函数装载 |

## 3. 知识路由

先读[Inspector 会话管理子系统说明](../docs/knowledge/Inspector-Subsystem.md)，再按任务定位。

| 任务 | 修改路径 | 术语 | 先核对 |
|---|---|---|---|
| 会话启动与退出 | [inspector.cpp](inspector.cpp) | `g_inspectors` | VM 与会话的绑定 |
| 协议域注册 | [connect_inspector.cpp](connect_inspector.cpp) | `ConnectServer` | 回调所属的连接 |
| 运行时加载 | [library_loader.cpp](library_loader.cpp) | `LibraryLoader` | 动态库句柄的生命周期 |

### 3.1 会话入口与返回值

| 入口 | 路由与生命周期 |
|---|---|
| `StartDebug` | 以普通模式创建会话，带 sessionId 的消息仍交给动态调试器。 |
| `StartDebugForSocketpair`、`InitializeDebuggerForSocketpair` | 开启混合模式后，缺少 sessionId 时走动态端，空串或数字字符串走静态端，非法字符串被丢弃。停止会话时使用匹配的模式。 |
| `debuggerPostTask_` | 先检查 DispatchStatus，再唤醒调试线程。socketpair 路径通过 GetThreadOrTaskId 校验线程或 FFRT 任务身份。 |
| `StartServerForSocketPair` | 共用一个 ConnectServer。ConnectRequest 校验请求再交给 ArkUI、WMS、仓颉、性能采样或录制回调。调整注册时检查回调重置顺序。 |
| `LibraryLoader`、`init_static.cpp` | 动态端 g_handle 属于加载线程，解析出的函数指针进程共享。`ResetServiceLocked(isCloseHandle=true)` 与 `StopDebug` 关闭 g_handle 时必须同步置 `g_hasArkFuncsInited=false`，保证同进程可重新加载初始化。静态端 g_debuggerHandle 为全局句柄，访问时须遵循既有同步约定。 |

GetJsBacktrace 和 OperateJsDebugMessage 的失败路径可返回空字符串字面量。成功时动态端使用 new char[]，静态端使用 malloc。V1 的 DebugResponse 未记录分配方式，调用方必须先明确来源和释放约定，避免统一调用 free。修改并发路径前核对 g_mutex、g_sendMutex、g_connectMutex 和 wsMutex_ 的归属。

## 4. 约束与边界

同一 VM 只关联一个 Inspector。退出时检查线程归属，避免调试线程在 StopDebug 中等待自身。混合会话按 sessionId 分派。

编辑前声明、需先确认的变更以及技能调用场景见[根指南](../AGENTS.md)。

### 4.1 禁止项（Do not）

- ❌ 不要在调试线程中调用 StopDebug。
- ❌ 不要关闭 g_handle 后不重置 g_hasArkFuncsInited——同进程二次初始化会跳过加载，函数指针指向已卸载库（host UT 多套件连跑即触发）。

### 4.2 需确认项（Ask before）

- 改变会话归属或协议分派规则时，先确认 IDE 与运行时的兼容约定。

## 5. 验证与完成标准

`InspectorConnectTest` 在 Linux 主机及 OHOS 设备上使用子进程验证动态与静态调试库入口的符号解析与调用转发。加载器状态只在该用例的子进程中生效，父进程通过 waitpid 检查退出状态。真实调试器也在独立子进程中启动并调用 StopDebug，避免污染父进程。连接测试的客户端完成后退出，父进程负责回收并校验结果。OHOS ARM32 的系统库可能把 dlsym 重定向到 __dlsym_time64，测试入口和链接选项需要同步。子进程在退出前调用可用的 gcov 接口写出计数。

test/inspector_test.cpp 覆盖 StartDebug、socketpair 和 StopDebug，test/connect_server_test.cpp 覆盖连接服务。

在 OpenHarmony 源码根目录执行

```bash
./build.sh --product-name rk3568 --build-target ark_debugger
./build.sh --product-name rk3568 --build-target connectserver_debugger
```

在已有 rk3568 构建图的 Linux x86_64 主机上，从 OpenHarmony 源码根目录运行单测

```bash
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 arkcompiler/toolchain/inspector/test:InspectorConnectTestActionWithoutQemu
```

在已配置的 ark_standalone_build 根目录执行

```bash
python ark.py x64.debug InspectorConnectTestAction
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
| 1.1 | 2026-12-09 | 复核 PR !1440：补充关闭 g_handle 须重置 g_hasArkFuncsInited 的契约与禁止项。 |
