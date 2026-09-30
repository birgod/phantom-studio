#include "PhSwitcherComponent2d.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTarget2d.hpp"
#include "PhScene2d.hpp"
#include "PhTransitionRenderer.hpp"
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>

namespace {

// The choices. An editor-only child (a handle) is not one.
std::vector<PhNode2d *> choicesOf(const PhNode2d *node) {
  std::vector<PhNode2d *> out;
  if (!node)
    return out;
  for (auto *child : node->getChildren())
    if (child && !child->hasFlag(PhNode2dFlag::EditorOnly))
      out.push_back(child);
  return out;
}

} // namespace

struct PhSwitcherComponent2d::Impl {
  int index = 0;
  PhTransition transition = PhTransition::Crossfade;
  double duration = 1.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  bool restartOnSelect = true;

  // The branch going out, by id: it may be deleted or moved while it fades,
  // and a pointer would outlive it.
  std::string outgoingId;
  bool transitioning = false;
  double progress = 0.0;
  std::optional<std::chrono::steady_clock::time_point> lastStep;

  PhRenderTarget2d outgoingTarget;
  PhRenderTarget2d incomingTarget;
  PhTransitionRenderer renderer;
  uint64_t renderedEpoch = 0;
  bool rendered = false; // both targets hold this step's pictures
};

PhSwitcherComponent2d::PhSwitcherComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhSwitcherComponent2d::~PhSwitcherComponent2d() = default;

PhNode2d *PhSwitcherComponent2d::selectedChild() const {
  const auto choices = choicesOf(getNode());
  const int index = _impl->index;
  return index >= 0 && index < static_cast<int>(choices.size())
             ? choices[static_cast<size_t>(index)]
             : nullptr;
}

void PhSwitcherComponent2d::setIndex(int index) {
  if (_impl->index == index)
    return;
  auto *node = getNode();
  PhNode2d *outgoing = selectedChild();
  _impl->index = index;
  PhNode2d *incoming = selectedChild();

  // Only a switcher that is running changes with a transition: a value
  // arriving from a file or a new component has nothing to change from.
  const bool live = node && isLoaded();
  if (live && incoming && incoming != outgoing && _impl->restartOnSelect)
    incoming->rewind();

  const bool animate = live && outgoing != incoming &&
                       _impl->transition != PhTransition::Cut &&
                       _impl->duration > 0.0;
  // A change in the middle of one starts the next from what was coming in; the
  // branch that was going out leaves at once.
  _impl->outgoingId = animate && outgoing ? outgoing->getId() : std::string();
  _impl->transitioning = animate;
  _impl->progress = 0.0;
  _impl->lastStep.reset();
  _impl->rendered = false;

  if (node)
    node->refreshActivity();
  notifyPropertyChanged("index");
}
int PhSwitcherComponent2d::getIndex() const { return _impl->index; }

void PhSwitcherComponent2d::setTransition(PhTransition transition) {
  if (_impl->transition == transition)
    return;
  _impl->transition = transition;
  notifyPropertyChanged("transition");
}
PhTransition PhSwitcherComponent2d::getTransition() const {
  return _impl->transition;
}

void PhSwitcherComponent2d::setDuration(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}
double PhSwitcherComponent2d::getDuration() const { return _impl->duration; }

void PhSwitcherComponent2d::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}
PhTweenEasing PhSwitcherComponent2d::getEasing() const { return _impl->easing; }

void PhSwitcherComponent2d::setRestartOnSelect(bool restart) {
  if (_impl->restartOnSelect == restart)
    return;
  _impl->restartOnSelect = restart;
  notifyPropertyChanged("restartOnSelect");
}
bool PhSwitcherComponent2d::getRestartOnSelect() const {
  return _impl->restartOnSelect;
}

bool PhSwitcherComponent2d::isTransitioning() const {
  return _impl->transitioning;
}
double PhSwitcherComponent2d::progress() const { return _impl->progress; }

PhVector2f PhSwitcherComponent2d::preferredNodeSize() const {
  auto *node = getNode();
  auto *parent = node ? node->getParent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhSwitcherComponent2d::showsChild(const PhNode2d &child) const {
  if (child.hasFlag(PhNode2dFlag::EditorOnly))
    return true;
  if (&child == selectedChild())
    return true;
  return _impl->transitioning && !_impl->outgoingId.empty() &&
         child.getId() == _impl->outgoingId;
}

bool PhSwitcherComponent2d::drawsChildren() const {
  return _impl->transitioning;
}

void PhSwitcherComponent2d::advance(double seconds) {
  if (!_impl->transitioning)
    return;
  _impl->progress += _impl->duration > 0.0 ? seconds / _impl->duration : 1.0;
  if (_impl->progress < 1.0)
    return;
  _impl->progress = 1.0;
  _impl->transitioning = false;
  _impl->outgoingId.clear();
  _impl->lastStep.reset();
  if (auto *node = getNode())
    node->refreshActivity();
}

void PhSwitcherComponent2d::onUpdateContent() {
  if (!_impl->transitioning)
    return;
  // Wall time, not the scene's: a transition runs in a stopped editor too, the
  // way a movie does. The first step only starts the clock.
  const auto now = std::chrono::steady_clock::now();
  const double seconds =
      _impl->lastStep
          ? std::chrono::duration<double>(now - *_impl->lastStep).count()
          : 0.0;
  _impl->lastStep = now;
  advance(seconds);
}

bool PhSwitcherComponent2d::hasLiveContent() const {
  return _impl->transitioning;
}

void PhSwitcherComponent2d::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  auto *node = getNode();
  if (!_impl->transitioning || !node)
    return;
  // Once per step, like a canvas: the scene is fixed for the step, and every
  // view of it shows the same mix.
  auto *scene = dynamic_cast<PhScene2d *>(node->getScene());
  if (scene && _impl->rendered && _impl->renderedEpoch == scene->renderEpoch())
    return;
  _impl->rendered = false;

  const int w = static_cast<int>(node->size().x());
  const int h = static_cast<int>(node->size().y());
  // A missing branch (none was shown, or it was deleted) is transparent: the
  // other one fades in from nothing, or out to it.
  if (!_impl->outgoingTarget.ensure(w, h, /*mipmaps=*/false,
                                    PhColor::Transparent) ||
      !_impl->incomingTarget.ensure(w, h, /*mipmaps=*/false,
                                    PhColor::Transparent))
    return;

  PhNode2d *outgoing = nullptr;
  if (!_impl->outgoingId.empty())
    for (auto *child : node->getChildren())
      if (child && child->getId() == _impl->outgoingId)
        outgoing = child;

  std::vector<PhNode2d *> nodes;
  phCollectDrawSubtree2d(outgoing, nodes);
  if (!_impl->outgoingTarget.render(cb, *node, nodes))
    return;
  nodes.clear();
  phCollectDrawSubtree2d(selectedChild(), nodes);
  if (!_impl->incomingTarget.render(cb, *node, nodes))
    return;

  _impl->rendered = true;
  if (scene)
    _impl->renderedEpoch = scene->renderEpoch();
}

void PhSwitcherComponent2d::render2d(PhGpuCommandBuffer &cb,
                                     const PhMatrix4f &ortho) {
  auto *node = getNode();
  if (!_impl->transitioning || !_impl->rendered || !node)
    return;
  auto *from = _impl->outgoingTarget.texture();
  auto *to = _impl->incomingTarget.texture();
  auto *sampler = _impl->incomingTarget.sampler();
  if (!from || !to || !sampler)
    return;
  // The branches are not faded by the switcher's own opacity: between
  // transitions they are drawn directly, where it does not reach them either.
  _impl->renderer.draw(
      cb, ortho * node->getRenderMatrix(), _impl->transition, *from, *to,
      *sampler, static_cast<float>(PhTween::ease(_impl->progress, _impl->easing)),
      1.0f);
}

void PhSwitcherComponent2d::onStop() {
  _impl->outgoingTarget.reset();
  _impl->incomingTarget.reset();
  _impl->rendered = false;
}

PH_REGISTRATION {
  PhType<PhSwitcherComponent2d>("SwitcherComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Switcher")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::Unique, true)
      .property("index", &PhSwitcherComponent2d::getIndex,
                &PhSwitcherComponent2d::setIndex)
      .begin_enum<PhTransition>("Transition")
      .value("Cut", PhTransition::Cut)
      .value("Crossfade", PhTransition::Crossfade)
      .end_enum()
      .property(
          "transition",
          [](const PhSwitcherComponent2d &s) {
            return static_cast<int>(s.getTransition());
          },
          [](PhSwitcherComponent2d &s, int v) {
            s.setTransition(static_cast<PhTransition>(v));
          })
      .meta(PhMeta::Enum, "Transition")
      .property("duration", &PhSwitcherComponent2d::getDuration,
                &PhSwitcherComponent2d::setDuration)
      .property(
          "easing",
          [](const PhSwitcherComponent2d &s) {
            return static_cast<int>(s.getEasing());
          },
          [](PhSwitcherComponent2d &s, int v) {
            s.setEasing(static_cast<PhTweenEasing>(v));
          })
      .meta(PhMeta::Enum, "TweenEasing")
      .property("restartOnSelect", &PhSwitcherComponent2d::getRestartOnSelect,
                &PhSwitcherComponent2d::setRestartOnSelect)
      .readonly_property("transitioning",
                         &PhSwitcherComponent2d::isTransitioning)
      .meta(PhMeta::EditorVisible, false);
}
