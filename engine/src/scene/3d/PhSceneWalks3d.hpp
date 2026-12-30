#pragma once

#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhTreeRoster.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// Ways through a scene's tree for what is done to all of it at every step or
// every drawing: a model may be thousands of nodes, of which few are what is
// looked for.

namespace PhSceneWalks3d {

template <typename Visit>
void eachShownUnder(PhNode3d &node, uint32_t layersAbove, const Visit &visit) {
  const uint32_t own = node.layer();
  const uint32_t layers = own ? own : layersAbove;
  if (!visit(node, layers))
    return;
  // One it takes out of the tree is not asked about again.
  for (size_t i = 0; i < node.childCount(); ++i)
    if (PhNode3d *child = node.getChild(i); child->isShown())
      eachShownUnder(*child, layers, visit);
}

// `visit(node, layers)` for `root` and what is under it, a node before those
// under it, as far as they are active in the hierarchy; false for none of those
// under it. `layers` are the node's shownLayers().
template <typename Visit> void eachShown(PhNode3d *root, const Visit &visit) {
  if (root && root->isActiveInHierarchy())
    eachShownUnder(*root, root->shownLayers(), visit);
}

// Its enabled components, in order.
template <typename Visit>
void eachEnabledOn(const PhNode3d &node, const Visit &visit) {
  for (size_t i = 0; i < node.componentCount(); ++i)
    if (auto *component = node.getComponentAt(i); component->isEnabled())
      visit(*component);
}

// Whether it takes part: enabled, on an active node, and, unless `editor`, not
// one that only the editor has.
inline bool isIn(const PhComponent3d &component, bool editor) {
  const PhNode3d *on = component.node();
  if (!component.isEnabled() || !on || !on->isActiveInHierarchy())
    return false;
  if (editor)
    return true;
  if (component.hasFlag(PhComponentFlag::EditorOnly))
    return false;
  for (; on; on = on->parent())
    if (on->hasFlag(PhNodeFlag::EditorOnly))
      return false;
  return true;
}

// The components of a kind in a scene, in document order, whether they take
// part or not (isIn).
class Roster {
public:
  template <typename T>
  std::shared_ptr<const std::vector<T *>> all(const PhScene3d &scene) const {
    return _all.of<T, T>(scene);
  }
  // Those that are any of these kinds.
  template <typename... Ts>
  std::shared_ptr<const std::vector<PhComponent3d *>>
  anyOf(const PhScene3d &scene) const {
    return _all.of<PhComponent3d, Ts...>(scene);
  }

private:
  PhTreeRoster _all;
};

} // namespace PhSceneWalks3d
