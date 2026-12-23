#include "scene/graph/nodes/scene/PhControlNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhControlBoard.hpp"

struct PhControlNode::Impl {
  std::string targetId;
  std::weak_ptr<const PhControlState> heard;
  PhControlState::Reading last;
};

PhControlNode::PhControlNode() : _impl(std::make_unique<Impl>()) {
  setName("Control");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "any");
  addOutput("held", "bool");
  addExecOutput("changed");
  addExecOutput("pressed");
  addExecOutput("released");
}

PhControlNode::~PhControlNode() = default;

const std::string &PhControlNode::targetId() const { return _impl->targetId; }
void PhControlNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  _impl->targetId = id;
  _impl->heard.reset();
  notifyPropertyChanged("targetId");
}

void PhControlNode::onStart() {
  PhGraphNode::onStart();
  _impl->heard.reset();
}

void PhControlNode::process() {
  const auto control = PhControlBoard::find(_impl->targetId);
  if (!control)
    return;
  const PhControlState::Reading now = control->reading();
  // What was done with it before is not news.
  const bool isNew = _impl->heard.lock() != control;
  const PhControlState::Reading before = isNew ? now : _impl->last;
  _impl->heard = control;
  _impl->last = now;
  findOutput("value")->setValue(now.value);
  findOutput("held")->setValue(PhVariant(now.held));
  if (now.presses != before.presses)
    trigger("pressed");
  if (now.changes != before.changes)
    trigger("changed");
  if (now.releases != before.releases)
    trigger("released");
}

PH_REGISTRATION {
  PhType<PhControlNode>("ControlNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "A button, a slider or another control on a panel: where it "
                "is, and a pulse when it moves, is pressed and let go.")
      .property("targetId", &PhControlNode::targetId,
                &PhControlNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description, "The layer the control is on.");
}
