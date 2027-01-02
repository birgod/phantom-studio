#include "output/PhPictureCanvas.hpp"

#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneProgram.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhProgramLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"

#include <memory>
#include <utility>

PhPictureCanvas PhPictureCanvas::make(PhSceneServer &scenes,
                                      const std::string &name,
                                      const PhScenePicture &picture,
                                      bool isProgram) {
  PhVector2f size(1280.0f, 720.0f);
  const auto camera = PhCameraFeed::findCamera(picture.cameraId);
  if (camera && camera->width > 0 && camera->height > 0)
    size = {static_cast<float>(camera->width),
            static_cast<float>(camera->height)};

  auto scene = std::make_shared<PhSceneComposite>();
  scene->setName(name);
  if (const auto runtime = picture.isEmpty()
                               ? nullptr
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
  PhPictureCanvas its{scene->id(), canvas->id(), size, {}};
  if (scenes.registerScene(name, scene))
    its.name = name;
  scenes.loadScene(its.sceneId);
  // Threaded before it starts, as PhSceneServer::runSceneAsset has it; and it
  // plays, as only a scene that does takes a pointer on.
  if (const auto runtime = scenes.findRuntimeForSceneId(its.sceneId)) {
    if (scenes.threadsScenes())
      runtime->setThreaded(true);
    runtime->start();
  }
  return its;
}
