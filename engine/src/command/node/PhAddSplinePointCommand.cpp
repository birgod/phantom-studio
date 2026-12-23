#include "command/node/PhAddSplinePointCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/PhSceneEdits.hpp"

#include <algorithm>
#include <utility>
#include <vector>

PhAddSplinePointCommand::PhAddSplinePointCommand(PhObject *component)
    : _component(dynamic_cast<PhComponent3d *>(component)) {}

PhAddSplinePointCommand::~PhAddSplinePointCommand() = default;

PhNode3d *PhAddSplinePointCommand::splineNode() const {
  const PhComponent3d *component = _component.get();
  PhNode3d *node = component ? component->node() : nullptr;
  if (node && dynamic_cast<const PhSplinePointComponent3d *>(component))
    node = node->parent();
  return node && node->getComponent<PhSplineComponent3d>() ? node : nullptr;
}

std::string PhAddSplinePointCommand::whyNot() const {
  return _nodeRef.get() || splineNode()
             ? std::string()
             : "It is not right under a node with a Spline.";
}

void PhAddSplinePointCommand::execute() {
  if (!_node && !_nodeRef.get()) {
    PhNode3d *parent = splineNode();
    if (!parent)
      return;
    const auto *spline = parent->getComponent<PhSplineComponent3d>();
    const std::vector<PhNode3d *> points = spline->points();
    // After which one.
    size_t after = points.empty() ? 0 : points.size() - 1;
    if (const auto asked = std::ranges::find(points, _component->node());
        asked != points.end())
      after = static_cast<size_t>(asked - points.begin());

    _node = std::make_unique<PhNode3d>(phUniqueChildName(parent, "Point"));
    _nodeRef = PhRef<PhNode3d>(_node.get());
    _parent = PhRef<PhNode3d>(parent);
    _index = parent->childCount();
    if (!points.empty()) {
      const PhTransformf &last = points[after]->transform();
      const PhNode3d *next = after + 1 < points.size() ? points[after + 1]
                             : spline->isClosed() && points.size() > 1
                                 ? points.front()
                                 : nullptr;
      const PhVector3f at = last.position();
      _node->transform().setPosition(
          next        ? (at + next->transform().position()) * 0.5f
          : after > 0 ? at * 2.0f - points[after - 1]->transform().position()
                      : at + PhVector3f(0.0f, 0.0f, 1.0f));
      _node->transform().setRotation(last.rotation());
      _node->transform().setScale(last.scale());
      const auto children = parent->children();
      _index = static_cast<size_t>(
                   std::ranges::find(children, points[after]) -
                   children.begin()) +
               1;
    }
    _node->addComponent(std::make_shared<PhSplinePointComponent3d>());
  }
  if (PhNode3d *parent = _parent.get(); parent && _node)
    parent->insertChild(std::move(_node), _index);
}

void PhAddSplinePointCommand::undo() {
  if (PhNode3d *node = _nodeRef.get(); node && node->parent())
    _node = node->parent()->takeChild(node);
}

PH_REGISTRATION {
  PhType<PhAddSplinePointCommand>("AddSplinePointCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Node")
      .base<PhCommand>()
      .typeMeta(PhMeta::Label, "Add Spline Point")
      .constructor<PhObject *>()
      .params({"component"});
}
