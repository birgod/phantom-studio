#include "PhRustInterop.hpp"
#include "PhObjectAffinity.hpp"

#include <PhContainerInfo.hpp>
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhScriptOutput.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>

#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

char *duplicate(const std::string &text) {
  char *copy = new char[text.size() + 1];
  std::memcpy(copy, text.c_str(), text.size() + 1);
  return copy;
}

// What the variant is holding, by reflected name. Empty when the type was never
// registered, in which case the script side gets a bare pointer -- which is all
// it could have done with it anyway.
std::string reflectedNameOf(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  return type ? type->getName() : std::string();
}

bool isEngineObject(PhTypeInfo *type) {
  PhTypeInfo *root = PhTypeRegistry::getTypeByName("Object");
  return type && root &&
         (type == root || PhTypeRegistry::isDerivedFrom(type, root));
}

// The container a variant is holding, or null for anything else. Asked of every
// value that crosses, so it has to be safe for a number: one holding a number
// has no pointer to read and says so by refusing.
PhContainerInfo *containerOf(const PhVariant &value, void *&ptr) {
  ptr = value.isRawRef()      ? value.getRawPtr()
        : value.isObjectRef() ? value.getObjectRef().get()
                              : nullptr;
  PhTypeInfo *type =
      ptr ? PhTypeRegistry::getType(&value.getTypeInfo()) : nullptr;
  return type && type->isContainer() ? type->getContainerInfo() : nullptr;
}

PhContainerInfo *sequentialOf(const PhVariant &value, void *&ptr) {
  PhContainerInfo *info = containerOf(value, ptr);
  return info && info->getType() == PhContainerType::Sequential ? info
                                                                : nullptr;
}

PhContainerInfo *associativeOf(const PhVariant &value, void *&ptr) {
  PhContainerInfo *info = containerOf(value, ptr);
  return info && info->getType() == PhContainerType::Associative ? info
                                                                 : nullptr;
}

// The reflected type to reach a member through, for a pointer that is *not* a
// PhObject. A PhObject answers with its own dynamic type, which is what a
// script wants: a Node3d handed over as a PhObject still finds Node3d's
// properties.
PhTypeInfo *valueTypeOf(const char *objectType) {
  PhTypeInfo *type = objectType && *objectType
                         ? PhTypeRegistry::getTypeByName(objectType)
                         : nullptr;
  return isEngineObject(type) ? nullptr : type;
}

// Everything a Rust script prints, assembled into lines.
PhScriptOutput &scriptOutput() {
  static PhScriptOutput output("rust");
  return output;
}

PhRustValue apiGetProperty(void *object, const char *objectType,
                           const char *name) {
  if (!object || !name)
    return PhRustValue{};
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return phToRustValue(type->getPropertyValue(object, name));
    PhVariant read;
    // On the thread the object belongs to: the script runs wherever its caller
    // does.
    phRunWhereOwned(static_cast<PhObject *>(object), [&] {
      read = static_cast<PhObject *>(object)->getProperty(name);
    });
    return phToRustValue(read);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: reading '{}' failed: {}", name, e.what());
    return PhRustValue{};
  }
}

int32_t apiSetProperty(void *object, const char *objectType, const char *name,
                       PhRustValue value) {
  if (!object || !name)
    return 0;
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return type->trySetPropertyValue(object, name, phFromRustValue(value))
                     .success
                 ? 1
                 : 0;
    const PhVariant written = phFromRustValue(value);
    bool set = false;
    phRunWhereOwned(static_cast<PhObject *>(object), [&] {
      set = static_cast<PhObject *>(object)->setProperty(name, written);
    });
    return set ? 1 : 0;
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: writing '{}' failed: {}", name, e.what());
    return 0;
  }
}

PhRustValue apiCallMethod(void *object, const char *objectType,
                          const char *name, const PhRustValue *args,
                          int32_t argCount) {
  if (!object || !name)
    return PhRustValue{};
  try {
    std::vector<PhVariant> converted;
    converted.reserve(argCount > 0 ? size_t(argCount) : 0);
    for (int32_t i = 0; i < argCount; ++i)
      converted.push_back(phFromRustValue(args[i]));
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return phToRustValue(type->invoke(name, object, converted));
    PhVariant returned;
    phRunWhereOwned(static_cast<PhObject *>(object), [&] {
      returned = static_cast<PhObject *>(object)->invoke(name, converted);
    });
    return phToRustValue(returned);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: calling '{}' failed: {}", name, e.what());
    return PhRustValue{};
  }
}

const char *apiTypeName(void *object) {
  auto *target = static_cast<PhObject *>(object);
  return target ? duplicate(target->getTypeName()) : nullptr;
}

void apiFreeString(const char *text) { delete[] text; }

void apiFreeList(const PhRustValue *items) { delete[] items; }

void apiReleaseObject(void *owner) {
  delete static_cast<std::shared_ptr<void> *>(owner);
}

PhRustValue apiCreateObject(const char *typeName, const PhRustValue *args,
                            int32_t argCount) {
  PhRustValue out{};
  out.type = PhRustValue_Null;
  PhTypeInfo *type =
      typeName ? PhTypeRegistry::getTypeByName(typeName) : nullptr;
  if (!type || (type->getConstructorCount() == 0 && !type->isSingleton())) {
    PH_LOG_ERROR("Rust: cannot construct '{}'", typeName ? typeName : "");
    return out;
  }

  std::vector<PhVariant> converted;
  converted.reserve(argCount > 0 ? size_t(argCount) : 0);
  for (int32_t i = 0; i < argCount; ++i)
    converted.push_back(phFromRustValue(args[i]));

  const PhVariant created = type->create(converted);
  auto shared = created.getObjectRef();
  if (!shared)
    return out;

  // Always with ownership, unlike a value merely being read: the caller asked
  // for this object to exist, so nothing else is holding it and letting go is
  // its job.
  out.type = PhRustValue_Object;
  out.object = shared.get();
  out.typeName = duplicate(type->getName());
  out.owner = new std::shared_ptr<void>(std::move(shared));
  return out;
}

void apiLog(int32_t level, const char *message) {
  if (!message)
    return;
  switch (level) {
  case 0:
    PH_LOG_DEBUG("Rust: {}", message);
    break;
  case 2:
    PH_LOG_WARN("Rust: {}", message);
    break;
  case 3:
    PH_LOG_ERROR("Rust: {}", message);
    break;
  default:
    PH_LOG_INFO("Rust: {}", message);
    break;
  }
}

void apiLogAt(int32_t level, const char *file, int32_t line,
              const char *message) {
  if (!message)
    return;
  std::filesystem::path path(file ? file : "");
  if (!path.empty() && path.is_relative())
    path =
        std::filesystem::path(PhEngine::getInstance().getProjectRoot()) / path;
  const spdlog::level::level_enum severity = level == 0   ? spdlog::level::debug
                                             : level == 2 ? spdlog::level::warn
                                             : level == 3 ? spdlog::level::err
                                                          : spdlog::level::info;
  PhLog::logAt(severity, path.string(), line, std::string("Rust: ") + message);
}

void apiOutput(int32_t stream, const char *text) {
  if (!text)
    return;
  scriptOutput().write(stream == 1 ? PhScriptOutput::Stream::Error
                                   : PhScriptOutput::Stream::Out,
                       text);
}

const PhRustHostApi kHostApi{
    apiGetProperty, apiSetProperty, apiCallMethod,    apiTypeName,
    apiFreeString,  apiFreeList,    apiReleaseObject, apiCreateObject,
    apiLog,         apiOutput,      apiLogAt,
};

} // namespace

PhRustValue phToRustValue(const PhVariant &value) {
  PhRustValue out{};
  out.type = PhRustValue_Null;
  if (!value.isValid() || value.isNull())
    return out;

  // Before the object branch below, which a container would otherwise answer:
  // it is held by a shared pointer like any other value object. A script wants
  // the elements, not a handle to something it cannot index.
  void *container = nullptr;
  if (PhContainerInfo *elements = sequentialOf(value, container)) {
    const size_t size = elements->getSize(container);
    auto *items = size ? new PhRustValue[size] : nullptr;
    for (size_t i = 0; i < size; ++i)
      items[i] = phToRustValue(elements->getAt(container, i));
    out.type = PhRustValue_List;
    out.items = items;
    out.count = static_cast<int32_t>(size);
    return out;
  }
  if (PhContainerInfo *entries = associativeOf(value, container)) {
    const std::vector<PhVariant> keys = entries->getKeys(container);
    auto *items = keys.empty() ? nullptr : new PhRustValue[keys.size() * 2];
    for (size_t i = 0; i < keys.size(); ++i) {
      items[i * 2] = phToRustValue(keys[i]);
      items[i * 2 + 1] = phToRustValue(entries->getValue(container, keys[i]));
    }
    out.type = PhRustValue_Map;
    out.items = items;
    out.count = static_cast<int32_t>(keys.size() * 2);
    return out;
  }

  switch (value.getValueType()) {
  case PhVariant::ValueType::BOOL:
    out.type = PhRustValue_Bool;
    out.integer = value.toBool() ? 1 : 0;
    return out;
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
    out.type = PhRustValue_Int;
    out.integer = value.toInt64();
    return out;
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    out.type = PhRustValue_Double;
    out.number = value.toDouble();
    return out;
  case PhVariant::ValueType::STRING:
    out.type = PhRustValue_String;
    out.text = duplicate(value.toString());
    return out;
  default:
    break;
  }

  // Objects cross as a pointer plus the name of what it points at, so the
  // script side can present it as that type rather than a bare handle.
  if (auto shared = value.getObjectRef()) {
    out.type = PhRustValue_Object;
    out.object = shared.get();
    out.typeName = duplicate(reflectedNameOf(value));
    // A value the variant owns would be freed the moment this call returns,
    // leaving the script holding a dangling pointer. Handing over a reference
    // of its own is what makes reading `node.position()` safe.
    //
    // Never for a PhObject: the scene owns those, and letting a script's side
    // drop the last reference would destroy one at a moment nothing chose.
    if (!isEngineObject(PhTypeRegistry::getType(&value.getTypeInfo())))
      out.owner = new std::shared_ptr<void>(std::move(shared));
    return out;
  }
  if (void *raw = value.getRawPtr()) {
    out.type = PhRustValue_Object;
    out.object = raw;
    out.typeName = duplicate(reflectedNameOf(value));
    return out;
  }

  out.type = PhRustValue_Int;
  out.integer = value.toInteger();
  return out;
}

PhVariant phFromRustValue(const PhRustValue &value) {
  switch (value.type) {
  case PhRustValue_Bool:
    return PhVariant(value.integer != 0);
  case PhRustValue_Int:
    return PhVariant(value.integer);
  case PhRustValue_Double:
    return PhVariant(value.number);
  case PhRustValue_String:
    return PhVariant(std::string(value.text ? value.text : ""));
  case PhRustValue_List: {
    // Type-erased on purpose: the elements carry their own types, and the
    // engine has no vector<T> to instantiate from a name it only learns at
    // runtime. What a list *is* travels beside it, as the member's metadata.
    auto items = std::make_shared<std::vector<PhVariant>>();
    items->reserve(static_cast<size_t>(value.count > 0 ? value.count : 0));
    for (int32_t i = 0; i < value.count; ++i)
      items->push_back(phFromRustValue(value.items[i]));
    return PhVariant(std::move(items));
  }
  case PhRustValue_Map: {
    auto entries = std::make_shared<std::map<std::string, PhVariant>>();
    for (int32_t i = 0; i + 1 < value.count; i += 2)
      entries->emplace(phFromRustValue(value.items[i]).toString(),
                       phFromRustValue(value.items[i + 1]));
    return PhVariant(std::move(entries));
  }
  case PhRustValue_Object: {
    if (!value.object)
      return {};
    // With the name, the variant carries the type the engine's own casts key
    // off -- which is what lets a script write back a Vector3f as well as a
    // node. Without it everything would have to be a PhObject, and a value
    // type handed to setProperty would be read as one.
    PhTypeInfo *type = value.typeName
                           ? PhTypeRegistry::getTypeByName(value.typeName)
                           : nullptr;
    if (type && !isEngineObject(type))
      return PhVariant::fromRawPtr(value.object, &type->getTypeInfo(), false);
    return PhVariant(static_cast<PhObject *>(value.object));
  }
  default:
    return {};
  }
}

void phFreeRustValue(const PhRustValue &value) {
  delete[] value.text;
  delete[] value.typeName;
  if (value.owner)
    delete static_cast<std::shared_ptr<void> *>(value.owner);
  // Each element owns its own allocations, so a nested list is nothing special.
  if (value.items) {
    for (int32_t i = 0; i < value.count; ++i)
      phFreeRustValue(value.items[i]);
    delete[] value.items;
  }
}

const PhRustHostApi *phRustHostApi() { return &kHostApi; }
