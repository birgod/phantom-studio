#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <string>
#include <typeinfo>
#include <vector>

class PhTypeInfo;

// Which components may coexist on one node.
//
// Node lookups like getComponent<PhShapeProvider2d>() return the first match,
// so a second component answering the same lookup would be silently ignored --
// the node would look edited but draw the other one. Two reflection
// declarations turn that into a rejected add instead:
//
//   .type_meta(PhMeta::Unique, true)                          one per type
//   .type_meta(PhMeta::ExclusiveRoles, PhShapeProvider2d::Role) one per role
//
// Roles are space separated when a component fills several. The names live as
// `Role` constants on the provider interfaces, so a declaration cannot drift
// from the lookup it guards.
//
// A third declaration says what a component needs beside it:
//
//   .type_meta(PhMeta::RequiresComponents, "CanvasLayerComponent")
//
// That one is advisory -- the editor does not offer the component elsewhere --
// and deliberately not enforced by addComponent: components load in the order
// they were saved, and a node whose canvas was removed and added back again
// saves its output first. Enforcing it would drop that output on the next load.

// Builds the PhMeta::ExclusiveRoles value from provider Role constants, so a
// declaration names the interface it guards instead of repeating its string.
template <typename... Roles> std::string phExclusiveRoles(Roles... roles) {
  std::string joined;
  ((joined += (joined.empty() ? "" : " "), joined += roles), ...);
  return joined;
}

// Roles `type` occupies. Empty when it declares none.
PH_API std::vector<std::string> phComponentRoles(const PhTypeInfo *type);

// Reflected name of the overlay component that edits `type` in the viewport
// (PhMeta::EditComponent), or empty when the type is not viewport-editable.
PH_API std::string phEditComponentFor(const PhTypeInfo *type);

// Type name of the component already on the node that `candidate` conflicts
// with, or empty when `candidate` may be added. `present` is the node's current
// component types; null entries are skipped.
PH_API std::string
phComponentConflict(const PhTypeInfo *candidate,
                    const std::vector<const PhTypeInfo *> &present);

// The type `candidate` requires (PhMeta::RequiresComponents) that nothing in
// `present` is or derives from, or empty when all are there.
PH_API std::string
phComponentMissingRequirement(const PhTypeInfo *candidate,
                              const std::vector<const PhTypeInfo *> &present);

class PhSceneNode;

// The component types currently on `node`, for phComponentConflict.
PH_API std::vector<const PhTypeInfo *>
phPresentComponentTypes(const PhSceneNode &node);
template <typename NodeT>
std::vector<const PhTypeInfo *> phPresentComponentTypes(const NodeT &node) {
  std::vector<const PhTypeInfo *> present;
  for (auto *component : node.getAllComponents())
    if (component)
      present.push_back(component->getTypeInfo());
  return present;
}

// Conflict for adding a component of `candidate` to `node`; empty when allowed.
template <typename NodeT>
std::string phComponentConflictOn(const NodeT &node,
                                  const PhTypeInfo *candidate) {
  return phComponentConflict(candidate, phPresentComponentTypes(node));
}
