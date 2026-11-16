#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>

class PhSceneObject;
class PhNodeComponent;

// One component as a clipboard carries it (Copy Component): its saved values
// and which kind of component it is. A copy is TOML, like a copy of nodes,
// and never mistaken for one -- each names its own kind.
struct PH_API PhCopiedComponent {
  std::string kind;     // its family (phComponentFamily: "Component3d")
  std::string typeName; // the reflected type, as `__type` names it
  PhArchive values;
};

// Empty when there is nothing to copy (an editor-only component, an object
// that is not a component).
PH_API std::string phCopyComponent(const PhSceneObject &component);
PH_API std::optional<PhCopiedComponent>
phReadCopiedComponent(std::string_view text);

// A new component from a copy, under a fresh id (Paste Component As New).
// Null when `text` is not a copy of a component. Which nodes it goes on is
// theirs to say (PhSceneNode::acceptsComponent).
PH_API std::shared_ptr<PhNodeComponent> phPasteComponent(std::string_view text);
