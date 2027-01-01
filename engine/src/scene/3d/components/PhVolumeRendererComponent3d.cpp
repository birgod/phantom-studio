#include "scene/3d/components/PhVolumeRendererComponent3d.hpp"

#include "core/PhShowClock.hpp"
#include "core/PhString.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSmokeRecord.hpp"
#include "render/PhVolumeReel.hpp"
#include "resource/3d/PhVolumeResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhVolumeLookProperties3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>

namespace {

using Channel = PhVolumeContents::Channel;
using Kind = Channel::Kind;
constexpr uint32_t kBlock = PhVolumeCells::BlockSide;

// What programs call them, the likeliest first.
constexpr std::initializer_list<std::string_view> kDensityNames = {
    "density", "smoke", "soot", "fog", "cloud"};
constexpr std::initializer_list<std::string_view> kHeatNames = {
    "flame", "flames", "fire", "heat", "temperature", "temp", "burn"};
constexpr std::initializer_list<std::string_view> kColorNames = {
    "cd", "color", "colour", "albedo", "rgb"};

const Channel *named(const std::vector<Channel> &channels,
                     std::string_view name) {
  const auto it = std::ranges::find(channels, name, &Channel::name);
  return it != channels.end() ? &*it : nullptr;
}

const Channel *called(const std::vector<Channel> &channels,
                      std::initializer_list<std::string_view> names,
                      bool isColor) {
  for (const std::string_view name : names)
    for (const Channel &channel : channels)
      if ((channel.kind == Kind::Color) == isColor &&
          PhString::toLower(channel.name) == name)
        return &channel;
  return nullptr;
}

// Which channels are shown as what. Null for none.
struct Chosen {
  const Channel *density = nullptr, *heat = nullptr, *color = nullptr;
};

Chosen choose(const std::vector<Channel> &channels, const std::string &density,
              const std::string &heat, const std::string &color) {
  Chosen chosen;
  chosen.heat = heat.empty() ? called(channels, kHeatNames, false)
                             : named(channels, heat);
  chosen.color = color.empty() ? called(channels, kColorNames, true)
                               : named(channels, color);
  if (!density.empty()) {
    chosen.density = named(channels, density);
  } else {
    chosen.density = called(channels, kDensityNames, false);
    // Else the first that is none of the others.
    for (const Channel &channel : channels)
      if (!chosen.density && channel.kind != Kind::Color &&
          &channel != chosen.heat)
        chosen.density = &channel;
  }
  return chosen;
}

std::string optionsOf(const std::vector<Channel> &channels, bool isColor) {
  std::string options = "\tAuto";
  for (const Channel &channel : channels)
    if ((channel.kind == Kind::Color) == isColor)
      options += "\n" + channel.name;
  return options;
}

} // namespace

struct PhVolumeRendererComponent3d::Impl : PhTransport {
  PhVolumeRendererComponent3d &self;
  PhRef<PhVolumeResource> source;
  std::string density, heat, color;
  float heatScale = 1.0f;
  int maxCells = static_cast<int>(PhVolumeSolver::MaxCells);
  bool playOnStart = true;
  PhStatus status;

  // ── What there is ─────────────────────────────────────────────────────────
  // What `plan` was made of.
  std::shared_ptr<const PhVolumeResource::Film> film;
  bool isPlanned = false, plannedZUp = false;
  PhVolumeReel reel;
  PhMatrix4f box = PhMatrix4f::Identity(); // its frame, in the node's
  PhVector3f size = PhVector3f::Zero();
  float fileCell = 0.0f;
  bool hasHeat = false;
  std::string nothing; // why there is nothing to show
  PhRecordedSmoke smoke;
  std::optional<size_t> shown; // of the files
  float warmest = 0.0f;        // of that one
  bool isBehind = false;

  // ── Playing ───────────────────────────────────────────────────────────────
  PhPlaybackState state = PhPlaybackState::Stopped;
  double at = 0.0;
  double speed = 1.0;
  bool loops = true;
  std::optional<double> lastMoment; // PhScene::contentTime

  explicit Impl(PhVolumeRendererComponent3d &owner) : self(owner) {}

  size_t count() const { return reel.plan().files.size(); }
  double frameRate() const {
    const auto *resource = source.get();
    return resource ? resource->frameRate() : 24.0;
  }
  size_t frameNow() const {
    const size_t frames = count();
    if (frames == 0)
      return 0;
    // A moment that is a frame's own but for its rounding is that frame.
    const double frame = std::floor(at * frameRate() + 1e-4);
    return std::min(static_cast<size_t>(std::max(frame, 0.0)), frames - 1);
  }

  void advance(double seconds) {
    const double length = duration();
    if (state != PhPlaybackState::Playing || !(length > 0.0))
      return;
    at += seconds * speed;
    if (at >= 0.0 && at < length)
      return;
    if (loops) {
      at = std::fmod(at, length);
      if (at < 0.0)
        at += length;
    } else {
      at = at < 0.0 ? 0.0 : length;
      state = PhPlaybackState::Ended;
    }
  }

  void replan() {
    isPlanned = false;
    self.notifyPropertyChanged("status");
  }

  // Which part of the files to read, and how finely.
  void plan() {
    const auto *resource = source.get();
    const auto now = resource ? resource->film() : nullptr;
    const bool isZUp = resource && resource->isZUp();
    if (isPlanned && now == film && isZUp == plannedZUp)
      return;
    isPlanned = true;
    plannedZUp = isZUp;
    film = now;
    nothing.clear();
    size = PhVector3f::Zero();
    PhVolumeReel::Plan next;
    const auto set = [&] {
      if (next != reel.plan() || next.files.empty()) {
        reel.setPlan(std::move(next));
        smoke.release();
        shown.reset();
      }
    };
    if (!film || film->files.empty())
      return set();
    const auto &channels = film->contents.channels;
    const Chosen chosen = choose(channels, density, heat, color);
    const auto isThere = [](const Channel *channel) {
      return channel && channel->box.isValid() && channel->cellSize > 0.0f;
    };
    if (!isThere(chosen.density) && !isThere(chosen.heat)) {
      nothing = channels.empty() ? "There is nothing in the file."
                : !density.empty() && !chosen.density
                    ? std::format("The file has no {}.", density)
                    : "What is to be seen of the file is empty.";
      return set();
    }
    // Both boxes, in whole cells of the finer one's.
    const Channel &finest =
        isThere(chosen.density) ? *chosen.density : *chosen.heat;
    fileCell = finest.cellSize;
    PhAABB all = finest.box;
    if (isThere(chosen.heat)) {
      all.expand(chosen.heat->box.min);
      all.expand(chosen.heat->box.max);
    }
    std::array<double, 3> cells{};
    PhVector3f corner;
    for (int i = 0; i < 3; ++i) {
      const double before =
          std::ceil((double(finest.box.min[i]) - all.min[i]) / fileCell - 0.01);
      corner[i] = static_cast<float>(finest.box.min[i] - before * fileCell);
      cells[static_cast<size_t>(i)] = std::max(
          std::ceil((double(all.max[i]) - corner[i]) / fileCell - 0.01), 1.0);
    }
    // As many of the file's to one of these as it takes, whole ones: what is
    // there is their mean. Of a little too many that would leave half, and they
    // are taken from in between instead.
    const double over = std::ranges::max(cells) / maxCells;
    const double most = over > 1.0 && over < 1.5 ? over : std::ceil(over);
    PhVolumeRequest &request = next.request;
    request.corner = corner;
    request.cellSize = static_cast<float>(fileCell * most);
    for (size_t i = 0; i < 3; ++i)
      request.blocks[i] =
          static_cast<uint32_t>(std::ceil(cells[i] / most / kBlock - 1e-6));
    if (isThere(chosen.density))
      request.density = chosen.density->name;
    if (isThere(chosen.heat))
      request.heat = chosen.heat->name;
    if (isThere(chosen.color))
      request.color = chosen.color->name;
    hasHeat = !request.heat.empty();
    next.files = film->files;
    next.up =
        isZUp ? PhVector3f(0.0f, 0.0f, 1.0f) : PhVector3f(0.0f, 1.0f, 0.0f);
    size = next.grid().size();

    Eigen::Matrix4f turn = Eigen::Matrix4f::Identity();
    if (isZUp) // x, z, -y
      turn.topLeftCorner<3, 3>() << 1, 0, 0, 0, 0, 1, 0, -1, 0;
    Eigen::Matrix4f middle = Eigen::Matrix4f::Identity();
    middle.topRightCorner<3, 1>() = corner.toEigen() + size.toEigen() * 0.5f;
    box = PhMatrix4f(Eigen::Matrix4f(turn * middle));
    set();
  }

  // The frame of this moment, once it has been read.
  void show() {
    plan();
    if (count() == 0) {
      isBehind = false;
      return;
    }
    const size_t index = frameNow();
    const bool plays = state == PhPlaybackState::Playing;
    const auto ask = [&] {
      return reel.frame(index, speed < 0.0, loops && plays);
    };
    auto frame = ask();
    if (!frame && PhShowClock::isDriven() && !reel.isBroken(index)) {
      const auto isThere = [&] {
        return reel.findFrame(index) || reel.isBroken(index);
      };
      PhShowClock::waitUntil(film->files[index], isThere);
      frame = reel.findFrame(index);
    }
    isBehind = !frame && !reel.isBroken(index);
    if (frame && shown != index && smoke.show(frame->bytes)) {
      shown = index;
      warmest = frame->warmest;
    }
  }

  void tell() {
    const auto *resource = source.get();
    if (!resource) {
      status.info("Name a volume to show: a .vdb among the project's assets.");
      return;
    }
    if (count() == 0) {
      const std::string problem = resource->problem();
      if (!nothing.empty())
        status.warning(nothing);
      else if (!problem.empty())
        status.error(problem);
      else if (resource->loadStatus() == PhResourceStatus::Loading ||
               resource->loadStatus() == PhResourceStatus::Unloaded)
        status.info("Reading the file");
      else
        status.info("There is nothing in the file.");
      return;
    }
    const size_t index = frameNow();
    if (reel.isBroken(index)) {
      status.error(reel.error());
      return;
    }
    const size_t frames = count();
    if (isBehind && !shown) {
      status.info("Reading the file");
      return;
    }
    if (isBehind && state == PhPlaybackState::Playing) {
      status.warning("The files are read more slowly than they play: frames "
                     "are left out until they have been read once. A movie "
                     "render waits for each.");
      return;
    }
    // The one before is still what is seen.
    if (isBehind) {
      status.info(std::format("Reading frame {} of {}", index + 1, frames));
      return;
    }
    const auto &cells = smoke.grid().smoke;
    const float cell = reel.plan().request.cellSize;
    std::string said = std::format("{} x {} x {} cells of {:.3g} m", cells[0],
                                   cells[1], cells[2], cell);
    if (cell > fileCell * 1.01f)
      said += std::format(", of {:.3g} m in the file", fileCell);
    if (hasHeat)
      said += std::format(". Its warmth goes up to {:.3g}", warmest);
    if (frames > 1)
      said = std::format("Frame {} of {}: {}", index + 1, frames, said);
    status.ok(said);
  }

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override {
    if (state == PhPlaybackState::Ended)
      at = speed < 0.0 ? duration() : 0.0;
    state = PhPlaybackState::Playing;
  }
  void pause() override {
    if (state == PhPlaybackState::Playing)
      state = PhPlaybackState::Paused;
  }
  void stop() override {
    state = PhPlaybackState::Stopped;
    at = 0.0;
  }
  void seek(double seconds) override {
    at = std::max(seconds, 0.0);
    if (const double length = duration(); length > 0.0)
      at = std::min(at, length);
    if (state == PhPlaybackState::Stopped || state == PhPlaybackState::Ended)
      state = PhPlaybackState::Paused;
  }
  PhPlaybackState playbackState() const override { return state; }
  double position() const override { return at; }
  double duration() const override {
    const auto *resource = source.get();
    return resource ? resource->duration() : 0.0;
  }
  void setLoop(bool loop) override { loops = loop; }
  bool loop() const override { return loops; }
  void setRate(double rate) override { speed = std::isfinite(rate) ? rate : 1; }
  double rate() const override { return speed; }
  // It makes no sound.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
};

PhVolumeRendererComponent3d::PhVolumeRendererComponent3d()
    : _impl(std::make_unique<Impl>(*this)) {
  _impl->status.setOwner(this);
  // Files are finer than what is worked out here.
  _steps = 256;
}
PhVolumeRendererComponent3d::~PhVolumeRendererComponent3d() = default;

PhRef<PhVolumeResource> PhVolumeRendererComponent3d::volume() const {
  return _impl->source;
}
void PhVolumeRendererComponent3d::setVolume(PhRef<PhVolumeResource> volume) {
  if (_impl->source.shared() == volume.shared())
    return;
  _impl->source = std::move(volume);
  _impl->replan();
  notifyPropertyChanged("volume");
}

const std::string &PhVolumeRendererComponent3d::density() const {
  return _impl->density;
}
void PhVolumeRendererComponent3d::setDensity(const std::string &name) {
  set(_impl->density, name, "density");
  _impl->replan();
}
const std::string &PhVolumeRendererComponent3d::heat() const {
  return _impl->heat;
}
void PhVolumeRendererComponent3d::setHeat(const std::string &name) {
  set(_impl->heat, name, "heat");
  _impl->replan();
}
const std::string &PhVolumeRendererComponent3d::color() const {
  return _impl->color;
}
void PhVolumeRendererComponent3d::setColor(const std::string &name) {
  set(_impl->color, name, "color");
  _impl->replan();
}

std::string PhVolumeRendererComponent3d::densityOptions() const {
  const auto *resource = _impl->source.get();
  return optionsOf(resource ? resource->film()->contents.channels
                            : std::vector<Channel>(),
                   false);
}
std::string PhVolumeRendererComponent3d::heatOptions() const {
  return densityOptions();
}
std::string PhVolumeRendererComponent3d::colorOptions() const {
  const auto *resource = _impl->source.get();
  return optionsOf(resource ? resource->film()->contents.channels
                            : std::vector<Channel>(),
                   true);
}

float PhVolumeRendererComponent3d::heatScale() const {
  return _impl->heatScale;
}
void PhVolumeRendererComponent3d::setHeatScale(float scale) {
  set(_impl->heatScale, std::max(scale, 0.0f), "heatScale");
}
int PhVolumeRendererComponent3d::maxCells() const { return _impl->maxCells; }
void PhVolumeRendererComponent3d::setMaxCells(int cells) {
  const int side = static_cast<int>(kBlock);
  set(_impl->maxCells,
      std::clamp((cells + side / 2) / side * side, 2 * side,
                 static_cast<int>(PhSmokeRecord::MaxCells)),
      "maxCells");
  _impl->replan();
}

double PhVolumeRendererComponent3d::playbackRate() const {
  return _impl->speed;
}
void PhVolumeRendererComponent3d::setPlaybackRate(double rate) {
  if (_impl->speed == rate)
    return;
  _impl->setRate(rate);
  notifyPropertyChanged("playbackRate");
}
bool PhVolumeRendererComponent3d::loop() const { return _impl->loops; }
void PhVolumeRendererComponent3d::setLoop(bool loop) {
  set(_impl->loops, loop, "loop");
}
bool PhVolumeRendererComponent3d::playOnStart() const {
  return _impl->playOnStart;
}
void PhVolumeRendererComponent3d::setPlayOnStart(bool playOnStart) {
  set(_impl->playOnStart, playOnStart, "playOnStart");
}
bool PhVolumeRendererComponent3d::isPlaying() const {
  return _impl->isPlaying();
}
void PhVolumeRendererComponent3d::setPlaying(bool playing) {
  playing ? play() : pause();
}
double PhVolumeRendererComponent3d::position() const { return _impl->at; }
double PhVolumeRendererComponent3d::duration() const {
  return _impl->duration();
}
void PhVolumeRendererComponent3d::play() {
  _impl->play();
  notifyPropertyChanged("playing");
}
void PhVolumeRendererComponent3d::pause() {
  _impl->pause();
  notifyPropertyChanged("playing");
}
void PhVolumeRendererComponent3d::stop() {
  _impl->stop();
  notifyPropertyChanged("playing");
}
void PhVolumeRendererComponent3d::seek(double seconds) {
  _impl->seek(seconds);
  notifyPropertyChanged("position");
}
PhDiagnostic PhVolumeRendererComponent3d::status() const {
  return _impl->status.get();
}

PhTransport *PhVolumeRendererComponent3d::transport() { return _impl.get(); }

void PhVolumeRendererComponent3d::onStart() {
  PhDrawnVolume3d::onStart();
  _impl->stop();
  if (_impl->playOnStart)
    play();
}

void PhVolumeRendererComponent3d::onStop() {
  stop();
  PhDrawnVolume3d::onStop();
}

void PhVolumeRendererComponent3d::onUpdate(double deltaTime) {
  PhDrawnVolume3d::onUpdate(deltaTime);
  _impl->advance(deltaTime);
}

// No time passes for it while it is not shown, and it holds on to nothing.
void PhVolumeRendererComponent3d::onActiveInHierarchyChanged(bool active) {
  PhDrawnVolume3d::onActiveInHierarchyChanged(active);
  _impl->lastMoment.reset();
  if (active)
    return;
  _impl->reel.release();
  _impl->smoke.release();
  _impl->shown.reset();
  releaseLight();
}

bool PhVolumeRendererComponent3d::hasLiveContent() const {
  const auto *resource = _impl->source.get();
  return _impl->isBehind || _impl->isPlaying() ||
         (resource && resource->film() != _impl->film);
}

void PhVolumeRendererComponent3d::onUpdateContent() {
  PhDrawnVolume3d::onUpdateContent();
  const PhScene *scene = node() ? node()->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_impl->lastMoment && !isStarted())
    _impl->advance(now - *_impl->lastMoment);
  _impl->lastMoment = now;
}

void PhVolumeRendererComponent3d::lateUpdateContent() {
  PhDrawnVolume3d::lateUpdateContent();
  _impl->show();
  _impl->tell();
}

PhGpuTexture *PhVolumeRendererComponent3d::shownSmoke() const {
  return _impl->shown ? _impl->smoke.smoke() : nullptr;
}

PhMatrix4f PhVolumeRendererComponent3d::boxMatrix() const {
  return node() ? PhMatrix4f(Eigen::Matrix4f(node()->worldMatrix().toEigen() *
                                             _impl->box.toEigen()))
                : _impl->box;
}
PhVector3f PhVolumeRendererComponent3d::boxSize() const { return _impl->size; }

PhVolumeDraw PhVolumeRendererComponent3d::drawnBox() const {
  const auto &grid = _impl->smoke.grid();
  PhVolumeDraw draw;
  draw.world = boxMatrix();
  draw.size = grid.size();
  draw.cellSize = grid.flowCell / float(grid.ratio);
  draw.look = look();
  // Warmer by so much is the same as glowing from so much less on.
  if (_impl->heatScale > 0.0f)
    draw.look.flameHeat =
        PhVector2f(draw.look.flameHeat.toEigen() / _impl->heatScale);
  else
    draw.look.flame = 0.0f;
  draw.edgeSoftness = _edgeSoftness;
  draw.drift = PhVector3f(_impl->smoke.up().toEigen() *
                          float(position() * draw.look.detailSpeed));
  draw.flow = _impl->hasHeat ? _impl->smoke.flow() : nullptr;
  draw.flowCells = grid.flow;
  draw.gaps = _impl->smoke.gaps();
  draw.gapBlock = _impl->smoke.gapBlock();
  draw.steps = _steps;
  return draw;
}

PH_REGISTRATION {
  using C = PhVolumeRendererComponent3d;
  PhType<C> type("VolumeRendererComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhDrawnVolume3d>()
      .typeMeta(PhMeta::NodePreset, "Volume")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Shows smoke, a fire or a cloud made in Houdini, Blender or "
                "another program (a .vdb) where its node is.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for it. Works while the scene is stopped, to "
            "try it out.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "What it shows, or why it does not.")
      .property("volume", &C::volume, &C::setVolume)
      .meta(PhMeta::Description,
            "The .vdb to show, or the first of several that are numbered.")
      .property("density", &C::density, &C::setDensity)
      .meta(PhMeta::OptionsMethod, "densityOptions")
      .meta(PhMeta::Description,
            "Which part of the file says how thick it is. Auto takes the one "
            "called density, or the first there is.")
      .method("densityOptions", &C::densityOptions)
      .meta(PhMeta::ReadOnly)
      .property("heat", &C::heat, &C::setHeat)
      .meta(PhMeta::OptionsMethod, "heatOptions")
      .meta(PhMeta::Description,
            "Which part says how warm it is, for the flame of its material. "
            "Auto takes the one called flame, heat or temperature.")
      .method("heatOptions", &C::heatOptions)
      .meta(PhMeta::ReadOnly)
      .property("color", &C::color, &C::setColor)
      .meta(PhMeta::OptionsMethod, "colorOptions")
      .meta(PhMeta::Description,
            "Which part is its colour. Auto takes the one called Cd or "
            "color.")
      .method("colorOptions", &C::colorOptions)
      .meta(PhMeta::ReadOnly)
      .property("heatScale", &C::heatScale, &C::setHeatScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "What multiplies the warmth. A material glows most at 1: for a "
            "file in kelvins 0.0005 is a beginning.")
      .property("maxCells", &C::maxCells, &C::setMaxCells)
      .meta(PhMeta::Min, 16)
      .meta(PhMeta::Max, static_cast<double>(PhSmokeRecord::MaxCells))
      .meta(PhMeta::Step, 8)
      .meta(PhMeta::Description,
            "How many cells there are along the longest side, at most: a finer "
            "file is made coarser. Twice as many are eight times the memory "
            "of the GPU, 1 GB at 512.");
  phAddVolumeLook(type);
  type.property("playbackRate", &C::playbackRate, &C::setPlaybackRate)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast its frames go by: 0.5 is slow motion, below 0 it goes "
            "backwards.")
      .property("loop", &C::loop, &C::setLoop)
      .meta(PhMeta::Description, "Begins again after the last frame.")
      .property("playOnStart", &C::playOnStart, &C::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &C::position)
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
