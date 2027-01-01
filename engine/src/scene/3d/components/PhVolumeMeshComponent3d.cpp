#include "scene/3d/components/PhVolumeMeshComponent3d.hpp"

#include "codec/volume/PhVolumeSurfaceReel.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhShowClock.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhVolumeResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhVolumePlayer3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <thread>
#include <utility>

namespace {

using Channels = PhVolumeChannels3d;
using Channel = Channels::Channel;
using Kind = Channel::Kind;

// By what would fall through the ground.
constexpr std::chrono::milliseconds kLongestWait{20000};
constexpr int kLeastCells = 16;
constexpr int kMostCells = 2048;

const Channel *choose(const Channels::Channels &channels,
                      const std::string &name) {
  if (!name.empty())
    return Channels::named(channels, name);
  if (const auto it = std::ranges::find(channels, Kind::Shape, &Channel::kind);
      it != channels.end())
    return &*it;
  if (const auto *smoke = Channels::called(
          channels, {"density", "smoke", "soot", "fog", "cloud"}, false))
    return smoke;
  const auto it = std::ranges::find(channels, Kind::Number, &Channel::kind);
  return it != channels.end() ? &*it : nullptr;
}

} // namespace

struct PhVolumeMeshComponent3d::Impl : PhVolumePlayer3d {
  std::string shape, color;
  float offset = 0.0f;
  float threshold = 0.1f;
  int maxCells = 512;
  float simplify = 0.0f;
  bool playOnStart = true;

  // What the plan was made of.
  std::shared_ptr<const PhVolumeResource::Film> film;
  bool isPlanned = false, plannedZUp = false;
  PhVolumeSurfaceReel reel;
  std::optional<Kind> kind; // of the channel it is of
  std::string nothing;      // why there is nothing to show

  std::shared_ptr<PhMesh3d> made;
  std::optional<size_t> shown; // of the files
  bool isBehind = false;

  size_t count() const { return reel.plan().files.size(); }

  // Whether there is another mesh to show for it.
  bool plan() {
    const auto *resource = source.get();
    const auto now = resource ? resource->film() : nullptr;
    const bool isZUp = resource && resource->isZUp();
    if (isPlanned && now == film && isZUp == plannedZUp)
      return false;
    isPlanned = true;
    plannedZUp = isZUp;
    film = now;
    nothing.clear();
    kind.reset();
    PhVolumeSurfaceReel::Plan next;
    if (film && !film->files.empty()) {
      const auto &channels = film->contents.channels;
      if (const Channel *chosen = choose(channels, shape);
          chosen && chosen->kind != Kind::Color) {
        kind = chosen->kind;
        next.files = film->files;
        next.isZUp = isZUp;
        next.request.channel = chosen->name;
        next.request.level = kind == Kind::Shape ? offset : threshold;
        next.request.maxCells = static_cast<uint32_t>(maxCells);
        next.request.simplify = simplify;
        if (const Channel *tint = Channels::color(channels, color);
            tint && tint->kind == Kind::Color)
          next.request.color = tint->name;
      } else {
        nothing = channels.empty() ? "There is nothing in the file."
                  : !shape.empty() && !chosen
                      ? std::format("The file has no {}.", shape)
                      : "There is no shape in the file, and no smoke.";
      }
    }
    if (next == reel.plan())
      return false;
    const bool isOther = next.files != reel.plan().files || next.files.empty();
    reel.setPlan(std::move(next));
    shown.reset();
    // Of the same files the one before is seen until the new one is there.
    return isOther && std::exchange(made, nullptr) != nullptr;
  }

  bool isThere(size_t index) const {
    return reel.findFrame(index) || reel.isBroken(index);
  }

  // The mesh of this moment, once it has been made; whether it is another.
  bool show() {
    bool isOther = plan();
    if (count() == 0) {
      isBehind = false;
      return isOther;
    }
    const size_t index = frameOf(count());
    auto frame = reel.frame(index, rate() < 0.0, loop() && isPlaying());
    if (!frame && PhShowClock::isDriven() && !reel.isBroken(index)) {
      PhShowClock::waitUntil(film->files[index],
                             [&] { return isThere(index); });
      frame = reel.findFrame(index);
    }
    isBehind = !frame && !reel.isBroken(index);
    if (frame && shown != index) {
      shown = index;
      isOther = made != frame || isOther;
      made = frame;
    }
    return isOther;
  }

  PhDiagnostic said() const {
    const auto *resource = source.get();
    if (!resource)
      return PhDiagnostic::info(
          "Name a volume to show: a .vdb among the project's assets.");
    if (count() == 0) {
      const std::string problem = resource->problem();
      if (!nothing.empty())
        return PhDiagnostic::warning(nothing);
      if (!problem.empty())
        return PhDiagnostic::error(problem);
      return PhDiagnostic::info(
          resource->loadStatus() == PhResourceStatus::Loading ||
                  resource->loadStatus() == PhResourceStatus::Unloaded
              ? "Reading the file"
              : "There is nothing in the file.");
    }
    const size_t index = frameOf(count());
    if (reel.isBroken(index))
      return PhDiagnostic::error(reel.error());
    if (isBehind && isPlaying() && shown)
      return PhDiagnostic::warning(
          "The meshes are made more slowly than they play: frames are left out "
          "until they have been made once. A movie render waits for each.");
    // The one before is still what is seen.
    if (isBehind)
      return PhDiagnostic::info("Making the mesh");
    const std::string frame =
        count() > 1 ? std::format("Frame {} of {}: ", index + 1, count()) : "";
    if (!made || !made->isValid())
      return count() > 1
                 ? PhDiagnostic::ok(frame + "there is nothing in it.")
                 : PhDiagnostic::warning(
                       kind == Kind::Number
                           ? "Nowhere is there as much as the Threshold."
                           : "There is no surface in it.");
    return PhDiagnostic::ok(
        std::format("{}{} triangles.", frame, made->indexCount() / 3));
  }

  void letGo() {
    reel.release();
    made.reset();
    shown.reset();
    isBehind = false;
  }
};

PhVolumeMeshComponent3d::PhVolumeMeshComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhVolumeMeshComponent3d::~PhVolumeMeshComponent3d() = default;

PhRef<PhVolumeResource> PhVolumeMeshComponent3d::volume() const {
  return _impl->source;
}
void PhVolumeMeshComponent3d::setVolume(PhRef<PhVolumeResource> volume) {
  if (_impl->source.shared() == volume.shared())
    return;
  _impl->source = std::move(volume);
  _impl->isPlanned = false;
  notifyPropertyChanged("volume");
}

const std::string &PhVolumeMeshComponent3d::shape() const {
  return _impl->shape;
}
void PhVolumeMeshComponent3d::setShape(const std::string &name) {
  _impl->isPlanned = false;
  change(_impl->shape, name, "shape");
}
std::string PhVolumeMeshComponent3d::shapeOptions() const {
  return Channels::options(_impl->source.get(), false);
}
bool PhVolumeMeshComponent3d::isOfShape() const {
  return _impl->kind != Kind::Number;
}
bool PhVolumeMeshComponent3d::isOfSmoke() const {
  return _impl->kind == Kind::Number;
}
float PhVolumeMeshComponent3d::offset() const { return _impl->offset; }
void PhVolumeMeshComponent3d::setOffset(float metres) {
  _impl->isPlanned = false;
  change(_impl->offset, std::isfinite(metres) ? metres : 0.0f, "offset");
}
float PhVolumeMeshComponent3d::threshold() const { return _impl->threshold; }
void PhVolumeMeshComponent3d::setThreshold(float amount) {
  _impl->isPlanned = false;
  change(_impl->threshold, std::max(amount, 1e-6f), "threshold");
}
const std::string &PhVolumeMeshComponent3d::color() const {
  return _impl->color;
}
void PhVolumeMeshComponent3d::setColor(const std::string &name) {
  _impl->isPlanned = false;
  change(_impl->color, name, "color");
}
std::string PhVolumeMeshComponent3d::colorOptions() const {
  return Channels::options(_impl->source.get(), true);
}
int PhVolumeMeshComponent3d::maxCells() const { return _impl->maxCells; }
void PhVolumeMeshComponent3d::setMaxCells(int cells) {
  _impl->isPlanned = false;
  change(_impl->maxCells, std::clamp(cells, kLeastCells, kMostCells),
         "maxCells");
}
float PhVolumeMeshComponent3d::simplify() const { return _impl->simplify; }
void PhVolumeMeshComponent3d::setSimplify(float amount) {
  _impl->isPlanned = false;
  change(_impl->simplify, std::clamp(amount, 0.0f, 1.0f), "simplify");
}

double PhVolumeMeshComponent3d::playbackRate() const { return _impl->rate(); }
void PhVolumeMeshComponent3d::setPlaybackRate(double rate) {
  if (_impl->rate() == rate)
    return;
  _impl->setRate(rate);
  notifyPropertyChanged("playbackRate");
}
bool PhVolumeMeshComponent3d::loop() const { return _impl->loop(); }
void PhVolumeMeshComponent3d::setLoop(bool loop) {
  if (_impl->loop() == loop)
    return;
  _impl->setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhVolumeMeshComponent3d::playOnStart() const { return _impl->playOnStart; }
void PhVolumeMeshComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhVolumeMeshComponent3d::isPlaying() const { return _impl->isPlaying(); }
void PhVolumeMeshComponent3d::setPlaying(bool playing) {
  playing ? play() : pause();
}
double PhVolumeMeshComponent3d::position() const { return _impl->position(); }
double PhVolumeMeshComponent3d::duration() const { return _impl->duration(); }
void PhVolumeMeshComponent3d::play() {
  _impl->play();
  notifyPropertyChanged("playing");
}
void PhVolumeMeshComponent3d::pause() {
  _impl->pause();
  notifyPropertyChanged("playing");
}
void PhVolumeMeshComponent3d::stop() {
  _impl->stop();
  notifyPropertyChanged("playing");
}
void PhVolumeMeshComponent3d::seek(double seconds) {
  _impl->seek(seconds);
  notifyPropertyChanged("position");
}

PhTransport *PhVolumeMeshComponent3d::transport() { return _impl.get(); }

void PhVolumeMeshComponent3d::onStart() {
  PhMeshModifierComponent3d::onStart();
  _impl->stop();
  if (_impl->playOnStart)
    play();
}

void PhVolumeMeshComponent3d::onStop() {
  stop();
  PhMeshModifierComponent3d::onStop();
}

void PhVolumeMeshComponent3d::onUpdate(double deltaTime) {
  PhMeshModifierComponent3d::onUpdate(deltaTime);
  _impl->advance(deltaTime);
}

// No time passes for it while it is not shown, and it holds on to nothing.
void PhVolumeMeshComponent3d::onActiveInHierarchyChanged(bool active) {
  PhMeshModifierComponent3d::onActiveInHierarchyChanged(active);
  _impl->standStill();
  if (!active)
    _impl->letGo();
}

void PhVolumeMeshComponent3d::onUnload() {
  _impl->letGo();
  PhMeshModifierComponent3d::onUnload();
}

bool PhVolumeMeshComponent3d::hasLiveContent() const {
  const auto *resource = _impl->source.get();
  return _impl->isBehind || _impl->isPlaying() ||
         (resource && resource->film() != _impl->film);
}

void PhVolumeMeshComponent3d::onUpdateContent() {
  PhMeshModifierComponent3d::onUpdateContent();
  if (const PhScene *scene = node() ? node()->scene() : nullptr)
    _impl->follow(*scene, isStarted());
}

bool PhVolumeMeshComponent3d::lookAround() {
  const auto before = _impl->kind;
  const bool isOther = _impl->show();
  if (before != _impl->kind)
    notifyPropertyChanged("isOfShape");
  report(_impl->said());
  return isOther;
}

PhMeshModifierComponent3d::Mesh PhVolumeMeshComponent3d::modify(const Mesh &) {
  return _impl->made;
}

bool PhVolumeMeshComponent3d::waitForFirst() {
  Impl &impl = *_impl;
  if (impl.made || !impl.isBehind)
    return false;
  const size_t index = impl.frameOf(impl.count());
  const auto until = std::chrono::steady_clock::now() + kLongestWait;
  while (!impl.isThere(index) && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return true;
}

PH_REGISTRATION {
  using C = PhVolumeMeshComponent3d;
  PhType<C>("VolumeMeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Volume Mesh")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Volume Mesh")
      .typeMeta(PhMeta::Description,
                "The surface of a shape made in Houdini, Blender or another "
                "program (a .vdb), such as a liquid, as the mesh of its node. "
                "Of smoke, where it is as thick as the Threshold.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for it. Works while the scene is stopped, to "
            "try it out.")
      .property("volume", &C::volume, &C::setVolume)
      .meta(PhMeta::Description,
            "The .vdb to show, or the first of several that are numbered.")
      .property("shape", &C::shape, &C::setShape)
      .meta(PhMeta::OptionsMethod, "shapeOptions")
      .meta(PhMeta::Description,
            "Which part of the file it is the surface of. Auto takes the "
            "first shape, or the smoke where there is none.")
      .method("shapeOptions", &C::shapeOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("isOfShape", &C::isOfShape)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("isOfSmoke", &C::isOfSmoke)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("offset", &C::offset, &C::setOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "isOfShape")
      .meta(PhMeta::Description,
            "How far outside of the shape the surface is; below 0 inside. A "
            "file mostly tells no more than three of its cells either way.")
      .property("threshold", &C::threshold, &C::setThreshold)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "isOfSmoke")
      .meta(PhMeta::Description,
            "How thick the smoke is where the surface goes.")
      .property("color", &C::color, &C::setColor)
      .meta(PhMeta::OptionsMethod, "colorOptions")
      .meta(PhMeta::Description,
            "Which part of the file colours it. Auto takes the one called Cd "
            "or color.")
      .method("colorOptions", &C::colorOptions)
      .meta(PhMeta::ReadOnly)
      .property("maxCells", &C::maxCells, &C::setMaxCells)
      .meta(PhMeta::Min, kLeastCells)
      .meta(PhMeta::Max, kMostCells)
      .meta(PhMeta::Step, 8)
      .meta(PhMeta::Description,
            "How many cells there are along the longest side, at most: a finer "
            "file is made coarser. Half as many are a quarter of the "
            "triangles.")
      .property("simplify", &C::simplify, &C::setSimplify)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Makes do with fewer triangles where the surface is nearly flat.")
      .property("playbackRate", &C::playbackRate, &C::setPlaybackRate)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast its frames go by: 0.5 is slow motion, below 0 it goes "
            "backwards.")
      .property("loop", &C::loop, &C::setLoop)
      .meta(PhMeta::Description, "Begins again after the last frame.")
      .property("playOnStart", &C::playOnStart, &C::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &C::position)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How far it has been played.")
      .readOnlyProperty("duration", &C::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long all of its frames take.")
      .method("play", &C::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &C::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &C::stop)
      .meta(PhMeta::Description, "Goes back to the first frame.")
      .method("seek", &C::seek)
      .params({"seconds"})
      .meta(PhMeta::Description, "Shows it as it is at that moment.");
}
