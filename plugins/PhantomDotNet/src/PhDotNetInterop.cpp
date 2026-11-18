#include "PhDotNetInterop.hpp"

#include "core/PhObjectAffinity.hpp"
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptHandle.hpp>
#include <scripting/PhScriptOutput.hpp>
#include "PhDotNetBridge.hpp"

#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

// What every object that crosses is on the wire: a handle in a box the managed
// side lets go of through releaseObject. `object` and `owner` are both the box,
// so an object read back from a script is always one of these.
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

// What the variant is holding, by reflected name. Empty when the type was
// never registered, in which case the managed side gets a bare handle -- which
// is all it could have done with it anyway.
std::string reflectedNameOf(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  return type ? type->getName() : std::string();
}

// Whether the pointee is one of the engine's own objects rather than a value.
//
// This decides who owns it. A PhObject belongs to the scene (or the resource
// server) and is only ever borrowed; anything else -- a Vector3f, a container
// -- exists solely because a getter returned it by value, and dies with the
// variant unless it is handed over.
bool isEngineObject(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  PhTypeInfo *root = PhTypeRegistry::getTypeByName("Object");
  return type && root &&
         (type == root || PhTypeRegistry::isDerivedFrom(type, root));
}

PhDotNetValue toInterop(const PhVariant &value);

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

PhDotNetValue toInterop(const PhVariant &value) {
  PhDotNetValue out{};
  out.type = PhDotNetValue_Null;
  if (!value.isValid() || value.isNull())
    return out;

  // Before the object branch below, which a container would otherwise answer:
  // it is held by a shared pointer like any other value object. A script wants
  // the elements, not a handle to something it cannot index.
  void *container = nullptr;
  if (PhContainerInfo *elements = sequentialOf(value, container)) {
    const size_t size = elements->getSize(container);
    auto *items = size ? new PhDotNetValue[size] : nullptr;
    for (size_t i = 0; i < size; ++i)
      items[i] = toInterop(elements->getAt(container, i));
    out.type = PhDotNetValue_List;
    out.items = items;
    out.count = static_cast<int32_t>(size);
    return out;
  }
  if (PhContainerInfo *entries = associativeOf(value, container)) {
    const std::vector<PhVariant> keys = entries->getKeys(container);
    auto *items = keys.empty() ? nullptr : new PhDotNetValue[keys.size() * 2];
    for (size_t i = 0; i < keys.size(); ++i) {
      items[i * 2] = toInterop(keys[i]);
      items[i * 2 + 1] = toInterop(entries->getValue(container, keys[i]));
    }
    out.type = PhDotNetValue_Map;
    out.items = items;
    out.count = static_cast<int32_t>(keys.size() * 2);
    return out;
  }

  switch (value.getValueType()) {
  case PhVariant::ValueType::BOOL:
    out.type = PhDotNetValue_Bool;
    out.integer = value.toBool() ? 1 : 0;
    return out;
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    out.type = PhDotNetValue_Double;
    out.number = value.toDouble();
    return out;
  case PhVariant::ValueType::STRING:
    out.type = PhDotNetValue_String;
    out.text = duplicate(value.toString());
    return out;
  default:
    break;
  }

  // Objects come across as a handle plus the name of what it points at, so the
  // managed side can build the class for that type instead of a bare handle.
  // The handle watches an engine object (a script keeps it past the object's
  // end and is told so) and owns a value the variant would free the moment this
  // call returns -- which is what makes reading `node.Position` safe.
  if (auto handle = PhScriptHandle::of(value)) {
    out.type = PhDotNetValue_Object;
    out.object = box(std::move(handle));
    out.owner = out.object;
    out.typeName = duplicate(reflectedNameOf(value));
    return out;
  }

  out.type = PhDotNetValue_Int;
  out.integer = value.toInteger();
  return out;
}

PhVariant fromInterop(const PhDotNetValue &value) {
  switch (value.type) {
  case PhDotNetValue_Bool:
    return PhVariant(value.integer != 0);
  case PhDotNetValue_Int:
    return PhVariant(value.integer);
  case PhDotNetValue_Double:
    return PhVariant(value.number);
  case PhDotNetValue_String:
    return PhVariant(std::string(value.text ? value.text : ""));
  case PhDotNetValue_List: {
    // Type-erased on purpose: the elements carry their own types, and the
    // engine has no vector<T> to instantiate from a name it only learns at
    // runtime. What a list *is* travels beside it, as the member's metadata.
    auto items = std::make_shared<std::vector<PhVariant>>();
    items->reserve(static_cast<size_t>(value.count));
    for (int32_t i = 0; i < value.count; ++i)
      items->push_back(fromInterop(value.items[i]));
    return PhVariant(std::move(items));
  }
  case PhDotNetValue_Map: {
    auto entries = std::make_shared<std::map<std::string, PhVariant>>();
    for (int32_t i = 0; i + 1 < value.count; i += 2)
      entries->emplace(fromInterop(value.items[i]).toString(),
                       fromInterop(value.items[i + 1]));
    return PhVariant(std::move(entries));
  }
  case PhDotNetValue_Object: {
    PhScriptHandle *handle = unbox(value.object);
    if (!handle)
      return PhVariant();
    // Gone, this throws: a destroyed object handed back is the script's
    // mistake to hear about, not a null to quietly pass on.
    void *instance = handle->resolve();
    // With the name, the variant carries the type the engine's own casts key
    // off -- which is what lets a script write back a Vector3f as well as a
    // node. Without it everything would have to be a PhObject, and a value
    // type handed to setProperty would be read as one.
    PhTypeInfo *type = value.typeName
                           ? PhTypeRegistry::getTypeByName(value.typeName)
                           : nullptr;
    if (type)
      return PhVariant::fromRawPtr(instance, &type->getTypeInfo(), false);
    return PhVariant(handle->object());
  }
  default:
    return PhVariant();
  }
}

// The type to reach a value through, or null when the pointer is a PhObject and
// can be asked what it is.
//
// Only a non-PhObject needs this. A PhObject answers with its *dynamic* type,
// which is what a script wants: a Node3d handed over as a PhObject still finds
// Node3d's properties.
PhTypeInfo *valueTypeOf(const char *objectType) {
  PhTypeInfo *type =
      objectType ? PhTypeRegistry::getTypeByName(objectType) : nullptr;
  PhTypeInfo *root = PhTypeRegistry::getTypeByName("Object");
  if (!type || !root || type == root ||
      PhTypeRegistry::isDerivedFrom(type, root))
    return nullptr;
  return type;
}

PhDotNetValue apiGetProperty(void *object, const char *objectType,
                             const char *name) {
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return PhDotNetValue{};
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return toInterop(type->getPropertyValue(handle->resolve(), name));
    PhVariant read;
    // On the thread the object belongs to: the script runs wherever its caller
    // does. Asked again there whether it is still there.
    phRunWhereOwned(handle->reference(), [&] {
      handle->resolve();
      read = handle->object()->getProperty(name);
    });
    return toInterop(read);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet get '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

int32_t apiSetProperty(void *object, const char *objectType, const char *name,
                       PhDotNetValue value) {
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return 0;
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return type->trySetPropertyValue(handle->resolve(), name,
                                       fromInterop(value))
                     .success
                 ? 1
                 : 0;
    const PhVariant written = fromInterop(value);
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
    PH_LOG_ERROR("DotNet set '{}' failed: {}", name, e.what());
    return 0;
  }
}

PhDotNetValue apiCallMethod(void *object, const char *objectType,
                            const char *name, const PhDotNetValue *args,
                            int32_t argCount) {
  PhScriptHandle *handle = unbox(object);
  if (!handle || !name)
    return PhDotNetValue{};
  try {
    std::vector<PhVariant> converted;
    converted.reserve(argCount > 0 ? size_t(argCount) : 0);
    for (int32_t i = 0; i < argCount; ++i)
      converted.push_back(fromInterop(args[i]));
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return toInterop(type->invoke(name, handle->resolve(), converted));
    PhVariant returned;
    phRunWhereOwned(handle->reference(), [&] {
      handle->resolve();
      returned = handle->object()->invoke(name, converted);
    });
    return toInterop(returned);
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet call '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

const char *apiTypeName(void *object) {
  PhScriptHandle *handle = unbox(object);
  if (PhObject *target = handle ? handle->object() : nullptr)
    return duplicate(target->getTypeName());
  return handle && handle->type() ? duplicate(handle->type()->getName())
                                  : nullptr;
}

int32_t apiIsAlive(void *object) {
  PhScriptHandle *handle = unbox(object);
  return handle && handle->isAlive() ? 1 : 0;
}

void apiFreeString(const char *text) { delete[] text; }

// Only the block. Each element's own string was freed as the managed side read
// it, the same way a lone value's is.
void apiFreeList(const PhDotNetValue *items) { delete[] items; }

void apiReleaseObject(void *owner) { delete static_cast<HandleBox *>(owner); }

PhDotNetValue apiCreateObject(const char *typeName, const PhDotNetValue *args,
                              int32_t argCount) {
  PhDotNetValue out{};
  out.type = PhDotNetValue_Null;
  PhTypeInfo *type =
      typeName ? PhTypeRegistry::getTypeByName(typeName) : nullptr;
  // A singleton declares no constructor and is still reachable by name: what
  // comes back is the one instance. `new PhantomEngine.PhEngine()` on the
  // script side is a script says "the engine", and refusing it left the
  // generated class with no way to be reached at all.
  if (!type || (type->getConstructorCount() == 0 && !type->isSingleton())) {
    PH_LOG_ERROR("DotNet: cannot construct '{}'", typeName ? typeName : "");
    return out;
  }

  std::vector<PhVariant> converted;
  converted.reserve(argCount > 0 ? size_t(argCount) : 0);
  for (int32_t i = 0; i < argCount; ++i)
    converted.push_back(fromInterop(args[i]));

  const PhVariant created = type->create(converted);
  auto shared = created.getObjectRef();
  if (!shared)
    return out;

  // Always with ownership, unlike a value merely being read: the caller asked
  // for this object to exist, so nothing else is holding it and letting go is
  // its job. (A shared_ptr makes that safe even if the object is handed to the
  // engine afterwards -- releasing then only decrements.)
  out.type = PhDotNetValue_Object;
  out.object = box(PhScriptHandle::owning(std::move(shared), type));
  out.owner = out.object;
  out.typeName = duplicate(type->getName());
  return out;
}

// Everything a C# script prints, assembled into lines.
PhScriptOutput &scriptOutput() {
  static PhScriptOutput output("csharp");
  return output;
}

void apiLogAt(int32_t level, const char *file, int32_t line,
              const char *message) {
  if (!message)
    return;
  const spdlog::level::level_enum severity = level == 0   ? spdlog::level::debug
                                             : level == 2 ? spdlog::level::warn
                                             : level == 3 ? spdlog::level::err
                                                          : spdlog::level::info;
  PhLog::logAt(severity, file ? file : "", line,
               std::string("DotNet: ") + message);
}

void apiOutput(int32_t stream, const char *text) {
  if (!text)
    return;
  scriptOutput().write(stream == 1 ? PhScriptOutput::Stream::Error
                                   : PhScriptOutput::Stream::Out,
                       text);
}

void apiLog(int32_t level, const char *message) {
  if (!message)
    return;
  switch (level) {
  case 0:
    PH_LOG_DEBUG("DotNet: {}", message);
    break;
  case 2:
    PH_LOG_WARN("DotNet: {}", message);
    break;
  case 3:
    PH_LOG_ERROR("DotNet: {}", message);
    break;
  default:
    PH_LOG_INFO("DotNet: {}", message);
    break;
  }
}

} // namespace

PhDotNetValue phToDotNetValue(const PhVariant &value) {
  return toInterop(value);
}

PhVariant phFromDotNetValue(const PhDotNetValue &value) {
  return fromInterop(value);
}

void phFreeDotNetString(const char *text) { delete[] text; }

void phFreeDotNetValue(const PhDotNetValue &value) {
  if (value.type == PhDotNetValue_String)
    phFreeDotNetString(value.text);
  if (value.type == PhDotNetValue_Object)
    phFreeDotNetString(value.typeName);
  if (value.type == PhDotNetValue_List || value.type == PhDotNetValue_Map) {
    for (int32_t i = 0; i < value.count; ++i)
      phFreeDotNetValue(value.items[i]);
    delete[] value.items;
  }
}

void phFreeManagedValue(const PhDotNetValue &value) {
  auto *bridge = phDotNetBridge();
  if (!bridge)
    return;
  if (value.type == PhDotNetValue_String && value.text)
    bridge->freeString(const_cast<char *>(value.text));
  if (value.type == PhDotNetValue_Object && value.typeName)
    bridge->freeString(const_cast<char *>(value.typeName));
  if ((value.type == PhDotNetValue_List || value.type == PhDotNetValue_Map) &&
      value.items) {
    for (int32_t i = 0; i < value.count; ++i)
      phFreeManagedValue(value.items[i]);
    bridge->freeString(
        reinterpret_cast<char *>(const_cast<PhDotNetValue *>(value.items)));
  }
}

PhVariant phCopyEngineValue(const PhVariant &value) {
  if (!value.isValid() || isEngineObject(value))
    return value;

  // A list is copied element by element, for the same reason a lone value is:
  // what arrives from a script points into the script's own objects, and those
  // are gone by the time the engine reads what it stored.
  void *container = nullptr;
  if (PhContainerInfo *elements = sequentialOf(value, container)) {
    auto copy = std::make_shared<std::vector<PhVariant>>();
    const size_t size = elements->getSize(container);
    copy->reserve(size);
    for (size_t i = 0; i < size; ++i)
      copy->push_back(phCopyEngineValue(elements->getAt(container, i)));
    return PhVariant(std::move(copy));
  }
  if (PhContainerInfo *entries = associativeOf(value, container)) {
    auto copy = std::make_shared<std::map<std::string, PhVariant>>();
    for (const PhVariant &key : entries->getKeys(container))
      copy->emplace(key.toString(),
                    phCopyEngineValue(entries->getValue(container, key)));
    return PhVariant(std::move(copy));
  }

  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  const void *source =
      value.isRawRef() ? value.getRawPtr() : value.getObjectRef().get();
  if (!type || !source || type->getConstructorCount() == 0)
    return value;

  PhVariant copy = type->create();
  void *target = copy.getObjectRef().get();
  if (!target)
    return value;
  for (const PhPropertyInfo &property : type->getProperties()) {
    if (property.isReadOnly())
      continue;
    type->trySetPropertyValue(
        target, property.getName(),
        type->getPropertyValue(const_cast<void *>(source), property.getName()));
  }
  return copy;
}

void phFlushDotNetOutput() { scriptOutput().flush(); }

namespace {

using SignalHandler = void (*)(void *context, PhDotNetValue event);

// The signal `name` of what `object` holds, and the object as it takes it.
const PhSignalInfo *signalOf(void *object, const char *name, void *&owner) {
  PhScriptHandle *handle = unbox(object);
  PhObject *target = handle ? handle->object() : nullptr;
  PhTypeInfo *type = target ? target->getTypeInfo() : nullptr;
  if (!type || !name)
    return nullptr;
  return type->findSignal(name, dynamic_cast<void *>(target), &owner);
}

uint64_t apiConnectSignal(void *object, const char *name, SignalHandler handler,
                          void *context) {
  void *owner = nullptr;
  const PhSignalInfo *signal =
      handler ? signalOf(object, name, owner) : nullptr;
  if (!signal) {
    PH_LOG_ERROR("DotNet: there is no signal '{}' to connect to",
                 name ? name : "");
    return 0;
  }
  return signal->connect(owner, [signal, handler, context](const void *event) {
    const PhDotNetValue value = toInterop(signal->copyEvent(event));
    handler(context, value);
    phFreeDotNetValue(value);
  });
}

void apiDisconnectSignal(void *object, const char *name, uint64_t id) {
  void *owner = nullptr;
  if (const PhSignalInfo *signal = signalOf(object, name, owner))
    signal->disconnect(owner, id);
}

} // namespace

void *phDotNetWatch(PhObject *object) {
  return box(PhScriptHandle::watching(object));
}

extern "C" const PhDotNetHostApi *phDotNetHostApi() {
  static const PhDotNetHostApi api{
      apiGetProperty,   apiSetProperty,     apiCallMethod,    apiTypeName,
      apiFreeString,    apiFreeList,        apiReleaseObject, apiCreateObject,
      apiLog,           apiOutput,          apiLogAt,         apiIsAlive,
      apiConnectSignal, apiDisconnectSignal};
  return &api;
}
