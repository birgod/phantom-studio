#include "command/node/PhConvertToShapesCommand.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/vector/PhSvgResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhShapeLayers.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhSvgLayerComponent.hpp"

#include <algorithm>

bool PhConvertToShapesCommand::isFor(const PhSceneNode &node) {
  const auto *layer = dynamic_cast<const PhLayer *>(&node);
  return layer && layer->getComponent<PhSvgLayerComponent>();
}

PhConvertToShapesCommand::PhConvertToShapesCommand(PhSceneNode *node)
    : _node(node) {
  auto *layer = dynamic_cast<PhLayer *>(node);
  auto *svg = layer ? layer->getComponent<PhSvgLayerComponent>() : nullptr;
  if (!svg) {
    _whyNot = "There is no SVG on it.";
    return;
  }
  const auto drawing = svg->picture() ? svg->picture()->drawing() : nullptr;
  if (!drawing) {
    _whyNot = "Its SVG is not there, or not read yet.";
    return;
  }
  PhShapeLayers::How how;
  how.size = layer->size();
  if (svg->singleColor())
    how.oneColor = svg->color();
  const auto *renderer = layer->getComponent<PhRendererLayerComponent>();
  if (renderer)
    how.tint = renderer->tint();
  PhShapeLayers::Made made = PhShapeLayers::make(*drawing->document, how);
  if (made.isTooMuch) {
    _whyNot = "It would be more than " +
              std::to_string(PhShapeLayers::kMostLayers) + " layers.";
    return;
  }
  if (made.layers.empty()) {
    _whyNot = "It has no shapes.";
    return;
  }
  _notes = std::move(made.notes);

  // What it is as a whole is so as one picture.
  const auto *own = layer->getComponent<PhGroupLayerComponent>();
  std::shared_ptr<PhGroupLayerComponent> group;
  const auto grouped = [&] {
    if (!group)
      group = std::make_shared<PhGroupLayerComponent>();
    return group.get();
  };
  if (!own) {
    if (layer->opacity() < 1.0f && !layer->isDrawnAsOne())
      grouped();
    using Blend = PhGroupLayerComponent::BlendMode;
    if (renderer && renderer->blendMode() != PhBlendMode2d::Normal)
      grouped()->setBlendMode(renderer->blendMode() == PhBlendMode2d::Additive
                                  ? Blend::Add
                                  : Blend::Multiply);
  }
  if (made.page && !own && layer->childCount() == 0) {
    grouped()->setMatte(PhRef<PhLayer>(made.page.get()));
    made.layers.push_back(std::move(made.page));
  } else if (made.page) {
    // What else is there is not cut by the page.
    auto within = std::make_unique<PhLayer>("Page");
    within->setSize(layer->size());
    PhLayer *page = made.page.get();
    made.layers.push_back(std::move(made.page));
    for (auto &each : made.layers)
      within->addChild(std::move(each));
    auto cut = std::make_shared<PhGroupLayerComponent>();
    cut->setMatte(PhRef<PhLayer>(page));
    within->addComponent(std::move(cut));
    made.layers.clear();
    made.layers.push_back(std::move(within));
  }
  _group = std::move(group);
  for (auto &each : made.layers) {
    _madeRefs.emplace_back(each.get());
    _made.push_back(std::move(each));
  }
  for (size_t i = 0; i < layer->componentCount(); ++i)
    if (auto component = layer->nodeComponentShared(i);
        component.get() == svg || component.get() == renderer)
      _before.emplace_back(std::move(component), i);
}

PhConvertToShapesCommand::~PhConvertToShapesCommand() = default;

void PhConvertToShapesCommand::execute() {
  PhSceneNode *node = _node.get();
  if (!node || _made.empty())
    return;
  for (const auto &[component, index] : _before)
    node->removeComponent(component.get());
  if (_group)
    node->insertNodeComponent(_group, SIZE_MAX);
  // Under what is there, as the picture was.
  for (size_t i = 0; i < _made.size(); ++i)
    node->insertChildNode(std::move(_made[i]), i);
  _made.clear();
  for (const std::string &note : _notes)
    PH_LOG_WARN("{}: {}", node->name(), note);
}

void PhConvertToShapesCommand::undo() {
  PhSceneNode *node = _node.get();
  if (!node || !_made.empty())
    return;
  // One that is not there any more has been rebuilt under its id, as stopping
  // play does.
  for (auto &ref : _madeRefs)
    for (PhSceneNode *child : node->childNodes())
      if (child->id() == ref.id()) {
        _made.push_back(node->takeChildNode(child));
        ref = PhRef<PhSceneNode>(_made.back().get());
        break;
      }
  if (_group)
    node->removeComponent(_group.get());
  for (const auto &[component, index] : _before)
    node->insertNodeComponent(component, index);
}

PH_REGISTRATION {
  PhType<PhConvertToShapesCommand>("ConvertToShapesCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Node")
      .base<PhCommand>()
      .constructor<PhSceneNode *>()
      .params({"node"})
      .typeMeta(PhMeta::Description,
                "Makes the SVG on a layer Shape layers under it, to be edited "
                "and animated one by one.");
}
