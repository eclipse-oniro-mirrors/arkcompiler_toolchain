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

#ifndef ARKCOMPILER_TOOLCHAIN_INSPECTOR_TEST_STATE_H
#define ARKCOMPILER_TOOLCHAIN_INSPECTOR_TEST_STATE_H

#include <functional>
#include "inspector/connect_inspector.h"
#include "inspector/inspector.h"

namespace OHOS::ArkCompiler::Toolchain {
extern std::unique_ptr<ConnectInspector> g_inspector;
extern std::function<void(bool)> g_setConnectCallBack;
void RejectNextWorkerCreation();
void CheckInChild(const std::function<void()> &check, const std::function<void()> &parent = {});
void *HandleDebugManager(void *server);
const DebuggerPostTask &GetDebuggerPostTask(int tid);
void OnMessage(const std::string &message);
}  // namespace OHOS::ArkCompiler::Toolchain

#endif  // ARKCOMPILER_TOOLCHAIN_INSPECTOR_TEST_STATE_H
