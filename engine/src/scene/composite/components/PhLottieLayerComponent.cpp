#include "scene/composite/components/PhLottieLayerComponent.hpp"

#include "animation/PhLottie.hpp"
#include "animation/PhLottiePlayback.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "render/PhVectorRenderer2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace {

// What the renderer beside it samples; drawn by the component.
class LottiePicture : public PhTextureResource {
public:
  LottiePicture() : PhTextureResource(PhTextureWrap::ClampToEdge) {}
  void prepareGpuResources() override {}
  void clear() { destroyGpuResources(); }
  bool isPremultiplied() const override { return true; }
  PhGpuTexture *ensure(int width, int height) {
    PhGpuTexture *texture = gpuTexture();
    if (texture && texture->isValid() &&
        static_cast<int>(texture->width()) == width &&
        static_cast<int>(texture->height()) == height)
      return texture;
    return createColorTarget(width, height, PhGpuTextureFormat::RGBA8)
               ? gpuTexture()
               : nullptr;
  }
};

constexpr double kLongestSide = 8192.0;
constexpr double kMostPixels = 7680.0 * 4320.0;

// How large a picture is made that is seen `seen` pixels large on a layer of
// `size`. Exactly so where it is not scaled. A scale is rounded up to one of
// four between a size and the next twice as large: a layer that grows would
// else have a new texture every frame.
double pixelsFor(double size, double seen) {
  const double scale = seen / size;
  if (std::abs(scale - 1.0) < 1e-3)
    return size;
  return size * std::exp2(std::ceil(std::log2(scale) * 4.0 - 1e-6) / 4.0);
}

struct Pixels {
  int width = 0, height = 0;
  bool operator==(const Pixels &) const = default;
};

Pixels pixelsOf(PhLayer &layer) {
  const PhVector2f size = layer.size();
  Eigen::Matrix4f rect = layer.renderMatrix().toEigen();
  // Whatever the canvas is scaled by, it has a pixel for each of its units.
  if (const PhLayer *canvas = PhSceneComposite::enclosingCanvas(&layer)) {
    const Eigen::Matrix4f world = canvas->worldMatrix().toEigen();
    if (std::abs(world.topLeftCorner<2, 2>().determinant()) > 1e-12f)
      rect = world.inverse() * rect;
  }
  const double across = rect.block<2, 1>(0, 0).norm(),
               down = rect.block<2, 1>(0, 1).norm();
  if (!(size.x() > 0.0f && size.y() > 0.0f && across > 0.0 && down > 0.0) ||
      !std::isfinite(across) || !std::isfinite(down))
    return {};
  double width = pixelsFor(size.x(), across),
         height = pixelsFor(size.y(), down);
  const double fit = std::min({1.0, kLongestSide / width, kLongestSide / height,
                               std::sqrt(kMostPixels / width / height)});
  return {std::max(1, static_cast<int>(std::ceil(width * fit - 1e-3))),
          std::max(1, static_cast<int>(std::ceil(height * fit - 1e-3)))};
}

using Members = std::map<std::string, PhVariant>;

} // namespace

struct PhLottieLayerComponent::Impl {
  PhRef<PhLottieResource> animation;
  // What is played of it, held so that another is told from it.
  std::shared_ptr<const PhLottieResource::File> file;
  PhLottiePlayback playback;
  std::string marker;
  // Its values are never changed in place: whoever read them holds the same.
  PhVariant values{std::make_shared<Members>()};
  bool valuesAreNew = false; // to the animation
  bool playOnStart = true;
  std::optional<double> lastMoment; // PhScene::contentTime

  LottiePicture picture;
  PhVectorRenderer2d renderer;
  PhVectorCanvas2d canvas{1, 1};
  struct Drawn {
    float frame = 0.0f;
    Pixels pixels;
    bool operator==(const Drawn &) const = default;
  };
  std::optional<Drawn> drawn; // what the picture shows
};

PhLottieLayerComponent::PhLottieLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhLottieLayerComponent::~PhLottieLayerComponent() = default;

PhRef<PhLottieResource> PhLottieLayerComponent::animation() const {
  return _impl->animation;
}
void PhLottieLayerComponent::setAnimation(PhRef<PhLottieResource> animation) {
  if (_impl->animation.shared() == animation.shared())
    return;
  _impl->animation = std::move(animation);
  notifyPropertyChanged("animation");
  // What there is to set comes from the file.
  notifyPropertyChanged("parameters");
}

const PhVariant &PhLottieLayerComponent::values() const {
  return _impl->values;
}
void PhLottieLayerComponent::setValues(const PhVariant &values) {
  const auto members = values.getAs<Members>();
  _impl->values =
      PhVariant(std::make_shared<Members>(members ? *members : Members()));
  _impl->valuesAreNew = true;
  notifyPropertyChanged("values");
}
void PhLottieLayerComponent::setValue(const std::string &name,
                                      const PhVariant &value) {
  Members members = *_impl->values.getAs<Members>();
  if (value.isValid() && !value.isNull())
    members[name] = value;
  else
    members.erase(name);
  setValues(PhVariant(std::make_shared<Members>(std::move(members))));
}

PhVariant PhLottieLayerComponent::parameters() const {
  if (const auto file = _impl->animation ? _impl->animation->file() : nullptr)
    return file->parameters();
  return PhVariant(std::make_shared<std::vector<PhVariant>>());
}

const std::string &PhLottieLayerComponent::marker() const {
  return _impl->marker;
}
void PhLottieLayerComponent::setMarker(const std::string &marker) {
  if (_impl->marker == marker)
    return;
  _impl->marker = marker;
  applyMarker();
  _impl->playback.restart();
  for (const char *property : {"marker", "duration", "position"})
    notifyPropertyChanged(property);
}
std::string PhLottieLayerComponent::markerOptions() const {
  std::string options = "\tAll";
  if (_impl->animation)
    for (const std::string &name : _impl->animation->markers())
      options += "\n" + name;
  return options;
}
void PhLottieLayerComponent::applyMarker() {
  std::optional<PhLottiePlayback::Part> part;
  if (_impl->file && !_impl->marker.empty())
    for (const PhLottie::Marker &each : _impl->file->markers())
      if (each.name == _impl->marker)
        part = {each.start, each.duration};
  _impl->playback.setPart(part);
}

bool PhLottieLayerComponent::loop() const { return _impl->playback.loop(); }
void PhLottieLayerComponent::setLoop(bool loop) {
  if (_impl->playback.loop() == loop)
    return;
  _impl->playback.setLoop(loop);
  notifyPropertyChanged("loop");
}

double PhLottieLayerComponent::playbackRate() const {
  return _impl->playback.rate();
}
void PhLottieLayerComponent::setPlaybackRate(double rate) {
  if (_impl->playback.rate() == rate)
    return;
  _impl->playback.setRate(rate);
  notifyPropertyChanged("playbackRate");
}

bool PhLottieLayerComponent::playOnStart() const { return _impl->playOnStart; }
void PhLottieLayerComponent::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

double PhLottieLayerComponent::position() const {
  return _impl->playback.position();
}
double PhLottieLayerComponent::duration() const {
  if (const double played = _impl->playback.duration(); played > 0.0)
    return played;
  return _impl->animation ? _impl->animation->duration() : 0.0;
}

bool PhLottieLayerComponent::isPlaying() const {
  return _impl->playback.isPlaying();
}
void PhLottieLayerComponent::setPlaying(bool playing) {
  playing ? play() : pause();
}
void PhLottieLayerComponent::play() {
  _impl->playback.play();
  notifyPropertyChanged("playing");
}
void PhLottieLayerComponent::pause() {
  _impl->playback.pause();
  notifyPropertyChanged("playing");
}
void PhLottieLayerComponent::stop() {
  _impl->playback.stop();
  notifyPropertyChanged("playing");
  notifyPropertyChanged("position");
}
void PhLottieLayerComponent::seek(double seconds) {
  _impl->playback.seek(seconds);
  notifyPropertyChanged("position");
}

void PhLottieLayerComponent::playMarker(const std::string &marker) {
  setMarker(marker);
  _impl->playback.restart();
  play();
  notifyPropertyChanged("position");
}

PhTransport *PhLottieLayerComponent::transport() { return &_impl->playback; }

PhTextureResource *PhLottieLayerComponent::providedTexture() const {
  return &_impl->picture;
}

PhRectf PhLottieLayerComponent::wholeRect() const {
  const PhGpuTexture *texture = _impl->picture.gpuTexture();
  if (!_impl->file || !texture || !texture->isValid())
    return {0.0f, 0.0f, 1.0f, 1.0f};
  const PhVector2f &size = _impl->file->size();
  return {0.0f, 0.0f, size.x() / static_cast<float>(texture->width()),
          size.y() / static_cast<float>(texture->height())};
}

PhVector2f PhLottieLayerComponent::preferredLayerSize() const {
  return _impl->animation ? _impl->animation->size() : PhVector2f{0.0f, 0.0f};
}

bool PhLottieLayerComponent::hasLiveContent() const {
  return _impl->playback.isLive();
}

void PhLottieLayerComponent::onUpdateContent() {
  auto file = _impl->animation ? _impl->animation->file() : nullptr;
  // One being read again keeps what there was until it is there.
  const bool isComing =
      !file && _impl->animation &&
      _impl->animation->loadStatus() == PhResourceStatus::Loading;
  if (file != _impl->file && !isComing) {
    _impl->file = std::move(file);
    _impl->playback.setAnimation(_impl->file ? _impl->file->open() : nullptr);
    applyMarker();
    _impl->valuesAreNew = true;
    _impl->drawn.reset();
    if (!_impl->file)
      _impl->picture.clear();
    // As long as nobody has chosen another.
    if (auto *node = layer(); node && _impl->file)
      node->setSizeIfUnauthored(_impl->file->size());
    for (const char *property : {"parameters", "duration"})
      notifyPropertyChanged(property);
  }
  const auto *node = layer();
  const PhScene *scene = node ? node->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_impl->lastMoment && !isStarted())
    _impl->playback.advance(now - *_impl->lastMoment);
  _impl->lastMoment = now;
}

// Here rather than with the content: whatever scales the layer has done so by
// now, and one nobody draws costs nothing.
void PhLottieLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  PhLottie *lottie = _impl->playback.animation();
  if (!layer() || !lottie)
    return;
  if (std::exchange(_impl->valuesAreNew, false) &&
      lottie->setValues(*_impl->values.getAs<Members>()))
    _impl->drawn.reset();
  const Impl::Drawn now{_impl->playback.frame(), pixelsOf(*layer())};
  if (now.pixels.width <= 0 || _impl->drawn == now)
    return;
  _impl->drawn.reset();
  PhGpuTexture *target =
      _impl->picture.ensure(now.pixels.width, now.pixels.height);
  if (!target)
    return;
  _impl->canvas.reset(now.pixels.width, now.pixels.height);
  lottie->draw(now.frame, _impl->canvas);
  if (_impl->renderer.draw(cb, _impl->canvas, *target))
    _impl->drawn = now;
}

// No time passes for it while it is not shown.
void PhLottieLayerComponent::onActiveInHierarchyChanged(bool active) {
  PhLayerComponent::onActiveInHierarchyChanged(active);
  _impl->lastMoment.reset();
}

void PhLottieLayerComponent::onRewind() {
  const bool plays =
      _impl->playback.playbackState() == PhPlaybackState::Playing ||
      _impl->playback.playbackState() == PhPlaybackState::Ended;
  if (_impl->playback.playbackState() == PhPlaybackState::Stopped)
    return;
  stop();
  if (plays)
    play();
}

void PhLottieLayerComponent::onUnload() {
  _impl->playback.setAnimation(nullptr);
  _impl->file.reset();
  _impl->drawn.reset();
  _impl->picture.clear();
  _impl->renderer.release();
  PhLayerComponent::onUnload();
}

void PhLottieLayerComponent::onStart() {
  PhLayerComponent::onStart();
  _impl->playback.stop();
  if (_impl->playOnStart)
    play();
}

void PhLottieLayerComponent::onStop() {
  stop();
  PhLayerComponent::onStop();
}

void PhLottieLayerComponent::onUpdate(double deltaTime) {
  PhLayerComponent::onUpdate(deltaTime);
  _impl->playback.advance(deltaTime);
}

PH_REGISTRATION {
  using Lottie = PhLottieLayerComponent;
  PhType<Lottie>("LottieLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Lottie")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::Label, "Lottie")
      .typeMeta(PhMeta::Description,
                "Plays an animation of shapes, sharp at any size.")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .property("animation", &Lottie::animation, &Lottie::setAnimation)
      .meta(PhMeta::Description, "A Lottie file.")
      .method("markerOptions", &Lottie::markerOptions)
      .property("marker", &Lottie::marker, &Lottie::setMarker)
      .meta(PhMeta::OptionsMethod, "markerOptions")
      .meta(PhMeta::Description,
            "Only the part of it that has this name in the file is played, "
            "round and round with Loop on. Position and Duration are then "
            "those of the part.")
      .property("values", &Lottie::values, &Lottie::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "What the file leaves open (its slots), an object by the names it "
            "gives them: a number, a list of them for a point or a colour (as "
            "seen on screen, 0 to 1), or a text. One left out is the file's "
            "own.")
      .readOnlyProperty("parameters", &Lottie::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the file leaves open: a list of {name, type, "
            "description, default}.")
      .property("playing", &Lottie::isPlaying, &Lottie::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether it goes on. Works while the scene is stopped, to try it "
            "out.")
      .property("position", &Lottie::position, &Lottie::seek)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "Which moment is shown. While it does not play, a graph, a fader "
            "or a timeline can lead it.")
      .property("loop", &Lottie::loop, &Lottie::setLoop)
      .meta(PhMeta::Description,
            "Begins again at its end. Off, it stays on its last picture.")
      .property("playbackRate", &Lottie::playbackRate, &Lottie::setPlaybackRate)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast it goes: 0.5 is slow motion, below 0 is backwards.")
      .property("playOnStart", &Lottie::playOnStart, &Lottie::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("duration", &Lottie::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .method("play", &Lottie::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &Lottie::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &Lottie::stop)
      .meta(PhMeta::Description, "Goes back to its first picture.")
      .method("seek", &Lottie::seek)
      .params({"seconds"})
      .meta(PhMeta::Description, "Shows it as it is that long after its start.")
      .method("playMarker", &Lottie::playMarker)
      .params({"marker"})
      .meta(PhMeta::Description,
            "Plays the part of that name from its start; no name is all of "
            "it.")
      .method("setValue", &Lottie::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the file's own again.");
}
