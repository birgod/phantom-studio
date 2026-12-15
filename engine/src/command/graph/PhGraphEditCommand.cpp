#include "command/graph/PhGraphEditCommand.hpp"

#include "scene/graph/PhGroupNode.hpp"

#include <utility>

std::string phWhyNotEditGroup(const PhGroupNode *group) {
  for (; group; group = group->getParent())
    if (!group->ownsContents())
      return "\"" + group->getName() +
             "\" is another graph: open that graph to change it, or unpack it "
             "to a group";
  return {};
}

PhGraphEditCommand::PhGraphEditCommand(PhGraphScene *scene, std::string groupId)
    : _scene(scene), _groupId(std::move(groupId)) {}

std::string PhGraphEditCommand::whyNot() const {
  auto *scene = _scene.get();
  if (!scene)
    return "no such graph";
  if (_groupId.empty())
    return {};
  const auto *group =
      dynamic_cast<const PhGroupNode *>(scene->findNodeRecursive(_groupId));
  return group ? phWhyNotEditGroup(group) : "no such group";
}
