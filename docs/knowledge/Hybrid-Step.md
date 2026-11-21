# 混合调试的帧提取与单步

## 1. 找到对应的实现

混合调用栈需要按帧选择运行时。跨运行时单步还需要告诉目标调试器应在哪个方向接管暂停。两条路径分别使用下列入口。

| 修改场景 | 先读 | 应保持的行为 |
|---|---|---|
| 统一帧信息和对象字段 | [frame_info.h](../../tooling/hybrid_step/frame_info.h) | objectId 由各自调试器的对象仓储解释。 |
| 注册、注销或提取帧 | [FrameInfoExtractor](../../tooling/hybrid_step/frame_info_extractor.cpp) | 静态帧共享一个 provider；动态帧按 VM 查找。 |
| 跨运行时单步方向 | [HybridSingleStepper](../../tooling/hybrid_step/hybrid_single_stepper.cpp) | 两个方向各有标志和锁。读取标志本身不会消费这次步进。 |
| 从静态代码步入动态代码 | [JSPtHooks::SingleStep](../../tooling/dynamic/backend/js_pt_hooks.cpp) | 遇到内部行先继续执行；到达可暂停的用户代码行后清标志，再通知暂停。 |

## 2. 注册与失败路径

注册同一动态 VM 会替换原 provider；注销仅移除指定 VM 的动态条目。调用 ExtractFrameInfo 时，提取器先写入 isStaticFrame，再在锁内调用所选 provider。provider 回调中重入同一个提取器会再次申请同一把锁，应避免这种调用链。找不到 provider 或条目为空时，提取器写入 hasInfo=false 并返回 false；找到时返回 provider 的执行结果。

## 3. 验证

[帧提取用例](../../tooling/dynamic/test/frame_info_extractor_test.cpp)覆盖注册、注销、空 provider 与未知 VM。[单步标志用例](../../tooling/dynamic/test/hybrid_single_stepper_test.cpp)覆盖方向标志的读写和复位。两者由[动态调试测试清单](../../tooling/dynamic/test/BUILD.gn)编入 DebuggerTest。

在 Linux x86_64 主机的 OpenHarmony 源码根目录执行。第二条命令使用已生成的 rk3568 构建图。

```bash
./build.sh --product-name rk3568 --build-target arkhybridstep
prebuilts/build-tools/linux-x86/bin/ninja -w dupbuild=warn -C out/rk3568 arkcompiler/toolchain/tooling/dynamic/test:DebuggerTestActionWithoutQemu
```

涉及 IDE 可见行为时，另用含静态和动态调用的应用分别验证两个步进方向，记录暂停位置、会话及栈帧类型，并检查恢复后是否重复暂停。
