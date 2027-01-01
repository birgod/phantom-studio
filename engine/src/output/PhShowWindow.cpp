#include "output/PhShowWindow.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "os/PhDisplay.hpp"
#include "output/PhOutputBindings.hpp"
#include "output/PhOutputServer.hpp"
#include "resource/output/PhWindowOutputResource.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace {

// What the scene made here is registered as. No asset's path.
constexpr const char *kSceneName = "Show Window";

// Of the screen, what the window takes at most: its frame and the system's
// bars need some too.
constexpr float kShareOfScreen = 0.8f;

bool isToLookAt(PhScene::SceneType type) {
  return type == PhScene::SceneType::Scene3D ||
         type == PhScene::SceneType::Scene2D ||
         type == PhScene::SceneType::SceneComposite;
}

// As PhOutputServer takes them, and whichever machine's they are.
bool hasOutput(const PhSceneObjectDirectory &directory) {
  return std::ranges::any_of(directory.objects, [](const auto &entry) {
    if (entry.typeName != "OutputLayerComponent" || !entry.active)
      return false;
    if (const auto on = entry.propertyValues.find("outputEnabled");
        on != entry.propertyValues.end() && !on->second.toBool())
      return false;
    return std::ranges::any_of(entry.resourceReferences,
                               [](const auto &reference) {
                                 return reference.propertyName == "target" &&
                                        !reference.resourceId.empty();
                               });
  });
}

struct Canvas {
  std::string sceneId;
  std::string canvasId;
  PhVector2f size;
};

std::optional<Canvas> firstCanvas(PhSceneServer &scenes,
                                  const std::vector<PhSceneInfo> &infos) {
  std::optional<Canvas> found;
  for (const PhSceneInfo &info : infos)
    if (const auto runtime =
            !found && info.type == PhScene::SceneType::SceneComposite
                ? scenes.findRuntimeForSceneId(info.id)
                : nullptr)
      runtime->runTaskSync([&](PhScene &scene) {
        if (const auto *composite = dynamic_cast<PhSceneComposite *>(&scene))
          if (const auto canvases = composite->canvases(); !canvases.empty())
            found = {info.id, canvases.front()->id(), canvases.front()->size()};
      });
  return found;
}

// The camera a 3D scene is seen through where it says so, or else the first
// that is one: a projector has a picture as well, and is none to look through.
std::optional<PhCameraFeedSource>
cameraToShow(PhSceneServer &scenes, const std::vector<PhSceneInfo> &infos) {
  const auto cameras = PhCameraFeed::availableCameras();
  for (const PhSceneInfo &info : infos) {
    std::string main;
    if (const auto runtime = info.type == PhScene::SceneType::Scene3D
                                 ? scenes.findRuntimeForSceneId(info.id)
                                 : nullptr)
      runtime->runTaskSync([&](PhScene &scene) {
        if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene))
          if (const auto *camera = scene3d->runtimeCamera())
            main = camera->id();
      });
    const PhSceneObjectDirectory directory = scenes.getObjectDirectory(info.id);
    const PhCameraFeedSource *found = nullptr;
    for (const PhCameraFeedSource &camera : cameras) {
      const auto *entry = camera.sceneId == info.id
                              ? directory.findObject(camera.cameraId)
                              : nullptr;
      if (!entry || (entry->typeName != "CameraComponent3d" &&
                     entry->typeName != "CameraComponent2d"))
        continue;
      if (camera.cameraId == main)
        return camera;
      if (!found && entry->active)
        found = &camera;
    }
    if (found)
      return *found;
  }
  return std::nullopt;
}

// The picture's shape, as large as it is where the screen has the room.
PhVector2i windowSizeFor(const PhVector2f &picture) {
  float scale = 1.0f;
  if (const PhDisplayInfo screen = PhDisplay::primary();
      screen.width > 0 && screen.height > 0)
    scale = std::min(
        {1.0f, static_cast<float>(screen.width) * kShareOfScreen / picture.x(),
         static_cast<float>(screen.height) * kShareOfScreen / picture.y()});
  const auto side = [&](float pixels) {
    return std::max(1, static_cast<int>(std::lround(pixels * scale)));
  };
  return {side(picture.x()), side(picture.y())};
}

} // namespace

struct PhShowWindow::Impl {
  std::shared_ptr<PhWindowOutputResource> device;
  uint64_t outputId = 0;
  bool ownsScene = false;

  ~Impl() {
    auto &engine = PhEngine::instance();
    // The window first: it would show the scene going.
    if (auto *outputs = engine.findSubsystem<PhOutputServer>();
        outputs && outputId != 0)
      outputs->removeOutput(outputId);
    if (auto *scenes = engine.findSubsystem<PhSceneServer>();
        scenes && ownsScene)
      scenes->unregisterScene(kSceneName);
  }

  // A canvas of its own with what `camera` sees on it, if there is one.
  Canvas makeCanvas(PhSceneServer &scenes,
                    const std::optional<PhCameraFeedSource> &camera) {
    PhVector2f size(1280.0f, 720.0f);
    if (camera && camera->width > 0 && camera->height > 0)
      size = {static_cast<float>(camera->width),
              static_cast<float>(camera->height)};

    auto scene = std::make_shared<PhSceneComposite>();
    scene->setName(kSceneName);
    auto *canvas =
        scene->rootLayer()->addChild(std::make_unique<PhLayer>("Window"));
    canvas->setSize(size);
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    if (camera) {
      // As many pictures as the scene makes.
      if (const auto runtime = scenes.findRuntimeForSceneId(camera->sceneId))
        runtime->runTaskSync([&](PhScene &shown) {
          scene->setFrameRate(shown.frameRate());
          scene->setCustomFrameRate(shown.customFrameRate());
        });
      auto *layer = canvas->addChild(std::make_unique<PhLayer>("Camera"));
      layer->setSize(size);
      auto source = std::make_shared<PhCameraSourceLayerComponent>();
      source->setSourceCamera(camera->cameraId);
      source->setShowBackground(true);
      layer->addComponent(std::move(source));
      layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    }
    const Canvas made{scene->id(), canvas->id(), size};
    ownsScene = scenes.registerScene(kSceneName, scene);
    scenes.loadScene(made.sceneId);
    // Threaded before it starts, as PhSceneServer::runSceneAsset has it; and
    // it plays, as only a scene that does takes a pointer on.
    if (const auto runtime = scenes.findRuntimeForSceneId(made.sceneId)) {
      if (scenes.threadsScenes())
        runtime->setThreaded(true);
      runtime->start();
    }
    return made;
  }
};

PhShowWindow::PhShowWindow(std::unique_ptr<Impl> impl)
    : _impl(std::move(impl)) {}

PhShowWindow::~PhShowWindow() = default;

std::unique_ptr<PhShowWindow> PhShowWindow::openWhereNoneIs() {
  auto &engine = PhEngine::instance();
  auto *scenes = engine.findSubsystem<PhSceneServer>();
  auto *outputs = engine.findSubsystem<PhOutputServer>();
  if (!scenes || !outputs)
    return nullptr;
  if (const auto *bindings = PhSettingsServer::section<PhOutputBindings>();
      bindings && !bindings->outputEnabled)
    return nullptr;
  const std::vector<PhSceneInfo> infos = scenes->sceneInfos();
  if (std::ranges::none_of(infos, isToLookAt, &PhSceneInfo::type) ||
      std::ranges::any_of(infos, [&](const PhSceneInfo &info) {
        return hasOutput(scenes->getObjectDirectory(info.id));
      }))
    return nullptr;

  auto impl = std::make_unique<Impl>();
  std::optional<Canvas> canvas = firstCanvas(*scenes, infos);
  if (!canvas) {
    const auto camera = cameraToShow(*scenes, infos);
    if (camera)
      PH_LOG_INFO("No scene has an output: a window shows '{}'", camera->label);
    else
      PH_LOG_WARN("No scene has an output, a canvas or a camera: the window "
                  "is empty");
    canvas = impl->makeCanvas(*scenes, camera);
  } else {
    PH_LOG_INFO("No canvas has an output: a window shows the first");
  }

  impl->device = std::make_shared<PhWindowOutputResource>();
  impl->device->setName(kSceneName);
  if (canvas->size.x() > 0.0f && canvas->size.y() > 0.0f)
    impl->device->setWindowSize(windowSizeFor(canvas->size));
  impl->outputId =
      outputs->addOutput(canvas->sceneId, canvas->canvasId, impl->device);
  if (impl->outputId == 0) {
    PH_LOG_WARN("The window to show it in did not open");
    return nullptr;
  }
  return std::unique_ptr<PhShowWindow>(new PhShowWindow(std::move(impl)));
}
