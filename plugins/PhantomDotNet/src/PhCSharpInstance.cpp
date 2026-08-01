#include "PhCSharpInstance.hpp"

#include "PhDotNetBridge.hpp"

#include <vector>

namespace {

// A value the managed side produced: read it, then give the string back to the
// allocator that made it.
PhVariant takeManaged(PhDotNetValue value) {
  // Copied, not referenced. What comes back for an engine value is a pointer
  // into an object the script owns: it is only good for as long as the script
  // keeps that value, and the engine puts what it reads into snapshots that
  // outlive the call and cross threads. A borrowed pointer there is a dangling
  // one waiting to happen -- and, being a reference rather than a value, it
  // also arrives as a shape the property panel has no editor for.
  PhVariant result = phCopyEngineValue(phFromDotNetValue(value));
  auto *bridge = phDotNetBridge();
  if (!bridge)
    return result;
  if (value.type == PhDotNetValue_String && value.text)
    bridge->freeString(const_cast<char *>(value.text));
  // An object carries its type name across too, and that string was allocated
  // by the same allocator as any other.
  if (value.type == PhDotNetValue_Object && value.typeName)
    bridge->freeString(const_cast<char *>(value.typeName));
  return result;
}

// A value this side produced, freed once the call has been made. The object's
// ownership is not released here: it was handed to the managed side, which
// holds it for as long as the script keeps the value.
void releaseNative(const PhDotNetValue &value) {
  if (value.type == PhDotNetValue_String)
    phFreeDotNetString(value.text);
  if (value.type == PhDotNetValue_Object)
    phFreeDotNetString(value.typeName);
}

// What crosses to a script: a copy of any reflected value, so the script's own
// is not the engine's. See phCopyEngineValue.
PhDotNetValue toManaged(const PhVariant &value) {
  return phToDotNetValue(phCopyEngineValue(value));
}

} // namespace

PhCSharpInstance::PhCSharpInstance(int64_t handle, PhScriptClass description)
    : _handle(handle), _description(std::move(description)) {}

PhCSharpInstance::~PhCSharpInstance() {
  if (auto *bridge = phDotNetBridge(); bridge && _handle)
    bridge->destroyInstance(_handle);
}

bool PhCSharpInstance::hasMember(std::string_view name) const {
  auto *bridge = phDotNetBridge();
  if (!bridge || !_handle)
    return false;
  return bridge->instanceHas(_handle, std::string(name).c_str());
}

PhVariant PhCSharpInstance::get(std::string_view name) const {
  auto *bridge = phDotNetBridge();
  if (!bridge || !_handle)
    return PhVariant();
  return takeManaged(bridge->instanceGet(_handle, std::string(name).c_str()));
}

bool PhCSharpInstance::set(std::string_view name, const PhVariant &value) {
  auto *bridge = phDotNetBridge();
  if (!bridge || !_handle)
    return false;

  const PhDotNetValue converted = toManaged(value);
  const bool ok =
      bridge->instanceSet(_handle, std::string(name).c_str(), converted);
  releaseNative(converted);
  return ok;
}

PhVariant PhCSharpInstance::call(std::string_view name,
                                 std::span<const PhVariant> args) {
  auto *bridge = phDotNetBridge();
  if (!bridge || !_handle)
    return PhVariant();

  std::vector<PhDotNetValue> converted;
  converted.reserve(args.size());
  for (const PhVariant &arg : args)
    converted.push_back(toManaged(arg));

  PhDotNetValue result =
      bridge->instanceCall(_handle, std::string(name).c_str(), converted.data(),
                           static_cast<int32_t>(converted.size()));

  for (const PhDotNetValue &value : converted)
    releaseNative(value);
  // The script has finished speaking, so an unfinished line is shown now
  // rather than waiting for a newline the next call might never write.
  phFlushDotNetOutput();
  return takeManaged(result);
}

std::vector<PhScriptInstance::StateEntry>
PhCSharpInstance::captureState() const {
  // Only exported members carry across: they are the ones the author declared
  // as part of the object's state, and the rest is whatever the last frame
  // happened to leave behind.
  std::vector<StateEntry> state;
  state.reserve(_description.properties.size());
  for (const PhScriptProperty &property : _description.properties)
    state.emplace_back(property.name, get(property.name));
  return state;
}

void PhCSharpInstance::restoreState(std::span<const StateEntry> state) {
  for (const StateEntry &entry : state)
    set(entry.first, entry.second);
}
