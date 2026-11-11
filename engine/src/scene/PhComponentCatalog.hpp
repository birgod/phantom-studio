#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <map>
#include <string>
#include <vector>

// What components a kind of node can take, for Add Component, scripts and
// the agent: every type that derives from `baseName` (a kind's component base,
// "Component3d") and can be built, the base itself included -- a component
// that runs a script is one of those with a script in its slot.

// Their names, sorted.
PH_API std::vector<std::string>
phComponentTypeNames(const std::string &baseName);
// One of them: its name, the name it reads as, its category, its metadata and
// its properties. Empty when `typeName` is not one of them.
PH_API std::map<std::string, PhVariant>
phDescribeComponentType(const std::string &baseName,
                        const std::string &typeName);
// Every one of them, described.
PH_API std::vector<PhVariant>
phComponentTypeCatalog(const std::string &baseName);
