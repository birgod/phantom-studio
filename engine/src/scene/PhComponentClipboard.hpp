#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class PhSceneObject;
class PhLayerComponent;
class PhComponent3d;

// One component as a clipboard carries it (Copy Component): its saved values
// and which kind of node it came from. A copy is TOML, like a copy of nodes,
// and never mistaken for one -- each names its own kind.
struct PH_API PhCopiedComponent {
  std::string kind;     // PhSceneObjectKind::Component3d / LayerComponent
  std::string typeName; // the reflected type, as `__type` names it
  PhArchive values;
};

// Empty when there is nothing to copy (an editor-only component, an object
// that is not a 2D or 3D component).
PH_API std::string phCopyComponent(const PhSceneObject &component);
PH_API std::optional<PhCopiedComponent>
phReadCopiedComponent(std::string_view text);

// A new component from a copy, under a fresh id (Paste Component As New).
// Null when `text` is not a copy of that kind.
PH_API std::shared_ptr<PhComponent3d> phPasteComponent3d(std::string_view text);
PH_API std::shared_ptr<PhLayerComponent>
phPasteLayerComponent(std::string_view text);
