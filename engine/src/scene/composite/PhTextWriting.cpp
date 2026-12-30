#include "scene/composite/PhTextWriting.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/node/PhDeleteNodeCommand.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <memory>
#include <utility>

PhTextLayerComponent *PhTextWriting::text(PhSceneComposite &scene) const {
  auto *layer = _layerId.empty()
                    ? nullptr
                    : dynamic_cast<PhLayer *>(scene.findObjectById(_layerId));
  return layer ? layer->getComponent<PhTextLayerComponent>() : nullptr;
}

bool PhTextWriting::begin(PhSceneComposite &scene, std::string layerId,
                          bool isNew) {
  finish(scene);
  _layerId = std::move(layerId);
  const auto *component = text(scene);
  if (!component || component->isLockedInHierarchy() ||
      component->isPropertyLocked("text")) {
    _layerId.clear();
    return false;
  }
  _before = component->text();
  _isNew = isNew;
  if (const auto *commands =
          PhEngine::instance().findSubsystem<PhCommandServer>())
    _step = commands->cursorPosition();
  return true;
}

bool PhTextWriting::write(PhSceneComposite &scene, const std::string &now) {
  auto *component = text(scene);
  if (!component)
    return false;
  PhLayer *layer = component->layer();
  const PhVector2f was = layer->size();
  component->setText(now);
  if (_isNew) {
    const PhVector2f more = (layer->size() - was) * 0.5f;
    layer->setPosition(layer->position() + PhVector2f(more.x(), -more.y()));
  }
  return true;
}

void PhTextWriting::finish(PhSceneComposite &scene) {
  auto *component = text(scene);
  _layerId.clear();
  if (!component)
    return;
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  if (!commands)
    return;
  if (!_isNew) {
    if (component->text() != _before)
      commands->execute(std::make_unique<PhSetPropertyCommand>(
          component, "text", PhVariant(_before), PhVariant(component->text())));
  } else if (component->text().empty()) {
    if (commands->cursorPosition() == _step)
      commands->undo();
    else
      commands->execute(
          std::make_unique<PhDeleteNodeCommand>(component->layer()));
  }
}

std::optional<PhRectf> PhTextWriting::bounds(PhSceneComposite &scene) const {
  const auto *component = text(scene);
  return component ? std::optional(component->layer()->worldFrame())
                   : std::nullopt;
}
