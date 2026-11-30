# ArkTS 静态调试

> 本目录新增结构或功能、调整协议或构建目标时，必须同步本指南、根指南及对应知识文档。

## 1. 项目定位

实现静态类型 ArkTS 的 CDP 调试。Inspector 实现 PtHooks，把方法进入、单步和异常事件交给调试器。

## 2. 目录与职责

| 任务 | 实现入口 | 修改风险 |
|---|---|---|
| 协议和连接 | inspector_server.cpp 分派协议域消息，connection/ 按 PANDA_TOOLING_ASIO 选择 ASIO 或 OHOS 后端。 | 🔴 连接后端的构建选择 |
| 断点与对象 | debugger/ 下的 BreakpointStorage、DebugInfoCache、ObjectRepository、ThreadState 分别管理断点、调试信息、对象和线程状态。 | 🔴 暂停期间的对象生命周期 |
| 求值和编码 | evaluation/ 负责表达式求值，types/ 和 json_serialization/ 管理协议类型及序列化。 | 🔴 表达式执行的线程归属 |
| 会话、源码和混合帧 | session_manager.cpp、source_manager.cpp 管理会话和源码，hybrid/ 提供静态帧适配。 | 🔴 跨运行时的帧标识 |

## 3. 知识路由

先读[ArkTS 静态调试子系统说明](../../docs/knowledge/ArkTS-Sta-Subsystem.md)，再按任务定位。

| 任务 | 修改路径 | 术语 | 先核对 |
|---|---|---|---|
| 调试钩子 | [inspector.cpp](inspector.cpp) | `PtHooks` | 运行时回调的线程 |
| 协议分派 | [inspector_server.cpp](inspector_server.cpp) | `InspectorServer` | 协议域与会话的匹配 |
| 对象检视 | [debugger/object_repository.cpp](debugger/object_repository.cpp) | `ObjectRepository` | 应用线程和锁的要求 |

### 3.1 协议、对象与栈

| 入口 | 修改时核对 |
|---|---|
| InspectorServer | 处理 Debugger、Runtime、Target 和 CPU 采样请求。堆快照请求由 runtime_core 的 InspectorServer 注册。本模块原生采样接口仅支持 CPU 采样。新增方法时同时更新协议类型、注册、Inspector 实现和响应测试。 |
| BreakpointStorage、EvaluationEngine | 一个源码位置可解析为多个断点；条件断点绑定单个位置，由应用线程在指定帧执行前端生成的 base64 字节码，仅布尔 true 触发暂停。暂停后在原位置新设普通断点时，ThreadState::TryContinue 一次性吞掉 resume 并重新暂停上报；HasPlainBreakpointAt 不求值条件，server 线程可调，详见 SDD"断点与单步"表。 |
| ObjectRepository | 帧和断点查询使用暂停期对象仓储。暂停时 CreateFrameObject 将帧局部变量固化为快照；Evaluate(setvalue) 后经 RefreshFrame→RefreshFrameObject 仅重建目标帧快照（RemoteObjectId 不变），使 getProperties 返回 post-evaluate 值。OnConsoleCall 在运行态也会于应用线程创建临时仓储转换参数；两条路径均须遵守 mutator 锁及句柄作用域。 |
| DebugInfoCache、SessionManager、SourceManager | 调试信息缓存由加载与查询线程共享。线程对应 sessionId，源码对应 script ID，维护各自的映射和锁。 |
| StaticFrameProvider、CreateAsyncStackTrace | 混合帧标记 isStaticFrame=true，保留作用域和远端对象类型；异步栈按运行时快照转换帧和父链，回归使用 tests/async_stack_promise_test_abc。 |

修改共享 Server 接口时分别编译 ASIO 与 OHOS WebSocket 后端；新增源文件时核对 GN 与 CMake 两份清单。

## 4. 约束与边界

在应用线程持 mutator lock 访问 ObjectRepository。处理 Inspector 请求前检查 VM 存活状态，保持构建期连接后端选择。

编辑前声明、需先确认的变更以及技能调用场景见[根指南](../../AGENTS.md)。

### 4.1 禁止项（Do not）

- ❌ 不要在未持 mutator lock 的线程操作 ObjectRepository。

### 4.2 需确认项（Ask before）

- 修改连接后端默认值或对象标识的有效期时，先确认目标平台与客户端。

## 5. 验证与完成标准

`ScopedManagedCodeThread` 需覆盖对象仓库从创建到析构的整个过程。`tests/debugger_state_test.cpp` 直接构造 WebSocket 端点，`arkinspector_tests_source` 因此显式依赖 `libwebsocket_server`。Unix 下的握手测试通过本地套接字对传递升级请求。异常暂停用例由服务线程发起属性查询、求值和恢复请求，应用线程负责访问对象仓库。

tests/ 的 debug_info_cache、inspector_server、object_repository、thread_state 等用例由 tests/BUILD.gn 组织；arkinspector_tests 是测试构建目标，运行结果另行记录。async-stack E2E 用例（tests/inspector_server.cpp 的 DISABLED_InspectorAsyncStackE2ETest，当前整体禁用）构造 InspectorServer 前须先 `ASSERT_EQ(Runtime::GetCurrent()->GetTools().AttachDebugSession(), DebugSessionAttachErrorCode::OK)`，否则异步栈快照路径未挂接调试会话；重新启用时保留该断言。

在 OpenHarmony 源码根目录执行

```bash
./build.sh --product-name rk3568 --build-target libarkinspector_plus
```

在已有 rk3568 构建图的 Linux x86_64 主机上，从 OpenHarmony 源码根目录运行单测

```bash
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 arkcompiler/toolchain/tooling/static/tests:arkinspector_testsActionWithoutQemu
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
| 1.1 | 2026-12-09 | 补充 resume 复查（TryContinue/HasPlainBreakpointAt）机制路由，同步 SDD。 |
| 1.2 | 2026-12-09 | 复核 PR !1440：补充 async-stack E2E 用例先 AttachDebugSession 的惯例。 |
