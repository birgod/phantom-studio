#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <map>
#include <string>
#include <vector>

class PhTypeInfo;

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

// The component base a node type takes (its PhMeta::ComponentBase, looked up
// through its bases: a scripted Node3d takes 3D components). Empty for a type
// that is not a node.
PH_API std::string phNodeComponentBase(const PhTypeInfo *nodeType);
// The kind a component type is of: the first of its bases that derives
// straight from NodeComponent ("Component3d"), or empty.
PH_API std::string phComponentFamily(const PhTypeInfo *componentType);
// The properties a node type's Transform card shows (its
// PhMeta::TransformProperties, through its bases), in order.
PH_API std::vector<std::string>
phNodeTransformProperties(const PhTypeInfo *nodeType);
