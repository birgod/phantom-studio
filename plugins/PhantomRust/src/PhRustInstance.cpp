#include "PhRustInstance.hpp"

#include "PhRustInterop.hpp"

#include <string>
#include <vector>

namespace {

// A value the script side produced: read it, then give its allocations back to
// the library that made them. Freeing it here would hand it to the wrong
// allocator -- each cdylib links its own copy of the Rust standard library.
PhVariant takeScriptValue(const PhRustLibrary &library, PhRustValue value) {
  PhVariant result = phFromRustValue(value);
  library.api().freeValue(value);
  return result;
}

} // namespace

PhRustInstance::PhRustInstance(std::shared_ptr<PhRustLibrary> library,
                               uint64_t handle, PhScriptClass description)
    : _library(std::move(library)), _handle(handle),
      _description(std::move(description)) {}

PhRustInstance::~PhRustInstance() {
  if (_handle && _library)
    _library->api().destroy(_handle);
}

bool PhRustInstance::hasMember(std::string_view name) const {
  if (!_handle)
    return false;
  return _library->api().has(_handle, std::string(name).c_str()) != 0;
}

PhVariant PhRustInstance::get(std::string_view name) const {
  if (!_handle)
    return {};
  return takeScriptValue(
      *_library, _library->api().get(_handle, std::string(name).c_str()));
}

bool PhRustInstance::set(std::string_view name, const PhVariant &value) {
  if (!_handle)
    return false;
  const PhRustValue converted = phToRustValue(value);
  const bool ok =
      _library->api().set(_handle, std::string(name).c_str(), converted) != 0;
  // Ours to free: this side allocated it, so it does not go back through the
  // library even though the library is what read it.
  phFreeRustValue(converted);
  return ok;
}

PhVariant PhRustInstance::call(std::string_view name,
                               std::span<const PhVariant> args) {
  if (!_handle)
    return {};

  std::vector<PhRustValue> converted;
  converted.reserve(args.size());
  for (const PhVariant &arg : args)
    converted.push_back(phToRustValue(arg));

  PhRustValue answer =
      _library->api().call(_handle, std::string(name).c_str(), converted.data(),
                           static_cast<int32_t>(converted.size()));

  for (const PhRustValue &value : converted)
    phFreeRustValue(value);
  return takeScriptValue(*_library, answer);
}

std::vector<PhRustInstance::StateEntry> PhRustInstance::captureState() const {
  std::vector<StateEntry> state;
  state.reserve(_description.properties.size());
  // Exported members only. A port is a place a value passes through, not state
  // the object owns, and carrying one across a reload would restore a stale
  // reading over whatever the graph has since produced.
  for (const PhScriptProperty &property : _description.properties)
    state.emplace_back(property.name, get(property.name));
  return state;
}

void PhRustInstance::restoreState(std::span<const StateEntry> state) {
  for (const auto &[name, value] : state) {
    // A member the new class no longer declares is dropped rather than
    // reported: losing one is what editing the script asked for.
    if (hasMember(name))
      set(name, value);
  }
}
