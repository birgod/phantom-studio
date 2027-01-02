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
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneProgram.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhProgramLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

// What the window is called, and the scenes made here are registered as, with a
// number. No asset's path.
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
  // One picture in the window.
  struct Shown {
    // The id of the canvas, or of the camera; of a flow, what it has on.
    std::string what;
    bool isProgram = false;
    uint64_t outputId = 0;
    std::string ownScene; // the name of the one made for it, if one was
  };

  std::shared_ptr<PhWindowOutputResource> device;
  Shown shown;
  int made = 0;
  PhSignal<PhSceneAirEvent>::ConnectionId airChanged = 0;

  ~Impl() {
    if (auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>())
      director->airChanged().disconnect(airChanged);
    drop(shown);
  }

  static void drop(const Shown &old) {
    auto &engine = PhEngine::instance();
    // The window first: it would show the scene going.
    if (auto *outputs = engine.findSubsystem<PhOutputServer>();
        outputs && old.outputId != 0)
      outputs->removeOutput(old.outputId);
    if (auto *scenes = engine.findSubsystem<PhSceneServer>();
        scenes && !old.ownScene.empty())
      scenes->unregisterScene(old.ownScene);
  }

  void show();
  void showProgram(PhSceneServer &scenes);
  void openOn(const Canvas &canvas, Shown next);

  // A canvas in a scene made for it, `own` being its name: with what a flow has
  // on, or what `camera` sees, if there is one. `picture` is what it is to be
  // like, in its size and in how often it is another.
  Canvas makeCanvas(PhSceneServer &scenes, const PhScenePicture &picture,
                    bool isProgram, std::string &own) {
    PhVector2f size(1280.0f, 720.0f);
    const auto camera = PhCameraFeed::findCamera(picture.cameraId);
    if (camera && camera->width > 0 && camera->height > 0)
      size = {static_cast<float>(camera->width),
              static_cast<float>(camera->height)};

    auto scene = std::make_shared<PhSceneComposite>();
    scene->setName(kSceneName);
    if (const auto runtime =
            picture.isEmpty() ? nullptr
                              : scenes.findRuntimeForSceneId(picture.sceneId))
      runtime->runTaskSync([&](PhScene &shown) {
        scene->setFrameRate(shown.frameRate());
        scene->setCustomFrameRate(shown.customFrameRate());
        if (const auto *composite = dynamic_cast<PhSceneComposite *>(&shown)) {
          scene->setColorMode(shown.colorMode());
          for (const PhLayer *canvas : composite->canvases())
            if (canvas->id() == picture.canvasId)
              size = canvas->size();
        }
      });
    auto *canvas =
        scene->rootLayer()->addChild(std::make_unique<PhLayer>("Window"));
    canvas->setSize(size);
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    if (isProgram) {
      auto *layer = canvas->addChild(std::make_unique<PhLayer>("Program"));
      layer->setSize(size);
      layer->addComponent(std::make_shared<PhProgramLayerComponent>());
      layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    } else if (camera) {
      auto *layer = canvas->addChild(std::make_unique<PhLayer>("Camera"));
      layer->setSize(size);
      auto source = std::make_shared<PhCameraSourceLayerComponent>();
      source->setSourceCamera(camera->cameraId);
      source->setShowBackground(true);
      layer->addComponent(std::move(source));
      layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    }
    const Canvas its{scene->id(), canvas->id(), size};
    if (const std::string name = std::format("{} {}", kSceneName, ++made);
        scenes.registerScene(name, scene))
      own = name;
    scenes.loadScene(its.sceneId);
    // Threaded before it starts, as PhSceneServer::runSceneAsset has it; and
    // it plays, as only a scene that does takes a pointer on.
    if (const auto runtime = scenes.findRuntimeForSceneId(its.sceneId)) {
      if (scenes.threadsScenes())
        runtime->setThreaded(true);
      runtime->start();
    }
    return its;
  }
};

// What is on air, in the window; no window where that has an output. A scene
// that is none to look at changes nothing.
void PhShowWindow::Impl::show() {
  auto &engine = PhEngine::instance();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const auto &director = engine.getSubsystem<PhSceneDirector>();
  std::vector<PhSceneInfo> infos = scenes.sceneInfos();
  std::erase_if(infos, [&](const PhSceneInfo &info) {
    return info.name == shown.ownScene || director.isOffAir(info.id);
  });
  if (std::ranges::none_of(infos, isToLookAt, &PhSceneInfo::type))
    return;
  if (std::ranges::any_of(infos, [&](const PhSceneInfo &info) {
        return hasOutput(scenes.getObjectDirectory(info.id));
      })) {
    drop(std::exchange(shown, {}));
    return;
  }

  if (!director.flows().empty()) {
    showProgram(scenes);
    return;
  }

  Shown next;
  std::optional<Canvas> canvas = firstCanvas(scenes, infos);
  const auto camera = canvas ? std::nullopt : cameraToShow(scenes, infos);
  next.what = canvas ? canvas->canvasId : camera ? camera->cameraId : "";
  if (shown.outputId != 0 && next.what == shown.what)
    return;
  if (canvas)
    PH_LOG_INFO("No canvas has an output: a window shows the first");
  else if (camera)
    PH_LOG_INFO("No scene has an output: a window shows '{}'", camera->label);
  else
    PH_LOG_WARN("No scene has an output, a canvas or a camera: the window "
                "is empty");
  if (!canvas)
    canvas = makeCanvas(scenes,
                        camera ? PhScenePicture{.sceneId = camera->sceneId,
                                                .cameraId = camera->cameraId}
                               : PhScenePicture{},
                        false, next.ownScene);
  openOn(*canvas, std::move(next));
}

// One canvas for all the states: the window does not change as they do, and
// there is something for one to go over into the other on.
void PhShowWindow::Impl::showProgram(PhSceneServer &scenes) {
  const PhScenePicture on = PhSceneProgram::find({}).value_or(PhProgram{}).on;
  const std::string &what = on.canvasId.empty() ? on.cameraId : on.canvasId;
  const bool isThere = shown.outputId != 0 && shown.isProgram;
  if (isThere && what == shown.what)
    return;
  if (on.isEmpty())
    PH_LOG_WARN("The state that is on has no canvas and no camera: the window "
                "is empty");
  else
    PH_LOG_INFO("No scene has an output: a window shows '{}'", on.label);
  if (isThere) {
    shown.what = what;
    return;
  }
  Shown next{.what = what, .isProgram = true};
  const Canvas canvas = makeCanvas(scenes, on, true, next.ownScene);
  openOn(canvas, std::move(next));
}

void PhShowWindow::Impl::openOn(const Canvas &canvas, Shown next) {
  if (!device) {
    device = std::make_shared<PhWindowOutputResource>();
    device->setName(kSceneName);
    if (canvas.size.x() > 0.0f && canvas.size.y() > 0.0f)
      device->setWindowSize(windowSizeFor(canvas.size));
  }
  next.outputId = PhEngine::instance().getSubsystem<PhOutputServer>().addOutput(
      canvas.sceneId, canvas.canvasId, device);
  if (next.outputId == 0) {
    PH_LOG_WARN("The window to show it in did not open");
    drop(next);
    return;
  }
  // After the new one: with none in between, the window stays.
  drop(std::exchange(shown, std::move(next)));
}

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
  auto impl = std::make_unique<Impl>();
  impl->show();
  auto *director = engine.findSubsystem<PhSceneDirector>();
  const bool follows = director && !director->flows().empty();
  if (follows)
    impl->airChanged = director->airChanged().connect(
        [impl = impl.get()](const PhSceneAirEvent &) { impl->show(); });
  if (!follows && impl->shown.outputId == 0)
    return nullptr;
  return std::unique_ptr<PhShowWindow>(new PhShowWindow(std::move(impl)));
}
