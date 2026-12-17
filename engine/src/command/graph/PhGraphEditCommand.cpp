#include "command/graph/PhGraphEditCommand.hpp"

#include "graph/PhContainerNode.hpp"

#include <utility>

std::string phWhyNotEditGroup(const PhContainerNode *group) {
  for (; group; group = group->getParent())
    if (!group->ownsContents())
      return "\"" + group->getName() +
             "\" is another graph: open that graph to change it, or unpack it "
             "to a group";
  return {};
}

PhGraphEditCommand::PhGraphEditCommand(PhGraph *scene, std::string groupId)
    : _scene(scene), _groupId(std::move(groupId)) {}

std::string PhGraphEditCommand::whyNot() const {
  auto *scene = _scene.get();
  if (!scene)
    return "no such graph";
  if (_groupId.empty())
    return {};
  const auto *group =
      dynamic_cast<const PhContainerNode *>(scene->findNodeRecursive(_groupId));
  return group ? phWhyNotEditGroup(group) : "no such group";
}
