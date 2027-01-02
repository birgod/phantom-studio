#include "scene/PhScenePins.hpp"

#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string_view>

namespace {

constexpr const char *kCanvas = "CanvasLayerComponent";
constexpr std::string_view kCameras[] = {"CameraComponent3d",
                                         "CameraComponent2d"};
// What gives a picture as a camera does (PhScene::feedCameras), and is not
// looked through.
constexpr std::string_view kOthers[] = {"UvCameraComponent3d",
                                        "ProjectorComponent3d"};
constexpr const char *kInputs[] = {"SceneInputLayerComponent",
                                   "SceneInputComponent3d"};

// As a file has them: the nodes in turn, each with its components.
void collect(const PhArchive &node, std::vector<PhScenePin> &canvases,
             std::vector<PhScenePin> &cameras,
             std::vector<PhScenePin> &inputs) {
  const std::string id = node.value("id", "");
  const std::string name = node.value("name", "");
  if (const PhArchive *components = node.find("components");
      components && components->isArray())
    for (const PhArchive &component : components->elements()) {
      const std::string type = component.value("__type", "");
      const auto add = [&](PhScenePinKind kind, const std::string &objectId,
                           std::vector<PhScenePin> &to) {
        to.push_back({.kind = kind,
                      .objectId = objectId,
                      .nodeId = id,
                      .name = name,
                      .label = name});
      };
      if (type == kCanvas)
        add(PhScenePinKind::Canvas, id, canvases);
      else if (std::ranges::find(kCameras, type) != std::end(kCameras))
        add(PhScenePinKind::Camera, component.value("id", ""), cameras);
      else if (std::ranges::find(kOthers, type) != std::end(kOthers)) {
        add(PhScenePinKind::Camera, component.value("id", ""), cameras);
        cameras.back().isSeenThrough = false;
      } else if (std::ranges::find(kInputs, type) != std::end(kInputs))
        add(PhScenePinKind::Input, component.value("id", ""), inputs);
    }
  if (const PhArchive *children = node.find("children");
      children && children->isArray())
    for (const PhArchive &child : children->elements())
      collect(child, canvases, cameras, inputs);
}

} // namespace

std::vector<PhScenePin> phPinsOfScene(const std::string &sceneId) {
  std::vector<PhScenePin> found;
  const auto scenes = PhSceneBoard::scenes();
  const auto scene =
      std::ranges::find(scenes, sceneId, &PhSceneBoard::SceneEntry::id);
  if (scene == scenes.end() || !scene->directory)
    return found;
  const auto labelOf = [&](const std::string &name) {
    return scene->name.empty() ? name : scene->name + " / " + name;
  };
  for (const auto *canvas : scene->directory->objectsOf(kCanvas))
    if (const auto *node = scene->directory->findObject(canvas->parentId))
      found.push_back({.kind = PhScenePinKind::Canvas,
                       .objectId = node->id,
                       .nodeId = node->id,
                       .name = node->name,
                       .label = labelOf(node->name)});

  std::vector<PhScenePin> cameras;
  for (const PhCameraFeedSource &camera : PhCameraFeed::availableCameras()) {
    if (camera.sceneId != sceneId)
      continue;
    const auto *entry = scene->directory->findObject(camera.cameraId);
    const auto *node = scene->directory->findObject(camera.nodeId);
    cameras.insert(
        camera.isMain ? cameras.begin() : cameras.end(),
        {.kind = PhScenePinKind::Camera,
         .objectId = camera.cameraId,
         .nodeId = camera.nodeId,
         .name = node ? node->name : camera.label,
         .label = camera.label,
         .isSeenThrough =
             camera.isMain || (entry && entry->active &&
                               std::ranges::find(kCameras, entry->typeName) !=
                                   std::end(kCameras))});
  }
  std::ranges::move(cameras, std::back_inserter(found));

  for (const char *type : kInputs)
    for (const auto *input : scene->directory->objectsOf(type))
      if (const auto *node = scene->directory->findObject(input->parentId))
        found.push_back({.kind = PhScenePinKind::Input,
                         .objectId = input->id,
                         .nodeId = node->id,
                         .name = node->name,
                         .label = labelOf(node->name)});
  return found;
}

bool phPinsInFile(const std::string &file, std::vector<PhScenePin> &pins) {
  const std::optional<PhArchive> document =
      PhArchiveFile::read(file, PhSceneNodeArchive::fileFormat(file));
  if (!document)
    return false;
  std::vector<PhScenePin> canvases;
  std::vector<PhScenePin> cameras;
  std::vector<PhScenePin> inputs;
  // A graph's "nodes" are of another kind, and have no components.
  if (const PhArchive *nodes = document->find("nodes");
      nodes && nodes->isArray())
    for (const PhArchive &node : nodes->elements())
      collect(node, canvases, cameras, inputs);
  pins = std::move(canvases);
  std::ranges::move(cameras, std::back_inserter(pins));
  std::ranges::move(inputs, std::back_inserter(pins));
  return true;
}