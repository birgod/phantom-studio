#include "scene/composite/components/PhSceneInputLayerComponent.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhPictureFeed.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneWiring.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhPictureFit.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr int kMaxSide = 8192;

int sideOf(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxSide);
}

} // namespace

struct PhSceneInputLayerComponent::Impl {
  FitMode fitMode = FitMode::Fill;
  ResolutionMode resolutionMode = ResolutionMode::Camera;
  bool showBackground = false;

  std::string wiredTo;
  std::string lookedIn; // the scene it asked as an input of
  // What is shown, and what is to be as soon as there is a picture of it.
  PhPictureFeed shown;
  PhPictureFeed coming;
  PhVector2f shownSize{0.0f, 0.0f};
  // The last step put another picture in its place, or none.
  bool isAnother = false;

  void seek(PhPictureFeed &feed, PhLayer &node) const {
    PhVector2f size{1.0f, 1.0f};
    if (!feed.picture.cameraId.empty()) {
      const auto camera = PhCameraFeed::findCamera(feed.picture.cameraId);
      size = phCameraPictureSize(
          phLayerPixels(node),
          camera ? PhVector2f(static_cast<float>(camera->width),
                              static_cast<float>(camera->height))
                 : PhVector2f(0.0f, 0.0f),
          fitMode, resolutionMode == ResolutionMode::Layer);
    }
    feed.seek(sideOf(size.x()), sideOf(size.y()), showBackground);
  }
};

PhSceneInputLayerComponent::PhSceneInputLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhSceneInputLayerComponent::~PhSceneInputLayerComponent() {
  if (!_impl->lookedIn.empty())
    PhSceneWiring::leave(_impl->lookedIn, id());
}

void PhSceneInputLayerComponent::setFitMode(FitMode mode) {
  if (_impl->fitMode == mode)
    return;
  _impl->fitMode = mode;
  notifyPropertyChanged("fitMode");
}
PhSceneInputLayerComponent::FitMode
PhSceneInputLayerComponent::fitMode() const {
  return _impl->fitMode;
}

void PhSceneInputLayerComponent::setResolutionMode(ResolutionMode mode) {
  if (_impl->resolutionMode == mode)
    return;
  _impl->resolutionMode = mode;
  notifyPropertyChanged("resolutionMode");
}
PhSceneInputLayerComponent::ResolutionMode
PhSceneInputLayerComponent::resolutionMode() const {
  return _impl->resolutionMode;
}

void PhSceneInputLayerComponent::setShowBackground(bool show) {
  if (_impl->showBackground == show)
    return;
  _impl->showBackground = show;
  notifyPropertyChanged("showBackground");
}
bool PhSceneInputLayerComponent::showBackground() const {
  return _impl->showBackground;
}

std::string PhSceneInputLayerComponent::wiredTo() const {
  return _impl->wiredTo;
}
PhScenePicture PhSceneInputLayerComponent::shownPicture() const {
  return _impl->shown.picture;
}
PhVector2f PhSceneInputLayerComponent::shownSize() const {
  return _impl->shownSize;
}

PhTextureResource *PhSceneInputLayerComponent::providedTexture() const {
  return _impl->shown.texture();
}

PhRectf PhSceneInputLayerComponent::contentRect() const {
  PhLayer *node = layer();
  if (!node || _impl->fitMode != FitMode::Fit)
    return {0.0f, 0.0f, 1.0f, 1.0f};
  return phFitRect(phLayerPixels(*node), _impl->shownSize);
}

PhRectf PhSceneInputLayerComponent::sourceRect() const {
  PhLayer *node = layer();
  // A camera's is of the layer's shape already.
  if (!node || _impl->fitMode != FitMode::Fill || !_impl->shown.canvas)
    return {0.0f, 0.0f, 1.0f, 1.0f};
  return phFillRect(phLayerPixels(*node), _impl->shownSize);
}

PhVector2f PhSceneInputLayerComponent::preferredLayerSize() const {
  const PhLayer *node = layer();
  const PhLayer *parent = node ? node->parent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhSceneInputLayerComponent::hasLiveContent() const {
  return _impl->isAnother;
}

void PhSceneInputLayerComponent::onUpdateContent() {
  Impl &impl = *_impl;
  PhLayer *node = layer();
  if (!node || !node->scene())
    return;
  const std::string &sceneId = node->scene()->id();
  if (impl.lookedIn != sceneId) {
    if (!impl.lookedIn.empty())
      PhSceneWiring::leave(impl.lookedIn, id());
    impl.lookedIn = sceneId;
  }
  PhScenePicture wanted =
      PhSceneWiring::look(sceneId, id(),
                          impl.shown.hasFrame() ? impl.shown.picture
                                                : PhScenePicture{})
          .value_or(PhScenePicture{});
  if (std::exchange(impl.wiredTo, wanted.label) != wanted.label)
    notifyPropertyChanged("wiredTo");
  if (wanted.sceneId == sceneId)
    wanted = {};

  const PhTextureResource *before = impl.shown.texture();
  const PhVector2f sizeBefore = impl.shownSize;
  if (wanted.isEmpty()) {
    impl.shown = {};
    impl.coming = {};
  } else if (impl.shown.picture.isSame(wanted)) {
    impl.coming = {};
    impl.shown.picture = wanted;
    impl.seek(impl.shown, *node);
  } else {
    if (!impl.coming.picture.isSame(wanted))
      impl.coming = {.picture = wanted};
    impl.seek(impl.coming, *node);
    if (impl.coming.hasFrame() || !before)
      impl.shown = std::exchange(impl.coming, {});
  }
  impl.shownSize = impl.shown.size();
  impl.isAnother = impl.shown.texture() != before ||
                   impl.shownSize.x() != sizeBefore.x() ||
                   impl.shownSize.y() != sizeBefore.y();
}

void PhSceneInputLayerComponent::onUnload() {
  if (!_impl->lookedIn.empty())
    PhSceneWiring::leave(_impl->lookedIn, id());
  _impl->lookedIn.clear();
  _impl->wiredTo.clear();
  _impl->shown = {};
  _impl->coming = {};
  _impl->shownSize = {0.0f, 0.0f};
  _impl->isAnother = false;
}

PH_REGISTRATION {
  using Input = PhSceneInputLayerComponent;
  PhType<Input>("SceneInputLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Scene Input")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .typeMeta(PhMeta::Description,
                "Shows the picture of another scene that a Scene Flow wires to "
                "it: a pin of the layer's name on the scene, inside a Scene "
                "State. The scene can so be used with one picture here and "
                "another there.")
      .readOnlyProperty("wiredTo", &Input::wiredTo)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What it is wired to now, \"Scene / Canvas\"; empty for nothing.")
      .property("fitMode", &Input::fitMode, &Input::setFitMode)
      .meta(PhMeta::Description,
            "How a picture of another shape meets the layer. Fill covers it "
            "and cuts off what overhangs, Fit shows all of the picture, "
            "Stretch does out of proportion.")
      .property("resolutionMode", &Input::resolutionMode,
                &Input::setResolutionMode)
      .meta(PhMeta::Description,
            "How many pixels a camera's picture is drawn with: its own, or "
            "those the layer covers. A canvas always has its own.")
      .property("showBackground", &Input::showBackground,
                &Input::setShowBackground)
      .meta(PhMeta::Description,
            "Fills in the background colour of a 3D camera's scene, where the "
            "layers beneath show through otherwise.");
}