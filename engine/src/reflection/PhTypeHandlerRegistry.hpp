#pragma once

#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <string>
#include <unordered_map>
#include <vector>

// Binds behaviour to a reflected type, resolved through PhTypeChain: the
// binding on the nearest type in the base-class chain wins. Registering for a
// base type therefore covers every subclass, and a plugin binding a derived
// type overrides the engine's base binding regardless of load order.
//
// `Value` is whatever the caller keys off a type -- a std::shared_ptr to a
// provider, a factory std::function, a descriptor. This is the one registration
// idiom shared by thumbnails/previews, drop factories, importers and presets,
// replacing several hand-written canHandle() scans and if-else lookups.
template <typename Value> class PhTypeHandlerRegistry {
public:
  void bind(std::string typeName, Value value) {
    if (!typeName.empty())
      _bindings[std::move(typeName)] = std::move(value);
  }

  // Bind by C++ type, using its registered reflection name.
  template <typename T> void bindType(Value value) {
    if (PhTypeInfo *type = PhTypeRegistry::getType<T>())
      bind(type->getName(), std::move(value));
  }

  void unbind(const std::string &typeName) { _bindings.erase(typeName); }
  void clear() { _bindings.clear(); }
  bool empty() const { return _bindings.empty(); }

  // True when `typeName` itself is bound (no chain walk).
  bool isBound(const std::string &typeName) const {
    return _bindings.contains(typeName);
  }

  // Nearest binding for `typeName`, or null when nothing in its chain is bound.
  const Value *find(const std::string &typeName) const {
    if (typeName.empty())
      return nullptr;
    // Exact hit first: the common case, and it lets callers key bindings by
    // names the reflection registry does not know.
    if (auto it = _bindings.find(typeName); it != _bindings.end())
      return &it->second;
    return find(PhTypeRegistry::getTypeByName(typeName));
  }

  const Value *find(PhTypeInfo *type) const {
    const Value *found = nullptr;
    PhTypeChain::walk(type, [&](PhTypeInfo *t) {
      auto it = _bindings.find(t->getName());
      if (it == _bindings.end())
        return false;
      found = &it->second;
      return true;
    });
    return found;
  }

  std::vector<std::string> boundTypes() const {
    std::vector<std::string> names;
    names.reserve(_bindings.size());
    for (const auto &[name, _] : _bindings)
      names.push_back(name);
    return names;
  }

private:
  std::unordered_map<std::string, Value> _bindings;
};
