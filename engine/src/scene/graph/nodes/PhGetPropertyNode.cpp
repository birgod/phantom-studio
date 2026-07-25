#include "PhGetPropertyNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <optional>

struct PhGetPropertyNode::Impl {
  std::string targetId;
  std::string property;
};

namespace {
std::optional<PhVariant> readObjectProperty(PhObject *target,
                                            const std::string &propertyName) {
  if (!target)
    return std::nullopt;
  auto *type = PhTypeRegistry::getType(&typeid(*target));
  if (!type)
    return std::nullopt;
  auto *prop = type->getProperty(propertyName);
  if (!prop)
    return std::nullopt;
  return prop->getValue(target);
}

std::optional<PhVariant> readMirroredProperty(const PhSceneRuntime &runtime,
                                              const std::string &targetId,
                                              const std::string &propertyName) {
  auto directory = runtime.latestObjectDirectory();
  if (!directory)
    return std::nullopt;
  auto *entry = directory->findObject(targetId);
  if (!entry)
    return std::nullopt;
  auto it = entry->propertyValues.find(propertyName);
  if (it == entry->propertyValues.end())
    return std::nullopt;
  return it->second;
}

std::optional<PhVariant> readRuntimeProperty(PhSceneRuntime &runtime,
                                             const std::string &targetId,
                                             const std::string &propertyName) {
  std::optional<PhVariant> result;
  runtime.runTaskSync([&](PhScene &scene) {
    result = readObjectProperty(scene.findObjectById(targetId), propertyName);
  });
  return result;
}

std::optional<PhVariant> resolveGraphProperty(PhGraphNode &node,
                                              const std::string &targetId,
                                              const std::string &propertyName) {
  if (targetId.empty())
    return std::nullopt;
  if (auto *graph = node.getGraph())
    if (auto *object = graph->findObjectById(targetId))
      return readObjectProperty(object, propertyName);
  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!sceneServer)
    return std::nullopt;
  auto runtime = sceneServer->findRuntimeForObject(targetId);
  if (!runtime)
    return std::nullopt;
  if (runtime->isThreaded())
    return readMirroredProperty(*runtime, targetId, propertyName);
  return readRuntimeProperty(*runtime, targetId, propertyName);
}
} // namespace

PhGetPropertyNode::PhGetPropertyNode() : _impl(std::make_unique<Impl>()) {
  setName("Get Property");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "any");
}

PhGetPropertyNode::~PhGetPropertyNode() = default;

const std::string &PhGetPropertyNode::targetId() const {
  return _impl->targetId;
}
void PhGetPropertyNode::setTargetId(const std::string &id) {
  _impl->targetId = id;
  notifyPropertyChanged("targetId");
}
const std::string &PhGetPropertyNode::property() const {
  return _impl->property;
}
void PhGetPropertyNode::setProperty(const std::string &name) {
  _impl->property = name;
  notifyPropertyChanged("property");
}

void PhGetPropertyNode::process() {
  auto outs = getOutputs();
  if (outs.empty() || _impl->targetId.empty() || _impl->property.empty())
    return;
  auto value = resolveGraphProperty(*this, _impl->targetId, _impl->property);
  if (value)
    outs.front()->setValue(std::move(*value));
}

PH_REGISTRATION {
  PhType<PhGetPropertyNode>("PhGetPropertyNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property(
          "targetId", [](const PhGetPropertyNode &n) { return n.targetId(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .property_meta(PhMeta::Ref, "object")
      .property(
          "property", [](const PhGetPropertyNode &n) { return n.property(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .property_meta(PhMeta::Ref, "property");
}
