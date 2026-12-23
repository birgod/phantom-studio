#include "scene/graph/nodes/scene/PhTouchNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhPointerBoard.hpp"

struct PhTouchNode::Impl {
  std::string targetId;
  // While the graph runs.
  std::shared_ptr<const PhPointerWatch> watch;
  PhPointerWatch::Reading last;
};

PhTouchNode::PhTouchNode() : _impl(std::make_unique<Impl>()) {
  setName("Touch");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("over", "bool");
  addOutput("held", "bool");
  addOutput("position", "vec3");
  addOutput("normal", "vec3");
  addOutput("uv", "vec2");
  addOutput("drag", "vec3");
  addOutput("scroll", "number");
  addOutput("copy", "number");
  addOutput("part", "string");
  addExecOutput("entered");
  addExecOutput("left");
  addExecOutput("pressed");
  addExecOutput("released");
}

PhTouchNode::~PhTouchNode() = default;

const std::string &PhTouchNode::targetId() const { return _impl->targetId; }
void PhTouchNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  _impl->targetId = id;
  _impl->watch.reset();
  notifyPropertyChanged("targetId");
}

void PhTouchNode::onStart() {
  PhGraphNode::onStart();
  _impl->watch.reset();
}

void PhTouchNode::onStop() {
  _impl->watch.reset();
  PhGraphNode::onStop();
}

void PhTouchNode::process() {
  const bool isNew = !_impl->watch;
  if (isNew)
    _impl->watch = PhPointerBoard::watch(_impl->targetId);
  const PhPointerWatch::Reading now =
      _impl->watch ? _impl->watch->reading() : PhPointerWatch::Reading{};
  // What was done before this looked is not news.
  const PhPointerWatch::Reading before = isNew ? now : _impl->last;
  _impl->last = now;
  findOutput("over")->setValue(PhVariant(now.over));
  findOutput("held")->setValue(PhVariant(now.held));
  findOutput("position")->setValue(std::make_shared<PhVector3f>(now.position));
  findOutput("normal")->setValue(std::make_shared<PhVector3f>(now.normal));
  findOutput("uv")->setValue(std::make_shared<PhVector2f>(now.uv));
  findOutput("drag")->setValue(std::make_shared<PhVector3f>(now.drag));
  findOutput("scroll")->setValue(PhVariant(now.scrolled - before.scrolled));
  findOutput("copy")->setValue(PhVariant(static_cast<double>(now.copy)));
  findOutput("part")->setValue(PhVariant(now.part));
  if (now.entries != before.entries)
    trigger("entered");
  if (now.presses != before.presses)
    trigger("pressed");
  if (now.releases != before.releases)
    trigger("released");
  if (now.exits != before.exits)
    trigger("left");
}

PH_REGISTRATION {
  PhType<PhTouchNode>("TouchNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(
          PhMeta::Description,
          "The mouse and the fingers on a node of a 3D or a 2D scene, or on "
          "a control or a drawing of a composite: "
          "whether one is over it or holds it and where, how far it has "
          "dragged, and a pulse when it comes, presses, lets go and "
          "leaves.")
      .property("targetId", &PhTouchNode::targetId, &PhTouchNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The node: a touch on anything below it is one on it.");
}
