#include "scene/graph/nodes/scene/PhSetPropertyNode.hpp"

#include "PhEngine.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <cstdint>

struct PhSetPropertyNode::Impl {
  std::string targetId;
  std::string property;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

namespace {
PhObject *resolveGraphLocalTarget(PhGraphNode &node,
                                  const std::string &targetId) {
  if (targetId.empty())
    return nullptr;
  if (auto *graph = node.getGraph())
    return graph->findObjectById(targetId);
  return nullptr;
}

std::optional<PhScenePropertyEdit>
makePropertyEdit(PhObject *target, std::string propertyName, PhVariant value) {
  if (!target)
    return std::nullopt;
  auto *type = target->getTypeInfo();
  if (!type)
    return std::nullopt;
  auto *prop = type->getProperty(propertyName);
  if (!prop || prop->isReadOnly())
    return std::nullopt;
  return PhScenePropertyEdit{PhRef<PhObject>(target), std::move(propertyName),
                             std::move(value)};
}
} // namespace

PhSetPropertyNode::PhSetPropertyNode() : _impl(std::make_unique<Impl>()) {
  setName("Set Property");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("value", "any");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSetPropertyNode::~PhSetPropertyNode() = default;

const std::string &PhSetPropertyNode::targetId() const {
  return _impl->targetId;
}
void PhSetPropertyNode::setTargetId(const std::string &id) {
  _impl->targetId = id;
  notifyPropertyChanged("targetId");
}
const std::string &PhSetPropertyNode::property() const {
  return _impl->property;
}
void PhSetPropertyNode::setProperty(const std::string &name) {
  _impl->property = name;
  notifyPropertyChanged("property");
}

void PhSetPropertyNode::process() {
  _impl->success = false;
  auto ins = getInputs();
  if (_impl->targetId.empty() || _impl->property.empty() || ins.size() < 2 ||
      !ins[1]->value().isValid()) {
    publishResult();
    return;
  }
  const PhVariant &value = ins[1]->value();

  if (auto *target = resolveGraphLocalTarget(*this, _impl->targetId)) {
    if (auto edit =
            makePropertyEdit(target, _impl->property, PhVariant(value))) {
      PhPropertyEditSession::applyDirect(edit->target.get(), edit->name,
                                         std::move(edit->value));
      _impl->success = true;
    }
    publishResult();
    return;
  }

  auto *sceneServer = PhEngine::getInstance().findSubsystem<PhSceneServer>();
  if (!sceneServer) {
    publishResult();
    return;
  }
  const std::string targetId = _impl->targetId;
  auto runtime = sceneServer->findRuntimeForObject(targetId);
  if (!runtime) {
    publishResult();
    return;
  }

  runtime->postPropertyEdit(
      0,
      [targetId, propertyName = _impl->property,
       value](PhScene &scene) mutable -> std::optional<PhScenePropertyEdit> {
        return makePropertyEdit(scene.findObjectById(targetId),
                                std::move(propertyName), std::move(value));
      },
      nullptr, /*enforceLock=*/false);
  _impl->success = true;
  publishResult();
}

void PhSetPropertyNode::publishResult() {
  if (!_impl->success)
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(_impl->success));
  if (outs.size() > 1 && _impl->donePulse > 0)
    outs[1]->setValue(_impl->donePulse);
  if (outs.size() > 2 && _impl->failedPulse > 0)
    outs[2]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhSetPropertyNode>("SetPropertyNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property(
          "targetId", [](const PhSetPropertyNode &n) { return n.targetId(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .meta(PhMeta::Ref, "object")
      .property(
          "property", [](const PhSetPropertyNode &n) { return n.property(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .meta(PhMeta::Ref, "property");
}
