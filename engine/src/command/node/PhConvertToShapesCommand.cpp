#include "command/node/PhConvertToShapesCommand.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhFontAssets.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/font/PhFontResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLottieLayers.hpp"
#include "scene/composite/PhShapeLayers.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextCounterLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"
#include "scene/composite/components/PhTextPathLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"

#include <algorithm>
#include <map>

// What is on a layer to be converted, and the layers of it.
struct PhConvertToShapesCommand::Source {
  const PhLayerComponent *component = nullptr;
  PhLottieLayers::Made made;
  std::string whyNot;
};

namespace {

constexpr const char *kNothing =
    "There is no SVG, text or Lottie animation on it.";

// What is there for a text alone.
bool isOfText(const PhComponent *component) {
  return dynamic_cast<const PhTextAnimatorLayerComponent *>(component) ||
         dynamic_cast<const PhTextPathLayerComponent *>(component) ||
         dynamic_cast<const PhTextCounterLayerComponent *>(component) ||
         dynamic_cast<const PhTextOutlineLayerComponent *>(component);
}

// Plays as the animation does, from where it is.
std::shared_ptr<PhTimelineLayerComponent>
timelineFor(PhTimeline timeline, const PhLottieLayerComponent &lottie,
            double at) {
  auto made = std::make_shared<PhTimelineLayerComponent>();
  made->setTimeline(std::move(timeline));
  made->setAutoPlay(lottie.playOnStart());
  made->setLoop(lottie.loop());
  made->setSpeed(lottie.playbackRate());
  made->setTime(at);
  return made;
}

// Gives the texts fonts of the project, which are there when it is opened
// again. Without a project they keep those they have.
void keepFonts(const PhLayer &layer, PhAssetServer &assets) {
  if (auto *text = layer.getComponent<PhTextLayerComponent>())
    if (auto font = phFontAssetOf(assets, text->font().shared()))
      text->setFont(PhRef<PhFontResource>(std::move(font)));
  for (const PhLayer *each : layer.children())
    keepFonts(*each, assets);
}

// The moment of the whole animation it is at.
double momentOf(const PhLottieLayerComponent &lottie,
                const PhLottieResource::File &file) {
  double at = lottie.position();
  for (const PhLottie::Marker &each : file.markers())
    if (each.name == lottie.marker() && !lottie.marker().empty())
      at += each.start;
  return std::clamp(at, 0.0, file.duration());
}

} // namespace

bool PhConvertToShapesCommand::isFor(const PhSceneNode &node) {
  const auto *layer = dynamic_cast<const PhLayer *>(&node);
  return layer && (PhShapeLayers::pictureOn(*layer) ||
                   layer->getComponent<PhLottieLayerComponent>());
}

PhConvertToShapesCommand::Source
PhConvertToShapesCommand::sourceOf(const PhLayer &layer) {
  Source source;
  const auto *renderer = layer.getComponent<PhRendererLayerComponent>();
  if (const auto *picture = PhShapeLayers::pictureOn(layer)) {
    source.component = picture;
    PhShapeLayers::Of of = PhShapeLayers::of(layer);
    source.whyNot = std::move(of.whyNot);
    static_cast<PhShapeLayers::Made &>(source.made) = std::move(of);
    return source;
  }
  if (const auto *lottie = layer.getComponent<PhLottieLayerComponent>()) {
    source.component = lottie;
    const auto file = lottie->animation()
                          ? lottie->animation()->file(lottie->clip())
                          : nullptr;
    if (!file || !file->isValid()) {
      source.whyNot = "Its animation is not there, or not read yet.";
      return source;
    }
    PhLottieLayers::How how;
    how.size = layer.size();
    how.pivot = layer.pivot();
    if (renderer)
      how.tint = renderer->tint();
    if (const auto values =
            lottie->values().getAs<std::map<std::string, PhVariant>>())
      how.values = *values;
    how.theme = file->themed(lottie->theme());
    how.at = momentOf(*lottie, *file);
    how.folder = file->folder();
    source.made = PhLottieLayers::make(file->json(), how);
    if (!lottie->marker().empty() && !source.made.layers.empty())
      source.made.notes.push_back(
          "All of it is played, and not only its marker.");
  } else {
    source.whyNot = kNothing;
    return source;
  }
  if (source.made.isTooMuch)
    source.whyNot = "It would be more than " +
                    std::to_string(PhShapeLayers::kMostLayers) + " layers.";
  else if (source.made.layers.empty())
    source.whyNot = "It has no shapes or texts.";
  return source;
}

PhConvertToShapesCommand::PhConvertToShapesCommand(PhSceneNode *node)
    : _node(node) {
  auto *layer = dynamic_cast<PhLayer *>(node);
  if (!layer) {
    _whyNot = kNothing;
    return;
  }
  Source source = sourceOf(*layer);
  _whyNot = std::move(source.whyNot);
  if (!_whyNot.empty())
    return;
  PhLottieLayers::Made &made = source.made;
  const auto *renderer = layer->getComponent<PhRendererLayerComponent>();
  _notes = std::move(made.notes);
  auto &engine = PhEngine::instance();
  if (auto *assets = engine.findSubsystem<PhAssetServer>();
      assets && engine.project())
    for (const auto &each : made.layers)
      keepFonts(*each, *assets);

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
    within->setPivot(layer->pivot());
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
  if (group)
    _after.push_back(std::move(group));
  if (!made.timeline.tracks().empty())
    if (const auto *lottie =
            dynamic_cast<const PhLottieLayerComponent *>(source.component))
      _after.push_back(timelineFor(
          std::move(made.timeline), *lottie,
          momentOf(*lottie, *lottie->animation()->file(lottie->clip()))));
  for (auto &each : made.layers) {
    _madeRefs.emplace_back(each.get());
    _made.push_back(std::move(each));
  }
  const bool isText =
      dynamic_cast<const PhTextLayerComponent *>(source.component);
  for (size_t i = 0; i < layer->componentCount(); ++i)
    if (auto component = layer->nodeComponentShared(i);
        component.get() == source.component || component.get() == renderer ||
        (isText && isOfText(component.get())))
      _before.emplace_back(std::move(component), i);
}

PhConvertToShapesCommand::~PhConvertToShapesCommand() = default;

void PhConvertToShapesCommand::execute() {
  PhSceneNode *node = _node.get();
  if (!node || _made.empty())
    return;
  for (const auto &[component, index] : _before)
    node->removeComponent(component.get());
  for (const auto &component : _after)
    node->insertNodeComponent(component, SIZE_MAX);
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
  for (const auto &component : _after)
    node->removeComponent(component.get());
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
                "Makes the SVG, the text or the Lottie animation on a layer "
                "Shape layers under it, and Text layers for the texts of an "
                "animation, to be edited and animated one by one.");
}
