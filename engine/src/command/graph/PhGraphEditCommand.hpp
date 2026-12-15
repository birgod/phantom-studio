#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <string>

// Why what is in `group` cannot be changed there: it is in a node that is
// another graph, whose contents are that graph's. Empty when it can.
PH_API std::string phWhyNotEditGroup(const PhGroupNode *group);

// A step that changes what is in a graph, or in one of its groups.
class PH_API PhGraphEditCommand : public PhCommand {
protected:
  PhRef<PhGraphScene> _scene;
  std::string _groupId; // empty = graph root

  PhGraphEditCommand(PhGraphScene *scene, std::string groupId);

public:
  std::string whyNot() const override;
};
