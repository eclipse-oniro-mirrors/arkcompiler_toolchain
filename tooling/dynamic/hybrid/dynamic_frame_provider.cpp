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

#include "dynamic_frame_provider.h"

#include "agent/debugger_impl.h"
#include "base/pt_types.h"
#include "ecmascript/debugger/debugger_api.h"
#include "ecmascript/jspandafile/js_pandafile.h"
#include "ecmascript/method.h"
#include "common/log_wrapper.h"

namespace panda::ecmascript::tooling {

using panda::tooling::hybrid_step::UnifiedFrameInfo;

bool DynamicFrameProvider::ExtractFrameInfo(const void *framePtr,
                                            panda::tooling::hybrid_step::UnifiedFrameInfo &info)
{
    if (framePtr == nullptr) {
        LOG_DEBUGGER(ERROR) << "DynamicFrameProvider: invalid input (null framePtr)";
        info.hasInfo = false;
        return false;
    }

    // Convert void* to FrameHandler*
    const FrameHandler *frameHandler = static_cast<const FrameHandler *>(framePtr);

    if (!frameHandler->HasFrame()) {
        LOG_DEBUGGER(ERROR) << "DynamicFrameProvider: frame has no frame";
        info.hasInfo = false;
        return false;
    }

    // Use DebuggerImpl::GenerateCallFrame to get complete frame information (with scope chain)
    CallFrame callFrame;
    CallFrameId callFrameId = 0;  // Dummy ID, we just need the info
    if (!debugger_->GenerateCallFrame(&callFrame, frameHandler, callFrameId, true)) {
        LOG_DEBUGGER(ERROR) << "DynamicFrameProvider: failed to generate call frame";
        info.hasInfo = false;
        return false;
    }

    // Extract basic information from CallFrame
    info.methodName = callFrame.GetFunctionName();
    info.sourceFile = callFrame.GetUrl();

    if (callFrame.GetLocation() != nullptr) {
        info.lineNumber = callFrame.GetLocation()->GetLine();
        info.columnNumber = callFrame.GetLocation()->GetColumn();
    }

    // ===== Extract scope chain =====
    const std::vector<std::unique_ptr<Scope>> *dynamicScopes = callFrame.GetScopeChain();
    if (dynamicScopes != nullptr) {
        info.scopeChain.reserve(dynamicScopes->size());
        for (const auto &dynamicScope : *dynamicScopes) {
            panda::tooling::hybrid_step::UnifiedScope unifiedScope;

            // Convert scope type
            std::string scopeTypeStr = dynamicScope->GetType();
            if (scopeTypeStr == "global") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::GLOBAL;
            } else if (scopeTypeStr == "local") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::LOCAL;
            } else if (scopeTypeStr == "closure") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::CLOSURE;
            } else if (scopeTypeStr == "with") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::WITH;
            } else if (scopeTypeStr == "catch") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::CATCH;
            } else if (scopeTypeStr == "block") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::BLOCK;
            } else if (scopeTypeStr == "module") {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::MODULE;
            } else {
                unifiedScope.type = panda::tooling::hybrid_step::UnifiedScope::Type::LOCAL;
            }

            // Convert scope name (if present)
            if (dynamicScope->HasName()) {
                unifiedScope.name = dynamicScope->GetName();
            }

            // Convert scope object
            const RemoteObject *dynamicObj = dynamicScope->GetObject();
            if (dynamicObj != nullptr) {
                unifiedScope.object = ConvertToUnifiedRemoteObject(*dynamicObj);
            }

            info.scopeChain.push_back(std::move(unifiedScope));
        }
    }

    // Extract this object
    const RemoteObject *dynamicThis = callFrame.GetThis();
    if (dynamicThis != nullptr) {
        info.thisObject = ConvertToUnifiedRemoteObject(*dynamicThis);
    }

    // Extract return value (if present)
    if (callFrame.HasReturnValue()) {
        const RemoteObject *dynamicRet = callFrame.GetReturnValue();
        if (dynamicRet != nullptr) {
            info.returnValue = ConvertToUnifiedRemoteObject(*dynamicRet);
        }
    }

    info.isStaticFrame = false;
    info.hasInfo = true;

    LOG_DEBUGGER(DEBUG) << "DynamicFrameProvider: extracted info - method=" << info.methodName
                        << ", file=" << info.sourceFile
                        << ", line=" << info.lineNumber
                        << ", column=" << info.columnNumber
                        << ", scopes=" << info.scopeChain.size();

    return true;
}

panda::tooling::hybrid_step::UnifiedRemoteObject DynamicFrameProvider::ConvertToUnifiedRemoteObject(
    const RemoteObject &dynamicObj)
{
    panda::tooling::hybrid_step::UnifiedRemoteObject unifiedObj;

    // Convert type
    std::string typeStr = dynamicObj.GetType();
    if (typeStr == RemoteObject::TypeName::Undefined) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::UNDEFINED;
    } else if (typeStr == "null") {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::NULL_VALUE;
    } else if (typeStr == RemoteObject::TypeName::Boolean) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::BOOLEAN;
    } else if (typeStr == RemoteObject::TypeName::Number) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::NUMBER;
    } else if (typeStr == RemoteObject::TypeName::String) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::STRING;
    } else if (typeStr == RemoteObject::TypeName::Object) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::OBJECT;
    } else if (typeStr == RemoteObject::TypeName::Function) {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::FUNCTION;
    } else {
        unifiedObj.type = panda::tooling::hybrid_step::UnifiedRemoteObject::Type::OBJECT;
    }

    // Copy class name
    if (dynamicObj.HasClassName()) {
        unifiedObj.className = dynamicObj.GetClassName();
    }

    // Copy description (if present)
    if (dynamicObj.HasDescription()) {
        unifiedObj.description = dynamicObj.GetDescription();
    }

    return unifiedObj;
}

} // namespace panda::ecmascript::tooling
