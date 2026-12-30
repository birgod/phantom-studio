#pragma once

#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

#include <string>
#include <utility>
#include <vector>

class PhArchive;
struct PhArchiveRefResolver;

// What a component is that makes nodes under its own from something outside the
// scene -- a model's file -- and makes them again when that changes. Not they
// are saved with the scene (PhNodeFlag::OfModel), but what a person has made
// otherwise of them, and put on them.
//
// On the thread of the scene.
class PhPartHolder {
public:
  virtual ~PhPartHolder() = default;

  // The one on the node; null for none.
  static PhPartHolder *of(const PhSceneNode &node) {
    for (PhComponent *component : node.nodeComponents())
      if (auto *holder = dynamic_cast<PhPartHolder *>(component))
        return holder;
    return nullptr;
  }

  // Before a value of `object` is set as an edit: where a holder made it, that
  // one has to know it from what it made.
  static void expectEdit(const PhObject &object) {
    const auto *node = dynamic_cast<const PhSceneNode *>(&object);
    if (const auto *component = dynamic_cast<const PhComponent *>(&object);
        component && component->hasFlag(PhComponentFlag::OfModel))
      node = component->ownerNode();
    else if (!node || !node->hasFlag(PhNodeFlag::OfModel))
      return;
    while (node && node->hasFlag(PhNodeFlag::OfModel))
      node = node->parentNode();
    if (PhPartHolder *holder = node ? of(*node) : nullptr)
      holder->expectEdits();
  }

  // From here on what is another of a part is a person's.
  virtual void expectEdits() = 0;
  // Whether it made `child`, a child of its node.
  virtual bool madeNode(const PhSceneNode &child) const = 0;
  // Makes them where they are not there, or not as they should be now.
  virtual void preparePart() = 0;
  // Before the component is taken off, for them to stay, the scene's own from
  // here on; and back, once it is on again.
  virtual void letPartGo() = 0;
  virtual void takePartBack() = 0;
  // Shows them to a person or not, as the node they are under is.
  virtual void markParts() = 0;

  // What a person has made of them and put on them; null for nothing. And that
  // again, in place of what there is of it now: things of the same id stay the
  // things they are.
  virtual PhArchive saveParts(const PhArchiveRefResolver &refs) const = 0;
  virtual void loadParts(const PhArchive *parts,
                         const PhArchiveRefResolver &refs) = 0;
  // Whether saveParts() has `child`, a child of its node, which is there for
  // want of the part it was put on.
  virtual bool savesNode(const PhSceneNode &child) const = 0;
  // The id of each thing it made, by the place that id is derived from
  // (PhIdRemap::derived of the component's own).
  virtual std::vector<std::pair<std::string, std::string>>
  madePlaces() const = 0;
};
