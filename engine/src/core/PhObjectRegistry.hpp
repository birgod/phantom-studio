#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>

class PhObject;

// Global id -> live PhObject lookup, populated automatically by PhObject as
// instances are created/destroyed. Enables addressing any object by id across
// scenes (graph node targets) and is the foundation for future MCP / RPC /
// network sync and archive reference resolution.
namespace PhObjectRegistry {

PH_API PhObject *resolve(const std::string &id);
PH_API std::size_t count();

// Maintained by PhObject; not intended for general use.
void registerObject(const std::string &id, PhObject *object);
void unregisterObject(const std::string &id, PhObject *object);

} // namespace PhObjectRegistry
