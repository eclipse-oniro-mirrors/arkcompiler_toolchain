/**
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef PANDA_TOOLING_INSPECTOR_SOURCE_FILE_H
#define PANDA_TOOLING_INSPECTOR_SOURCE_FILE_H

#include <string_view>

namespace ark::tooling::inspector {
inline bool IsArkTsSourceFile(std::string_view sourceFile)
{
    // Synthetic URLs do not describe a source file. They can embed an ABC path that
    // happens to contain ".ats", so reject them before suffix matching.
    if (sourceFile.rfind("disasm://", 0) == 0) {
        return false;
    }

    const std::string_view fileName = sourceFile.substr(sourceFile.find_last_of('/') + 1);
    auto hasExtension = [fileName](std::string_view extension) {
        return fileName.size() >= extension.size() &&
               fileName.compare(fileName.size() - extension.size(), extension.size(), extension) == 0;
    };
    return hasExtension(".ets") || hasExtension(".ats");
}
}  // namespace ark::tooling::inspector

#endif  // PANDA_TOOLING_INSPECTOR_SOURCE_FILE_H
