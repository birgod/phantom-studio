#include "scene/graph/nodes/scene/PhGetPropertyNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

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
  auto *type = target->getTypeInfo();
  if (!type)
    return std::nullopt;
  auto *prop = type->getProperty(propertyName);
  if (!prop)
    return std::nullopt;
  return prop->getValue(target);
}

std::optional<PhVariant> readMirroredProperty(const PhSceneRuntime &runtime,
                                              const std::string &targetId,
                                              const std::string &propertyName,
                                              const std::string &componentType) {
  auto directory = runtime.latestObjectDirectory();
  if (!directory)
    return std::nullopt;
  auto *entry = directory->findObject(targetId);
  if (!entry)
    return std::nullopt;
  // A node named for one of its components.
  if (!componentType.empty() && entry->typeName != componentType) {
    entry = nullptr;
    for (const auto &object : directory->objects)
      if (object.parentId == targetId && object.typeName == componentType) {
        entry = &object;
        break;
      }
    if (!entry)
      return std::nullopt;
  }
  auto it = entry->propertyValues.find(propertyName);
  if (it == entry->propertyValues.end())
    return std::nullopt;
  return it->second;
}

std::optional<PhVariant> readRuntimeProperty(PhSceneRuntime &runtime,
                                             const std::string &targetId,
                                             const std::string &propertyName,
                                             const std::string &componentType) {
  std::optional<PhVariant> result;
  runtime.runTaskSync([&](PhScene &scene) {
    PhObject *object = scene.findObjectById(targetId);
    if (auto *node = dynamic_cast<PhSceneNode *>(object);
        node && !componentType.empty()) {
      object = nullptr;
      for (auto *component : node->nodeComponents())
        if (auto *type = component->getTypeInfo();
            type && type->getName() == componentType) {
          object = component;
          break;
        }
    }
    result = readObjectProperty(object, propertyName);
  });
  return result;
}
} // namespace

std::optional<PhVariant> phReadSceneProperty(PhGraphNode &node,
                                             const std::string &targetId,
                                             const std::string &propertyName,
                                             const std::string &componentType) {
  if (targetId.empty())
    return std::nullopt;
  if (auto *graph = node.getGraph())
    if (auto *object = graph->findObjectById(targetId))
      return readObjectProperty(object, propertyName);
  auto *sceneServer = PhEngine::getInstance().findSubsystem<PhSceneServer>();
  if (!sceneServer)
    return std::nullopt;
  auto runtime = sceneServer->findRuntimeForObject(targetId);
  if (!runtime)
    return std::nullopt;
  if (runtime->isThreaded())
    return readMirroredProperty(*runtime, targetId, propertyName,
                                componentType);
  return readRuntimeProperty(*runtime, targetId, propertyName, componentType);
}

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
  auto value = phReadSceneProperty(*this, _impl->targetId, _impl->property);
  if (value)
    outs.front()->setValue(std::move(*value));
}

PH_REGISTRATION {
  PhType<PhGetPropertyNode>("GetPropertyNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property(
          "targetId", [](const PhGetPropertyNode &n) { return n.targetId(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .meta(PhMeta::Ref, "object")
      .property(
          "property", [](const PhGetPropertyNode &n) { return n.property(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .meta(PhMeta::Ref, "property");
}
