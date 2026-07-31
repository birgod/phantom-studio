#include "PhCSharpInstance.hpp"

#include "PhDotNetBridge.hpp"

#include <vector>

namespace {

// A value the managed side produced: read it, then give the string back to the
// allocator that made it.
PhVariant takeManaged(PhDotNetValue value) {
  PhVariant result = phFromDotNetValue(value);
  if (value.type == PhDotNetValue_String && value.text) {
    if (auto *bridge = phDotNetBridge())
      bridge->freeString(const_cast<char *>(value.text));
  }
  return result;
}

// A value this side produced, freed once the call has been made.
void releaseNative(const PhDotNetValue &value) {
  if (value.type == PhDotNetValue_String)
    phFreeDotNetString(value.text);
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

  const PhDotNetValue converted = phToDotNetValue(value);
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
    converted.push_back(phToDotNetValue(arg));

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
