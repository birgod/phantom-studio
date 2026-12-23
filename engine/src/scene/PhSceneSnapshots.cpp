#include "scene/PhSceneSnapshots.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhObject.hpp"
#include "graph/PhGraph.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/control/PhSnapshotsResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <map>
#include <memory>
#include <utility>

namespace {

PhSceneServer *server() {
  return PhEngine::instance().findSubsystem<PhSceneServer>();
}

std::optional<PhVariant> valueIn(const PhSceneObjectDirectoryEntry &object,
                                 const std::string &property) {
  PhTypeInfo *type = PhTypeRegistry::findType(object.typeName);
  const PhPropertyInfo *info = type ? type->findProperty(property) : nullptr;
  if (info && info->isReadOnly())
    return std::nullopt;
  if (info && info->refType()) {
    for (const PhSceneResourceReference &each : object.resourceReferences)
      if (each.propertyName == property && each.elementIndex < 0)
        return PhVariant(each.resourceId);
    return std::nullopt;
  }
  const auto found = object.propertyValues.find(property);
  if (found == object.propertyValues.end())
    return std::nullopt;
  if (info && info->enumInfo() && found->second.isNumeric())
    return PhVariant(info->enumInfo()->toString(found->second.toInteger()));
  return phKeptValue(found->second);
}

class SceneSnapshots : public PhSnapshotScenes {
public:
  std::optional<PhVariant> value(const std::string &objectId,
                                 const std::string &property,
                                 const PhGraph *graph) override {
    if (graph)
      if (const PhObject *object = graph->findObjectById(objectId))
        return valueIn(describeSceneObject(*object), property);
    const auto runtime =
        server() ? server()->findRuntimeForObject(objectId) : nullptr;
    if (!runtime)
      return std::nullopt;
    if (runtime->isThreaded()) {
      const auto directory = runtime->latestObjectDirectory();
      const auto *entry = directory ? directory->findObject(objectId) : nullptr;
      return entry ? valueIn(*entry, property) : std::nullopt;
    }
    std::optional<PhVariant> found;
    runtime->runTaskSync(
        [&](PhScene &scene) {
          if (const PhObject *object = scene.findObjectById(objectId))
            found = valueIn(describeSceneObject(*object), property);
        },
        PhSceneRuntime::Publish::WithNextStep);
    return found;
  }

  void edit(std::vector<Edit> edits, const std::string &undoLabel) override {
    if (!server())
      return;
    std::map<std::shared_ptr<PhSceneRuntime>, std::vector<Edit>> byScene;
    for (Edit &edit : edits)
      if (const auto runtime = server()->findRuntimeForObject(edit.objectId))
        byScene[runtime].push_back(std::move(edit));
    auto *undo = undoLabel.empty()
                     ? nullptr
                     : PhEngine::instance().findSubsystem<PhCommandServer>();
    for (auto &[runtime, own] : byScene)
      runtime->postPropertyEdits(
          0,
          [own = std::move(own)](PhScene &scene) {
            std::vector<PhScenePropertyEdit> made;
            for (const Edit &edit : own)
              if (PhObject *object = scene.findObjectById(edit.objectId))
                if (auto value = edit.value(*object))
                  made.push_back({PhRef<PhObject>(object), edit.property,
                                  std::move(*value)});
            return made;
          },
          undo, /*enforceLock=*/undo != nullptr, undoLabel);
  }
};

} // namespace

PhSnapshotScenes &phSceneSnapshots() {
  static SceneSnapshots scenes;
  return scenes;
}
