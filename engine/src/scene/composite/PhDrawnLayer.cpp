#include "scene/composite/PhDrawnLayer.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/node/PhInsertNodeCommand.hpp"
#include "scene/PhSceneEdits.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <string>
#include <utility>

PhDrawnLayer PhDrawnLayer::at(PhSceneComposite &scene,
                              const PhVector2f &world) {
  if (PhLayer *canvas = scene.canvasFor(world)) {
    const PhMatrix4f m = canvas->worldMatrix();
    if (const auto inverse = PhVectorTransforms::inverted(
            {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)}))
      return {canvas, *inverse};
  }
  return {scene.rootLayer(), PhVectorTransforms::kIdentity};
}

PhLayer *PhDrawnLayer::add(PhSceneComposite &scene,
                           std::unique_ptr<PhLayer> made,
                           std::string_view name) const {
  made->setName(phUniqueChildName(parent, std::string(name)));
  PhLayer *layer = made.get();
  const std::string label = "Draw " + layer->name();
  if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
    commands->execute(
        std::make_unique<PhInsertNodeCommand>(parent, std::move(made), label));
  else
    parent->addChild(std::move(made));
  if (scene.sceneState() == PhScene::SceneState::Running)
    layer->startNode();
  return layer;
}
