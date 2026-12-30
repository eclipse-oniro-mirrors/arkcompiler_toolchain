/**
 * Copyright (c) 2022-2026 Huawei Device Co., Ltd.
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

#include "object_repository.h"

#include "include/tooling/pt_lang_extension.h"
#include "runtime/handle_scope-inl.h"

namespace ark::tooling::inspector {

namespace {
// Converts a primitive TypedValue to its string representation for use as
// a RemoteObject description (e.g. enum underlying values).
std::string TypedValueToString(const TypedValue &value)
{
    switch (value.GetType()) {
        case panda_file::Type::TypeId::U1:
            return value.GetAsU1() ? "true" : "false";
        case panda_file::Type::TypeId::I8:
            return std::to_string(value.GetAsI8());
        case panda_file::Type::TypeId::U8:
            return std::to_string(value.GetAsU8());
        case panda_file::Type::TypeId::I16:
            return std::to_string(value.GetAsI16());
        case panda_file::Type::TypeId::U16:
            return std::to_string(value.GetAsU16());
        case panda_file::Type::TypeId::I32:
            return std::to_string(value.GetAsI32());
        case panda_file::Type::TypeId::U32:
            return std::to_string(value.GetAsU32());
        case panda_file::Type::TypeId::F32:
            return std::to_string(value.GetAsF32());
        case panda_file::Type::TypeId::F64:
            return std::to_string(value.GetAsF64());
        case panda_file::Type::TypeId::I64:
            return std::to_string(value.GetAsI64());
        case panda_file::Type::TypeId::U64:
            return std::to_string(value.GetAsU64());
        default:
            return {};
    }
}
}  // namespace

ObjectRepository::ObjectRepository()
    : extension_(ManagedThread::GetCurrent()->GetLanguageContext().CreatePtLangExt()),
      scope_(ManagedThread::GetCurrent())
{
}

RemoteObject ObjectRepository::CreateGlobalObject()
{
    return RemoteObject::Object("[Global]", GLOBAL_OBJECT_ID, "Global object");
}

bool ObjectRepository::IsSkippedVariable(std::string varName)
{
    return varName == "opt";
}

RemoteObject ObjectRepository::CreateFrameObject(const PtFrame &frame, const std::map<std::string, TypedValue> &locals,
                                                 std::optional<RemoteObject> &objThis)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    auto properties = CreateFrameProperties(locals, objThis);

    auto id = counter_++;
    frames_.emplace(id, std::move(properties));
    frameObjectIds_.push_back(id);

    return RemoteObject::Object("", id, "Frame #" + std::to_string(frame.GetFrameId()));
}

std::vector<PropertyDescriptor> ObjectRepository::CreateFrameProperties(const std::map<std::string, TypedValue> &locals,
                                                                        std::optional<RemoteObject> &objThis)
{
    std::vector<PropertyDescriptor> properties;
    properties.reserve(locals.size());
    auto thisParamName = extension_->GetThisParameterName();
    for (const auto &[paramName, value] : locals) {
        // skip unrelated paramName
        if (IsSkippedVariable(paramName)) {
            continue;
        }
        auto obj = CreateObject(value);
        if (paramName == thisParamName) {
            objThis.emplace(std::move(obj));
        } else {
            properties.emplace_back(paramName, std::move(obj));
        }
    }
    return properties;
}

bool ObjectRepository::RefreshFrameObject(size_t frameIndex, const std::map<std::string, TypedValue> &locals)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    if (frameIndex >= frameObjectIds_.size()) {
        LOG(WARNING, DEBUGGER) << "RefreshFrameObject: unknown frame index " << frameIndex;
        return false;
    }

    auto id = frameObjectIds_[frameIndex];
    auto fIt = frames_.find(id);
    if (fIt == frames_.end()) {
        LOG(WARNING, DEBUGGER) << "RefreshFrameObject: frame object " << id << " not found";
        return false;
    }

    // `this` is not refreshed: it cannot be assigned; its field values are
    // read live through `objects_` anyway.
    std::optional<RemoteObject> objThis;
    // Replace the frame snapshot in place so the RemoteObjectId held by the
    // client stays valid; local variables pointing to new objects are
    // deduplicated by `objects_` (same heap object - same id) or get a new id
    // (the old id is kept so previously sent references remain resolvable).
    fIt->second = CreateFrameProperties(locals, objThis);
    return true;
}

RemoteObject ObjectRepository::CreateObject(TypedValue value)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    switch (value.GetType()) {
        case panda_file::Type::TypeId::INVALID:
        case panda_file::Type::TypeId::VOID:
            return RemoteObject::Undefined();
        case panda_file::Type::TypeId::U1:
            return RemoteObject::Boolean(value.GetAsU1());
        case panda_file::Type::TypeId::I8:
            return RemoteObject::Number(value.GetAsI8());
        case panda_file::Type::TypeId::U8:
            return RemoteObject::Number(value.GetAsU8());
        case panda_file::Type::TypeId::I16:
            return RemoteObject::Number(value.GetAsI16());
        case panda_file::Type::TypeId::U16: {
            // U16 represents chars, need to be converted as String for IDE
            uint16_t utf16Char = value.GetAsU16();
            auto utf8Char = ark::utf::ConvertUtf16ToUtf8(utf16Char, 0, false);
            std::string result(reinterpret_cast<const char*>(utf8Char.ch.data()), utf8Char.n);
            return RemoteObject::String(std::move(result));
        }
        case panda_file::Type::TypeId::I32:
            return RemoteObject::Number(value.GetAsI32());
        case panda_file::Type::TypeId::U32:
            return RemoteObject::Number(value.GetAsU32());
        case panda_file::Type::TypeId::F32:
            return RemoteObject::Number(value.GetAsF32());
        case panda_file::Type::TypeId::F64:
            return RemoteObject::Number(value.GetAsF64());
        case panda_file::Type::TypeId::I64:
            return RemoteObject::Number(value.GetAsI64());
        case panda_file::Type::TypeId::U64:
            return RemoteObject::Number(value.GetAsU64());
        case panda_file::Type::TypeId::REFERENCE:
            return CreateObject(value.GetAsReference());
        case panda_file::Type::TypeId::TAGGED:
            return CreateObject(value.GetAsTagged());
    }
    UNREACHABLE();
}

std::vector<PropertyDescriptor> ObjectRepository::GetProperties(RemoteObjectId id, bool generatePreview)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    auto properties = GetProperties(id);
    // disable object preview for now, this params should be false by default from IDE
    generatePreview = false;
    if (generatePreview) {
        for (auto &property : properties) {
            if (property.IsAccessor()) {
                continue;
            }

            RemoteObject &value = property.GetValue();
            auto preview = CreateObjectPreview(value);
            if (preview.has_value()) {
                value.SetObjectPreview(std::move(*preview));
            }
        }
    }

    return properties;
}

std::optional<ObjectPreview> ObjectRepository::CreateObjectPreview(RemoteObject &remobj)
{
    auto valueId = remobj.GetObjectId();
    if (!valueId.has_value()) {
        return {};
    }

    ObjectPreview preview(remobj.GetType(), GetProperties(*valueId));

    return preview;
}

RemoteObject ObjectRepository::CreateObject(coretypes::TaggedValue value)
{
    if (value.IsHeapObject()) {
        return CreateObject(value.GetHeapObject());
    }
    if (value.IsUndefined() || value.IsHole()) {
        return RemoteObject::Undefined();
    }
    if (value.IsNull()) {
        return RemoteObject::Null();
    }
    if (value.IsBoolean()) {
        return RemoteObject::Boolean(value.IsTrue());
    }
    if (value.IsInt()) {
        return RemoteObject::Number(value.GetInt());
    }
    if (value.IsDouble()) {
        return RemoteObject::Number(value.GetDouble());
    }
    UNREACHABLE();
}

RemoteObject ObjectRepository::CreateObject(ObjectHeader *object)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    if (object == nullptr) {
        // The static inspector is ArkTS-Sta specific: a raw null reference
        // denotes `undefined` (`null` is the std.core.Null singleton,
        // serialized as CDP null by IsNullOrUndefined below).
        return RemoteObject::Undefined();
    }

    if (auto str = extension_->GetAsString(object)) {
        return RemoteObject::String(*str);
    }

    if (auto bigintStr = extension_->GetAsBigIntString(object)) {
        return RemoteObject::BigIntString(*bigintStr);
    }

    // Language-specific null/undefined singletons (e.g. ETS NullValue) should
    // be serialized as CDP null rather than a generic object.
    if (extension_->IsNullOrUndefined(object)) {
        return RemoteObject::Null();
    }

    RemoteObjectId id;

    // SUPPRESS_CSA_NEXTLINE(alpha.core.WasteObjHeader)
    auto it = std::find_if(objects_.begin(), objects_.end(), [object](auto &p) { return p.second.GetPtr() == object; });
    if (it == objects_.end()) {
        id = counter_++;

        objects_.emplace(std::piecewise_construct, std::forward_as_tuple(id),
                         std::forward_as_tuple(ManagedThread::GetCurrent(), object));
    } else {
        id = it->first;
    }

    // SUPPRESS_CSA_NEXTLINE(alpha.core.WasteObjHeader)
    if (auto arrayLen = extension_->GetLengthIfArray(object)) {
        // SUPPRESS_CSA_NEXTLINE(alpha.core.WasteObjHeader)
        return RemoteObject::Array(extension_->GetClassName(object), *arrayLen, id);
    }

    // ETS enum objects: set description to the underlying primitive value
    // (e.g. "0" for Color.RED with value 0) so the debugger displays the
    // enum's value rather than just the class name.
    auto className = extension_->GetClassName(object);
    std::optional<std::string> description;
    if (auto enumVal = extension_->GetEnumValue(object)) {
        description = TypedValueToString(*enumVal);
    }

    // SUPPRESS_CSA_NEXTLINE(alpha.core.WasteObjHeader)
    return RemoteObject::Object(className, id, std::move(description));
}

std::vector<PropertyDescriptor> ObjectRepository::GetProperties(RemoteObjectId id)
{
    ASSERT(ManagedThread::GetCurrent()->GetMutatorLock()->HasLock());

    auto fIt = frames_.find(id);
    if (fIt != frames_.end()) {
        ASSERT(objects_.find(id) == objects_.end());
        return fIt->second;
    }

    std::vector<PropertyDescriptor> properties;
    auto propertyHandler = [this, &properties](auto &name, auto value, auto isFinal, auto isAccessor) {
        auto property = isAccessor ? PropertyDescriptor::Accessor(name, CreateObject(value))
                                   : PropertyDescriptor(name, CreateObject(value));
        if (!isAccessor && isFinal) {
            property.SetWritable(false);
        }
        properties.emplace_back(std::move(property));
    };

    if (id == GLOBAL_OBJECT_ID) {
        ASSERT(objects_.find(id) == objects_.end());
        extension_->EnumerateGlobals(propertyHandler);
    } else {
        auto oIt = objects_.find(id);
        if (oIt == objects_.end()) {
            LOG(INFO, DEBUGGER) << "Unknown object ID " << id;
            return {};
        }

        extension_->EnumerateProperties(oIt->second.GetPtr(), propertyHandler);
    }

    return properties;
}
}  // namespace ark::tooling::inspector
