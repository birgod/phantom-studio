#include "PhSetPropertyNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhObject.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

struct PhSetPropertyNode::Impl {
  std::string targetId;
  std::string property;
};

namespace {
PhObject *findSceneObjectById(PhScene &scene, const std::string &id) {
  if (id.empty())
    return nullptr;
  for (auto *object : scene.collectObjects())
    if (object && object->getId() == id)
      return object;
  return nullptr;
}

PhObject *resolveGraphLocalTarget(PhGraphNode &node,
                                  const std::string &targetId) {
  if (targetId.empty())
    return nullptr;
  if (auto *graph = node.getGraph()) {
    for (auto *object : graph->collectObjects())
      if (object && object->getId() == targetId)
        return object;
  }
  return nullptr;
}

std::optional<PhScenePropertyEdit>
makePropertyEdit(PhObject *target, std::string propertyName, PhVariant value) {
  if (!target)
    return std::nullopt;
  auto *type = PhTypeRegistry::getType(&typeid(*target));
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
  addInput("value", "any");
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
  if (_impl->targetId.empty() || _impl->property.empty())
    return;
  auto ins = getInputs();
  if (ins.empty())
    return;
  const PhVariant &value = ins.front()->value();
  if (!value.isValid())
    return;

  if (auto *target = resolveGraphLocalTarget(*this, _impl->targetId)) {
    if (auto edit = makePropertyEdit(target, _impl->property, PhVariant(value)))
      PhPropertyEditSession::applyDirect(edit->target.get(), edit->name,
                                         std::move(edit->value));
    return;
  }

  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!sceneServer)
    return;
  const std::string targetId = _impl->targetId;
  auto lookup = sceneServer->findObject(targetId);
  if (!lookup)
    return;

  if (lookup.runtime) {
    lookup.runtime->postPropertyEdit(
        0,
        [targetId, propertyName = _impl->property,
         value](PhScene &scene) mutable -> std::optional<PhScenePropertyEdit> {
          return makePropertyEdit(findSceneObjectById(scene, targetId),
                                  std::move(propertyName), std::move(value));
        },
        nullptr);
    return;
  }

  if (auto edit =
          makePropertyEdit(lookup.object, _impl->property, PhVariant(value)))
    PhPropertyEditSession::applyDirect(edit->target.get(), edit->name,
                                       std::move(edit->value));
}

PH_REGISTRATION {
  PhType<PhSetPropertyNode>("PhSetPropertyNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .property(
          "targetId", [](const PhSetPropertyNode &n) { return n.targetId(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .property_meta("ref", "object")
      .property(
          "property", [](const PhSetPropertyNode &n) { return n.property(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .property_meta("ref", "property");
}
