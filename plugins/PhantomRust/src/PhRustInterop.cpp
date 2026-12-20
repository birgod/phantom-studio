#include "PhRustInterop.hpp"

#include "core/PhObjectAffinity.hpp"
#include <PhEngine.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptHandle.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptOutput.hpp>
#include <PhProject.hpp>

#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

// What every object that crosses is on the wire: a handle in a box the script
// side gives back through releaseObject (PhRustValue::object). An object a
// script passes back is always one of these.
using HandleBox = std::shared_ptr<PhScriptHandle>;

void *box(std::shared_ptr<PhScriptHandle> handle) {
  return handle ? new HandleBox(std::move(handle)) : nullptr;
}

PhScriptHandle *unbox(void *object) {
  auto *boxed = static_cast<HandleBox *>(object);
  return boxed ? boxed->get() : nullptr;
}

char *duplicate(const std::string &text) {
  char *copy = new char[text.size() + 1];
  std::memcpy(copy, text.c_str(), text.size() + 1);
  return copy;
}

// What the variant is holding, by reflected name. Empty when the type was never
// registered, in which case the script side gets a bare pointer -- which is all
// it could have done with it anyway.
std::string reflectedNameOf(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::findType(&value.typeInfo());
  return type ? type->name() : std::string();
}

bool isEngineObject(PhTypeInfo *type) {
  return type && type->isDerivedFrom(PhTypeRegistry::getType<PhObject>());
}

// The container a variant is holding, or null for anything else. Asked of every
// value that crosses, so it has to be safe for a number: one holding a number
// has no pointer to read and says so by refusing.
PhContainerInfo *containerOf(const PhVariant &value, void *&ptr) {
  ptr = value.isRawRef()      ? value.rawPtr()
        : value.isObjectRef() ? value.objectRef().get()
                              : nullptr;
  PhTypeInfo *type =
      ptr ? PhTypeRegistry::findType(&value.typeInfo()) : nullptr;
  return type && type->isContainer() ? type->containerInfo() : nullptr;
}

PhContainerInfo *sequentialOf(const PhVariant &value, void *&ptr) {
  PhContainerInfo *info = containerOf(value, ptr);
  return info && info->type() == PhContainerType::Sequential ? info : nullptr;
}

PhContainerInfo *associativeOf(const PhVariant &value, void *&ptr) {
  PhContainerInfo *info = containerOf(value, ptr);
  return info && info->type() == PhContainerType::Associative ? info : nullptr;
}

// The reflected type to reach a member through, for a pointer that is *not* a
// PhObject. A PhObject answers with its own dynamic type, which is what a
// script wants: a Node3d handed over as a PhObject still finds Node3d's
// properties.
PhTypeInfo *valueTypeOf(const char *objectType) {
  PhTypeInfo *type = objectType && *objectType
                         ? PhTypeRegistry::findType(objectType)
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
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return PhRustValue{};
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return phToRustValue(type->getPropertyValue(handle->resolve(), name));
    PhVariant read;
    // On the thread the object belongs to: the script runs wherever its caller
    // does. Asked again there whether it is still there.
    phRunWhereOwned(handle->reference(), [&] {
      handle->resolve();
      read = handle->object()->getProperty(name);
    });
    return phToRustValue(read);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: reading '{}' failed: {}", name, e.what());
    return PhRustValue{};
  }
}

int32_t apiSetProperty(void *object, const char *objectType, const char *name,
                       PhRustValue value) {
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return 0;
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return type->trySetPropertyValue(handle->resolve(), name,
                                       phFromRustValue(value))
                     .success
                 ? 1
                 : 0;
    const PhVariant written = phFromRustValue(value);
    bool set = false;
    phRunWhereOwned(handle->reference(), [&] {
      handle->resolve();
      set = handle->object()->setProperty(name, written);
      // A resource's users follow a script's write as they do a person's.
      if (set)
        phPropertyEdited(handle->object());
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
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return PhRustValue{};
  try {
    std::vector<PhVariant> converted;
    converted.reserve(argCount > 0 ? size_t(argCount) : 0);
    for (int32_t i = 0; i < argCount; ++i)
      converted.push_back(phFromRustValue(args[i]));
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return phToRustValue(type->invoke(name, handle->resolve(), converted));
    PhVariant returned;
    phRunWhereOwned(handle->reference(), [&] {
      handle->resolve();
      returned = handle->object()->invoke(name, converted);
    });
    return phToRustValue(returned);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: calling '{}' failed: {}", name, e.what());
    return PhRustValue{};
  }
}

const char *apiTypeName(void *object) {
  PhScriptHandle *handle = unbox(object);
  if (PhObject *target = handle ? handle->object() : nullptr)
    return duplicate(target->typeName());
  return handle && handle->type() ? duplicate(handle->type()->name()) : nullptr;
}

void apiFreeString(const char *text) { delete[] text; }

void apiFreeList(const PhRustValue *items) { delete[] items; }

void apiReleaseObject(void *owner) { delete static_cast<HandleBox *>(owner); }

void *apiRetainObject(void *object) {
  auto *boxed = static_cast<HandleBox *>(object);
  return boxed ? new HandleBox(*boxed) : nullptr;
}

int32_t apiIsAlive(void *object) {
  PhScriptHandle *handle = unbox(object);
  return handle && handle->isAlive() ? 1 : 0;
}

// What two handles to one object share: where it is, while it is there.
void *apiObjectKey(void *object) {
  PhScriptHandle *handle = unbox(object);
  return handle ? handle->get() : nullptr;
}

PhRustValue apiCreateObject(const char *typeName, const PhRustValue *args,
                            int32_t argCount) {
  PhRustValue out{};
  out.type = PhRustValue_Null;
  PhTypeInfo *type = typeName ? PhTypeRegistry::findType(typeName) : nullptr;
  if (!type || (type->constructorCount() == 0 && !type->isSingleton())) {
    PH_LOG_ERROR("Rust: cannot construct '{}'", typeName ? typeName : "");
    return out;
  }

  std::vector<PhVariant> converted;
  converted.reserve(argCount > 0 ? size_t(argCount) : 0);
  for (int32_t i = 0; i < argCount; ++i)
    converted.push_back(phFromRustValue(args[i]));

  const PhVariant created = type->create(converted);
  auto shared = created.objectRef();
  if (!shared)
    return out;

  // Always with ownership, unlike a value merely being read: the caller asked
  // for this object to exist, so nothing else is holding it and letting go is
  // its job.
  out.type = PhRustValue_Object;
  out.object = box(PhScriptHandle::owning(std::move(shared), type));
  out.owner = out.object;
  out.typeName = duplicate(type->name());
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
    if (const PhProject *project = PhEngine::instance().project())
      path = std::filesystem::path(project->root()) / path;
  const PhLog::Level severity = level == 0   ? PhLog::Level::Debug
                                : level == 2 ? PhLog::Level::Warn
                                : level == 3 ? PhLog::Level::Error
                                             : PhLog::Level::Info;
  PhLog::logAt(severity, path.string(), line, std::string("Rust: ") + message);
}

void apiOutput(int32_t stream, const char *text) {
  if (!text)
    return;
  scriptOutput().write(stream == 1 ? PhScriptOutput::Stream::Error
                                   : PhScriptOutput::Stream::Out,
                       text);
}

// The signal `name` of what `object` holds, and the object as it takes it.
const PhSignalInfo *signalOf(void *object, const char *name, void *&owner) {
  PhScriptHandle *handle = unbox(object);
  PhObject *target = handle ? handle->object() : nullptr;
  PhTypeInfo *type = target ? target->typeInfo() : nullptr;
  if (!type || !name)
    return nullptr;
  return type->resolveSignal(name, dynamic_cast<void *>(target), &owner);
}

uint64_t apiConnectSignal(void *object, const char *name,
                          void (*handler)(void *, PhRustValue), void *context,
                          void (*release)(void *)) {
  // The script's closure lives exactly as long as the connection: the last
  // copy of the callback going is what frees it, whichever way it goes.
  std::shared_ptr<void> held(context, [release](void *each) {
    if (release)
      release(each);
  });
  void *owner = nullptr;
  const PhSignalInfo *signal =
      handler ? signalOf(object, name, owner) : nullptr;
  if (!signal) {
    PH_LOG_ERROR("Rust: there is no signal '{}' to connect to",
                 name ? name : "");
    return 0;
  }
  // A copy of what it is: a script's class is declared anew while its objects
  // are connected to.
  return signal->connect(
      owner, [signal = *signal, handler, held](const void *event) {
        const PhRustValue value = phToRustValue(signal.copyEvent(event));
        handler(held.get(), value);
        phFreeRustValue(value);
      });
}

void apiDisconnectSignal(void *object, const char *name, uint64_t id) {
  void *owner = nullptr;
  if (const PhSignalInfo *signal = signalOf(object, name, owner))
    signal->disconnect(owner, id);
}

void apiEmitSignal(void *object, const char *name, PhRustValue value) {
  PhScriptHandle *handle = unbox(object);
  const PhObject *target = handle ? handle->object() : nullptr;
  PhScriptHost *host = target ? PhScriptHost::find(*target) : nullptr;
  if (!host) {
    PH_LOG_ERROR("Rust: '{}' is told by no script: the object is gone, or "
                 "runs none",
                 name ? name : "");
    return;
  }
  try {
    host->tell(name ? name : "", phFromRustValue(value));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Rust: telling '{}' failed: {}", name ? name : "", e.what());
  }
}

const PhRustHostApi kHostApi{
    apiGetProperty, apiSetProperty, apiCallMethod,    apiTypeName,
    apiFreeString,  apiFreeList,    apiReleaseObject, apiCreateObject,
    apiLog,         apiOutput,      apiLogAt,         apiRetainObject,
    apiIsAlive,     apiObjectKey,   apiConnectSignal, apiDisconnectSignal,
    apiEmitSignal,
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

  switch (value.valueType()) {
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

  // Objects cross as a handle plus the name of what it points at, so the
  // script side can present it as that type rather than a bare handle. The
  // handle watches an engine object (a script keeps it past the object's end
  // and is told so) and owns a value the variant would free the moment this
  // call returns -- which is what makes reading `node.position()` safe.
  if (auto handle = PhScriptHandle::of(value)) {
    out.type = PhRustValue_Object;
    out.object = box(std::move(handle));
    out.owner = out.object;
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
    PhScriptHandle *handle = unbox(value.object);
    if (!handle)
      return {};
    // Gone, this throws: a destroyed object handed back is the script's
    // mistake to hear about, not a null to quietly pass on.
    void *instance = handle->resolve();
    // With the name, the variant carries the type the engine's own casts key
    // off -- which is what lets a script write back a Vector3f as well as a
    // node. Without it everything would have to be a PhObject, and a value
    // type handed to setProperty would be read as one.
    PhTypeInfo *type =
        value.typeName ? PhTypeRegistry::findType(value.typeName) : nullptr;
    if (type && !isEngineObject(type))
      return PhVariant::fromRawPtr(instance, &type->typeInfo(), false);
    return PhScriptHandle::valueOf(handle->object());
  }
  default:
    return {};
  }
}

void phFreeRustValue(const PhRustValue &value) {
  delete[] value.text;
  delete[] value.typeName;
  if (value.owner)
    delete static_cast<HandleBox *>(value.owner);
  // Each element owns its own allocations, so a nested list is nothing special.
  if (value.items) {
    for (int32_t i = 0; i < value.count; ++i)
      phFreeRustValue(value.items[i]);
    delete[] value.items;
  }
}

const PhRustHostApi *phRustHostApi() { return &kHostApi; }

void *phRustWatch(PhObject *object) {
  return box(PhScriptHandle::watching(object));
}

void phRustReleaseWatch(void *watched) { apiReleaseObject(watched); }
