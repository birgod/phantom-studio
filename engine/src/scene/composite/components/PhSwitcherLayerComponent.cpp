#include "scene/composite/components/PhSwitcherLayerComponent.hpp"

#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhTransitionRenderer.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace {

// The choices. An editor-only child (a handle) is not one.
std::vector<PhLayer *> choicesOf(const PhLayer *node) {
  std::vector<PhLayer *> out;
  if (!node)
    return out;
  for (auto *child : node->children())
    if (child && !child->hasFlag(PhNodeFlag::EditorOnly))
      out.push_back(child);
  return out;
}

} // namespace

struct PhSwitcherLayerComponent::Impl {
  int index = 0;
  PhTransition transition = PhTransition::Crossfade;
  double duration = 1.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  bool restartOnSelect = true;
  PhTransitionLook look; // but for its kind and its picture
  PhRef<PhTextureResource> pattern;

  // The branch going out, by id: it may be deleted or moved while it fades,
  // and a pointer would outlive it.
  std::string outgoingId;
  bool transitioning = false;
  double progress = 0.0;
  std::optional<double> lastStep; // PhScene::contentTime

  PhLayerRenderTarget outgoingTarget;
  PhLayerRenderTarget incomingTarget;
  PhTransitionRenderer renderer;
  uint64_t renderedEpoch = 0;
  bool rendered = false; // both targets hold this step's pictures
};

PhSwitcherLayerComponent::PhSwitcherLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhSwitcherLayerComponent::~PhSwitcherLayerComponent() = default;

PhLayer *PhSwitcherLayerComponent::selectedChild() const {
  const auto choices = choicesOf(layer());
  const int index = _impl->index;
  return index >= 0 && index < static_cast<int>(choices.size())
             ? choices[static_cast<size_t>(index)]
             : nullptr;
}

void PhSwitcherLayerComponent::setIndex(int index) {
  select(index, _impl->restartOnSelect);
}

void PhSwitcherLayerComponent::show(const PhLayer &child) {
  const auto choices = choicesOf(layer());
  const auto found = std::ranges::find(choices, &child);
  if (found != choices.end())
    select(static_cast<int>(found - choices.begin()), false);
}

void PhSwitcherLayerComponent::select(int index, bool restart) {
  if (_impl->index == index)
    return;
  auto *node = layer();
  PhLayer *outgoing = selectedChild();
  _impl->index = index;
  PhLayer *incoming = selectedChild();

  // Only a switcher that is running changes with a transition: a value
  // arriving from a file or a new component has nothing to change from.
  const bool live = node && isLoaded();
  if (live && incoming && incoming != outgoing && restart)
    incoming->rewind();

  const bool animate = live && outgoing != incoming &&
                       _impl->transition != PhTransition::Cut &&
                       _impl->duration > 0.0;
  // A change in the middle of one starts the next from what was coming in; the
  // branch that was going out leaves at once.
  _impl->outgoingId = animate && outgoing ? outgoing->id() : std::string();
  _impl->transitioning = animate;
  _impl->progress = 0.0;
  _impl->lastStep.reset();
  _impl->rendered = false;

  if (node)
    node->refreshActivity();
  notifyPropertyChanged("index");
}
int PhSwitcherLayerComponent::index() const { return _impl->index; }

void PhSwitcherLayerComponent::setTransition(PhTransition transition) {
  if (_impl->transition == transition)
    return;
  _impl->transition = transition;
  notifyPropertyChanged("transition");
}
PhTransition PhSwitcherLayerComponent::transition() const {
  return _impl->transition;
}

void PhSwitcherLayerComponent::setDuration(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}
double PhSwitcherLayerComponent::duration() const { return _impl->duration; }

void PhSwitcherLayerComponent::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}
PhTweenEasing PhSwitcherLayerComponent::easing() const { return _impl->easing; }

void PhSwitcherLayerComponent::setAngle(float degrees) {
  if (!std::isfinite(degrees) || _impl->look.angle == degrees)
    return;
  _impl->look.angle = degrees;
  notifyPropertyChanged("angle");
}
float PhSwitcherLayerComponent::angle() const { return _impl->look.angle; }

void PhSwitcherLayerComponent::setSoftness(float softness) {
  if (!std::isfinite(softness))
    return;
  softness = std::clamp(softness, 0.0f, 1.0f);
  if (_impl->look.softness == softness)
    return;
  _impl->look.softness = softness;
  notifyPropertyChanged("softness");
}
float PhSwitcherLayerComponent::softness() const {
  return _impl->look.softness;
}

void PhSwitcherLayerComponent::setReverse(bool reverse) {
  if (_impl->look.reverse == reverse)
    return;
  _impl->look.reverse = reverse;
  notifyPropertyChanged("reverse");
}
bool PhSwitcherLayerComponent::reverse() const { return _impl->look.reverse; }

void PhSwitcherLayerComponent::setGrain(float pixels) {
  if (!std::isfinite(pixels))
    return;
  pixels = std::clamp(pixels, 1.0f, 4096.0f);
  if (_impl->look.grain == pixels)
    return;
  _impl->look.grain = pixels;
  notifyPropertyChanged("grain");
}
float PhSwitcherLayerComponent::grain() const { return _impl->look.grain; }

void PhSwitcherLayerComponent::setTiles(int down) {
  down = std::clamp(down, 1, 256);
  if (_impl->look.tiles == down)
    return;
  _impl->look.tiles = down;
  notifyPropertyChanged("tiles");
}
int PhSwitcherLayerComponent::tiles() const { return _impl->look.tiles; }

void PhSwitcherLayerComponent::setColor(const PhColor &color) {
  if (_impl->look.color == color)
    return;
  _impl->look.color = color;
  notifyPropertyChanged("color");
}
PhColor PhSwitcherLayerComponent::color() const { return _impl->look.color; }

void PhSwitcherLayerComponent::setPattern(PhRef<PhTextureResource> pattern) {
  if (_impl->pattern.shared() == pattern.shared())
    return;
  _impl->pattern = pattern.shared();
  notifyPropertyChanged("pattern");
}
PhRef<PhTextureResource> PhSwitcherLayerComponent::pattern() const {
  return _impl->pattern.shared();
}

bool PhSwitcherLayerComponent::hasAngle() const {
  return _impl->transition == PhTransition::Wipe ||
         _impl->transition == PhTransition::Slide ||
         _impl->transition == PhTransition::Push ||
         _impl->transition == PhTransition::Tiles;
}
bool PhSwitcherLayerComponent::hasEdge() const {
  return _impl->transition == PhTransition::Wipe ||
         _impl->transition == PhTransition::Iris ||
         _impl->transition == PhTransition::Dissolve ||
         _impl->transition == PhTransition::Pattern ||
         _impl->transition == PhTransition::Tiles ||
         _impl->transition == PhTransition::Hue;
}
bool PhSwitcherLayerComponent::hasReverse() const {
  return hasEdge() || _impl->transition == PhTransition::Zoom ||
         _impl->transition == PhTransition::Spin ||
         _impl->transition == PhTransition::Shrink;
}

void PhSwitcherLayerComponent::setRestartOnSelect(bool restart) {
  if (_impl->restartOnSelect == restart)
    return;
  _impl->restartOnSelect = restart;
  notifyPropertyChanged("restartOnSelect");
}
bool PhSwitcherLayerComponent::restartOnSelect() const {
  return _impl->restartOnSelect;
}

bool PhSwitcherLayerComponent::isTransitioning() const {
  return _impl->transitioning;
}
double PhSwitcherLayerComponent::progress() const { return _impl->progress; }

PhVector2f PhSwitcherLayerComponent::preferredLayerSize() const {
  auto *node = layer();
  auto *parent = node ? node->parent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhSwitcherLayerComponent::showsChild(const PhSceneNode &child) const {
  if (child.hasFlag(PhNodeFlag::EditorOnly))
    return true;
  if (&child == selectedChild())
    return true;
  return _impl->transitioning && !_impl->outgoingId.empty() &&
         child.id() == _impl->outgoingId;
}

bool PhSwitcherLayerComponent::drawsChildren() const {
  return _impl->transitioning;
}

void PhSwitcherLayerComponent::advance(double seconds) {
  if (!_impl->transitioning)
    return;
  _impl->progress += _impl->duration > 0.0 ? seconds / _impl->duration : 1.0;
  if (_impl->progress < 1.0)
    return;
  _impl->progress = 1.0;
  _impl->transitioning = false;
  _impl->outgoingId.clear();
  _impl->lastStep.reset();
  if (auto *node = layer())
    node->refreshActivity();
}

void PhSwitcherLayerComponent::onUpdateContent() {
  if (!_impl->transitioning)
    return;
  const auto *node = layer();
  const auto *scene = node ? node->scene() : nullptr;
  if (!scene)
    return;
  // The first step only starts the clock.
  const double now = scene->contentTime();
  const double seconds = _impl->lastStep ? now - *_impl->lastStep : 0.0;
  _impl->lastStep = now;
  advance(seconds);
}

bool PhSwitcherLayerComponent::hasLiveContent() const {
  return _impl->transitioning;
}

void PhSwitcherLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  auto *node = layer();
  if (!_impl->transitioning || !node)
    return;
  // Once per step, like a canvas: the scene is fixed for the step, and every
  // view of it shows the same mix.
  auto *scene = dynamic_cast<PhSceneComposite *>(node->scene());
  if (scene && _impl->rendered && _impl->renderedEpoch == scene->renderEpoch())
    return;
  _impl->rendered = false;
  if (auto *pattern = _impl->pattern.get();
      pattern && _impl->transition == PhTransition::Pattern)
    pattern->update();

  const int w = static_cast<int>(node->size().x());
  const int h = static_cast<int>(node->size().y());
  // A missing branch (none was shown, or it was deleted) is transparent: the
  // other one fades in from nothing, or out to it. Drawn as the canvas around
  // them is, so a branch looks the same in a transition as out of one.
  const PhGpuTextureFormat format = phLayerTargetFormat(scene);
  if (!_impl->outgoingTarget.ensure(w, h, /*mipmaps=*/false,
                                    PhColor::Transparent, format) ||
      !_impl->incomingTarget.ensure(w, h, /*mipmaps=*/false,
                                    PhColor::Transparent, format))
    return;

  PhLayer *outgoing = nullptr;
  if (!_impl->outgoingId.empty())
    for (auto *child : node->children())
      if (child && child->id() == _impl->outgoingId)
        outgoing = child;

  std::vector<PhLayer *> nodes;
  phCollectDrawLayerSubtree(outgoing, nodes);
  if (!_impl->outgoingTarget.render(cb, *node, nodes))
    return;
  nodes.clear();
  phCollectDrawLayerSubtree(selectedChild(), nodes);
  if (!_impl->incomingTarget.render(cb, *node, nodes))
    return;

  _impl->rendered = true;
  if (scene)
    _impl->renderedEpoch = scene->renderEpoch();
}

void PhSwitcherLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho,
                                        PhGpuTextureFormat colorFormat) {
  auto *node = layer();
  if (!_impl->transitioning || !_impl->rendered || !node)
    return;
  auto *from = _impl->outgoingTarget.texture();
  auto *to = _impl->incomingTarget.texture();
  auto *sampler = _impl->incomingTarget.sampler();
  if (!from || !to || !sampler)
    return;
  PhTransitionLook look = _impl->look;
  look.kind = _impl->transition;
  if (auto *pattern = _impl->pattern.get();
      pattern && look.kind == PhTransition::Pattern)
    look.pattern = pattern->gpuTexture();
  // The branches are not faded by the switcher's own opacity: between
  // transitions they are drawn directly, where it does not reach them either.
  _impl->renderer.draw(
      cb, ortho * node->renderMatrix(), look, *from, *to, *sampler,
      static_cast<float>(PhTween::ease(_impl->progress, _impl->easing)), 1.0f,
      colorFormat);
}

void PhSwitcherLayerComponent::onStop() {
  _impl->outgoingTarget.reset();
  _impl->incomingTarget.reset();
  _impl->rendered = false;
}

PH_REGISTRATION {
  PhType<PhSwitcherLayerComponent>("SwitcherLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Switcher")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::Unique)
      .property("index", &PhSwitcherLayerComponent::index,
                &PhSwitcherLayerComponent::setIndex)
      .beginEnum<PhTransition>("Transition")
      .value("Cut", PhTransition::Cut)
      .value("Crossfade", PhTransition::Crossfade)
      .value("Dissolve", PhTransition::Dissolve)
      .value("Wipe", PhTransition::Wipe)
      .value("Slide", PhTransition::Slide)
      .value("Push", PhTransition::Push)
      .value("Iris", PhTransition::Iris)
      .value("Dip", PhTransition::Dip)
      .value("Pattern", PhTransition::Pattern)
      .value("Tiles", PhTransition::Tiles)
      .value("Zoom", PhTransition::Zoom)
      .value("Spin", PhTransition::Spin)
      .value("Shrink", PhTransition::Shrink)
      .value("Hue", PhTransition::Hue)
      .endEnum()
      .property("transition", &PhSwitcherLayerComponent::transition,
                &PhSwitcherLayerComponent::setTransition)
      .meta(PhMeta::Description,
            "How the one child gives way to the other: at once, mixed, grain "
            "by grain, behind an edge or a circle that crosses the picture, "
            "moved in, through a colour, in the order another picture gives, "
            "its dark places first, square by square, through the old one as "
            "it grows or turns, as it goes off to a point, or colour by "
            "colour, red first.")
      .readOnlyProperty("hasAngle", &PhSwitcherLayerComponent::hasAngle)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasEdge", &PhSwitcherLayerComponent::hasEdge)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasReverse", &PhSwitcherLayerComponent::hasReverse)
      .meta(PhMeta::EditorVisible, false)
      .property("angle", &PhSwitcherLayerComponent::angle,
                &PhSwitcherLayerComponent::setAngle)
      .meta(PhMeta::EditorVisibleWhen, "hasAngle")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Which way it goes: 0 to the right, 90 up.")
      .property("pattern", &PhSwitcherLayerComponent::pattern,
                &PhSwitcherLayerComponent::setPattern)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Pattern)
      .meta(PhMeta::Description,
            "The picture whose brightness is the order: a gradient, a cloud, "
            "a logo.")
      .property("softness", &PhSwitcherLayerComponent::softness,
                &PhSwitcherLayerComponent::setSoftness)
      .meta(PhMeta::EditorVisibleWhen, "hasEdge")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the edge between the two is, 1 being all of the "
            "picture.")
      .property("reverse", &PhSwitcherLayerComponent::reverse,
                &PhSwitcherLayerComponent::setReverse)
      .meta(PhMeta::EditorVisibleWhen, "hasReverse")
      .meta(PhMeta::Description,
            "What would change last changes first: an Iris closes, a "
            "Zoom goes the other way, and with Shrink the new one grows.")
      .property("grain", &PhSwitcherLayerComponent::grain,
                &PhSwitcherLayerComponent::setGrain)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Dissolve)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 4096.0)
      .meta(PhMeta::Description, "How wide what changes at once is.")
      .property("tiles", &PhSwitcherLayerComponent::tiles,
                &PhSwitcherLayerComponent::setTiles)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Tiles)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description, "How many there are down the picture.")
      .property("color", &PhSwitcherLayerComponent::color,
                &PhSwitcherLayerComponent::setColor)
      .meta(PhMeta::EditorVisibleWhen, "transition")
      .meta(PhMeta::EditorVisibleEquals, PhTransition::Dip)
      .meta(PhMeta::Description, "What it goes through.")
      .property("duration", &PhSwitcherLayerComponent::duration,
                &PhSwitcherLayerComponent::setDuration)
      .property("easing", &PhSwitcherLayerComponent::easing,
                &PhSwitcherLayerComponent::setEasing)
      .property("restartOnSelect", &PhSwitcherLayerComponent::restartOnSelect,
                &PhSwitcherLayerComponent::setRestartOnSelect)
      .readOnlyProperty("transitioning",
                        &PhSwitcherLayerComponent::isTransitioning)
      .meta(PhMeta::EditorVisible, false);
}
