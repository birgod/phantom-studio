#include "scripting/PhScriptLibraryInstance.hpp"

#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptInterop.hpp"

#include <string>
#include <vector>

namespace {

// A value the script side produced: read it, then give its allocations back to
// the library that made them, which has an allocator of its own.
PhVariant takeScriptValue(const PhScriptLibrary &library, PhScriptValue value) {
  PhVariant result = phFromScriptValue(value);
  library.api().freeValue(value);
  return result;
}

} // namespace

PhScriptLibraryInstance::PhScriptLibraryInstance(
    std::shared_ptr<PhScriptLibrary> library, uint64_t handle,
    PhScriptClass description, const PhObject *host)
    : _library(std::move(library)), _handle(handle),
      _description(std::move(description)), _host(host) {}

PhScriptValue PhScriptLibraryInstance::given(const PhVariant &value) const {
  return phToScriptValue(value, [this](const PhVariant &object) -> uint64_t {
    const auto *running = _host ? dynamic_cast<const PhScriptLibraryInstance *>(
                                      PhScriptHost::instanceFor(*_host, object))
                                : nullptr;
    // Of this generation: another's is another library's.
    return running && running->_library == _library ? running->_handle : 0;
  });
}

PhScriptLibraryInstance::~PhScriptLibraryInstance() {
  if (_handle && _library)
    _library->api().destroy(_handle);
}

bool PhScriptLibraryInstance::hasMember(std::string_view name) const {
  if (!_handle)
    return false;
  return _library->api().has(_handle, std::string(name).c_str()) != 0;
}

PhVariant PhScriptLibraryInstance::get(std::string_view name) const {
  if (!_handle)
    return {};
  return takeScriptValue(
      *_library, _library->api().get(_handle, std::string(name).c_str()));
}

bool PhScriptLibraryInstance::set(std::string_view name,
                                  const PhVariant &value) {
  if (!_handle)
    return false;
  const PhScriptValue converted = given(value);
  const bool ok =
      _library->api().set(_handle, std::string(name).c_str(), converted) != 0;
  // Ours to free: this side allocated it, so it does not go back through the
  // library even though the library is what read it.
  phFreeScriptValue(converted);
  return ok;
}

PhVariant PhScriptLibraryInstance::call(std::string_view name,
                                        std::span<const PhVariant> args) {
  if (!_handle)
    return {};

  std::vector<PhScriptValue> converted;
  converted.reserve(args.size());
  for (const PhVariant &arg : args)
    converted.push_back(given(arg));

  PhScriptValue answer =
      _library->api().call(_handle, std::string(name).c_str(), converted.data(),
                           static_cast<int32_t>(converted.size()));

  for (const PhScriptValue &value : converted)
    phFreeScriptValue(value);
  return takeScriptValue(*_library, answer);
}

std::vector<PhScriptLibraryInstance::StateEntry>
PhScriptLibraryInstance::captureState() const {
  std::vector<StateEntry> state;
  state.reserve(_description.properties.size());
  // Exported members only. A port is a place a value passes through, not state
  // the object owns, and carrying one across a reload would restore a stale
  // reading over whatever the graph has since produced.
  for (const PhScriptProperty &property : _description.properties)
    state.emplace_back(property.name, get(property.name));
  return state;
}

void PhScriptLibraryInstance::restoreState(std::span<const StateEntry> state) {
  for (const auto &[name, value] : state) {
    // A member the new class no longer declares is dropped rather than
    // reported: losing one is what editing the script asked for.
    if (hasMember(name))
      set(name, value);
  }
}
