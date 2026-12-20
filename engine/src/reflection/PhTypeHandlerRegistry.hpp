#pragma once

#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <string>
#include <unordered_map>

// Binds behaviour to a reflected type, resolved along its lineage: the binding
// on the nearest type in the base-class chain wins. Registering for a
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

  void unbind(const std::string &typeName) { _bindings.erase(typeName); }
  void clear() { _bindings.clear(); }
  bool empty() const { return _bindings.empty(); }

  // Nearest binding for `typeName`, or null when nothing in its chain is bound.
  const Value *find(const std::string &typeName) const {
    if (typeName.empty())
      return nullptr;
    // Exact hit first: the common case, and it lets callers key bindings by
    // names the reflection registry does not know.
    if (auto it = _bindings.find(typeName); it != _bindings.end())
      return &it->second;
    return find(PhTypeRegistry::findType(typeName));
  }

  const Value *find(PhTypeInfo *type) const {
    if (type)
      for (PhTypeInfo *each : type->lineage())
        if (auto it = _bindings.find(each->name()); it != _bindings.end())
          return &it->second;
    return nullptr;
  }

private:
  std::unordered_map<std::string, Value> _bindings;
};
