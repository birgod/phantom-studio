#include "scene/3d/components/physics/PhSimulationCacheComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "core/PhRef.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransport.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "serialization/PhFrameCache.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Mode = PhSimulationCacheMode;
using Cache = PhSimulationCacheComponent3d;

constexpr double kBefore = 1e-6;

struct Found {
  PhComponent3d *component = nullptr;
  PhCachedSimulation3d *simulation = nullptr;
  std::string name; // from the cache's node down
};

std::string sizeText(uint64_t bytes) {
  const double mega = double(bytes) / 1e6;
  return mega >= 1000.0  ? std::format("{:.2f} GB", mega / 1000.0)
         : mega >= 100.0 ? std::format("{:.0f} MB", mega)
                         : std::format("{:.1f} MB", mega);
}

} // namespace

struct PhSimulationCacheComponent3d::Impl : PhTransport {
  explicit Impl(PhSimulationCacheComponent3d &owner) : self(owner) {}

  PhSimulationCacheComponent3d &self;
  Mode mode = Mode::Live;
  std::string path;
  float frameRate = 60.0f;
  float length = 0.0f;
  bool keepsPace = false;
  bool playOnStart = true;
  PhStatus status;

  // ── What is under the node ───────────────────────────────────────────────
  std::vector<Found> found;
  std::optional<std::pair<uint64_t, uint64_t>> foundAt;

  // True when it was looked for anew.
  bool find() {
    const PhNode3d *root = self.node();
    const PhScene *scene = root ? root->scene() : nullptr;
    if (!scene) {
      found.clear();
      foundAt.reset();
      return true;
    }
    const std::pair at(scene->treeRevision(), scene->stateRevision());
    if (foundAt == at)
      return false;
    foundAt = at;
    found.clear();
    walk(*root, "");
    return true;
  }

  void walk(const PhNode3d &node, const std::string &name) {
    if (!node.isActiveInHierarchy())
      return;
    const auto components = node.getComponents<PhComponent3d>();
    if (std::ranges::any_of(components, [&](PhComponent3d *each) {
          const auto *other = dynamic_cast<const Cache *>(each);
          return other && other != &self && other->isEnabled() &&
                 other->mode() != Mode::Live;
        }))
      return;
    for (PhComponent3d *each : components)
      if (auto *simulation = dynamic_cast<PhCachedSimulation3d *>(each);
          simulation && each->isEnabled() &&
          !each->hasFlag(PhComponentFlag::EditorOnly))
        found.push_back({each, simulation, name});
    for (const PhNode3d *child : node.children())
      walk(*child, name + "/" + child->name());
  }

  // Where all of it is written down from, and put back to: the cache's node,
  // but one that is a body itself where it was when the scene began. By its own
  // place it would never move.
  PhMatrix4f begunAt = PhMatrix4f::Identity();
  PhMatrix4f place() const {
    const PhNode3d &node = *self.node();
    const auto *body = node.getEnabledComponent<PhRigidBodyComponent3d>();
    if (!body || body->motionType() != PhPhysicsBodyMotion::Dynamic ||
        node.getEnabledComponent<PhCopyBodiesComponent3d>())
      return node.worldMatrix();
    const auto *parent = node.parent();
    return parent ? parent->worldMatrix() * begunAt : begunAt;
  }

  // ── Recording ────────────────────────────────────────────────────────────
  std::unique_ptr<PhFrameCacheWriter> writer;
  std::unordered_map<uint64_t, size_t> trackOf; // PhObject::serial
  double elapsed = 0.0;
  double due = 0.0;
  double recorded = 0.0; // the moment of the last frame
  std::optional<double> begun;
  std::optional<double> taken; // `elapsed`, as last looked at
  bool isOver = false;
  bool isWhole = false;
  // One whose smoke and particles the GPU was given only after it was taken.
  struct Pending {
    double seconds = 0.0;
    PhMatrix4f fromWorld;
    std::vector<PhFrameCacheWriter::Part> parts;
    bool isOnGpu = false;
  };
  std::optional<Pending> pending;

  void beginRecording() {
    writer.reset();
    trackOf.clear();
    pending.reset();
    begun.reset();
    taken.reset();
    elapsed = due = recorded = 0.0;
    isOver = false;
    status.info("Recording begins.");
  }

  void takeWholeSteps(bool whole) {
    if (std::exchange(isWhole, whole) == whole)
      return;
    if (PhScene *scene = self.node() ? self.node()->scene() : nullptr)
      scene->setTakesWholeSteps(this, whole);
  }

  void add(Pending &frame, const Found &each) {
    if (!trackOf.contains(each.component->serial()) &&
        !each.simulation->isSimulated())
      return;
    auto record = each.simulation->takeRecord(frame.fromWorld);
    if (record.isEmpty())
      return;
    const auto [track, isNew] = trackOf.try_emplace(each.component->serial());
    if (isNew)
      track->second =
          writer->addTrack({each.component->id(), each.name,
                            std::string(each.simulation->recordKind()),
                            each.simulation->recordStride()});
    frame.parts.push_back({track->second, std::move(record.bytes),
                           std::move(record.pack), record.held});
  }

  // As the step has everything, but for what the GPU is yet to be told.
  void takeFrame() {
    if (isOver || taken == elapsed || !self.isStarted())
      return;
    taken = elapsed;
    const double seconds = elapsed - begun.value_or(elapsed);
    if (begun && seconds < due - kBefore)
      return;
    if (length > 0.0f && seconds > double(length) + kBefore) {
      finishRecording();
      return;
    }
    if (!begun) {
      begun = elapsed;
      writer = std::make_unique<PhFrameCacheWriter>(self.file());
    }
    if (frameRate > 0.0f)
      due = std::max(due + 1.0 / frameRate, seconds);
    find();
    Pending frame;
    frame.seconds = seconds;
    frame.fromWorld = place().inverse();
    for (const Found &each : found)
      if (each.simulation->isRecordedFromGpu())
        frame.isOnGpu = true;
      else
        add(frame, each);
    pending = std::move(frame);
    if (!pending->isOnGpu)
      addPending();
  }

  void addPending() {
    if (!pending || !writer)
      return;
    if (pending->isOnGpu) {
      find();
      for (const Found &each : found)
        if (each.simulation->isRecordedFromGpu())
          add(*pending, each);
    }
    recorded = pending->seconds;
    const bool isAdded =
        writer->add(pending->seconds, std::move(pending->parts));
    pending.reset();
    if (!isAdded) {
      status.error(writer->error());
      writer.reset();
      isOver = true;
      takeWholeSteps(false);
      return;
    }
    if (writer->trackCount() == 0)
      status.warning(
          "Nothing under this node is worked out: put what falls, flows or "
          "smokes under it.");
    else
      status.ok(std::format("Recording: {:.1f} s, {}.", recorded,
                            sizeText(writer->packedBytes())));
  }

  void finishRecording() {
    takeWholeSteps(false);
    // What the GPU has of it is gone when all of it stops.
    if (pending && !pending->isOnGpu)
      addPending();
    pending.reset();
    if (!std::exchange(isOver, true) && writer) {
      if (writer->trackCount() == 0) {
        status.warning("Nothing was recorded: nothing under this node is "
                       "worked out.");
      } else if (writer->finish()) {
        status.ok(
            std::format("Recorded {:.1f} s in {}. Choose Play Back to show it.",
                        recorded, sizeText(writer->packedBytes())));
      } else {
        status.error("Nothing was recorded. " + writer->error());
      }
    }
    writer.reset();
  }

  // ── Playing back ─────────────────────────────────────────────────────────
  std::unique_ptr<PhFrameCacheReader> reader;
  struct Shown {
    PhRef<PhComponent3d> component;
    PhCachedSimulation3d *simulation = nullptr;
    size_t track = 0;
    size_t lastFrame = SIZE_MAX;
  };
  std::vector<Shown> shown;
  PhPlaybackState state = PhPlaybackState::Stopped;
  double at = 0.0;
  double speed = 1.0;
  bool loops = false;
  size_t missing = 0; // tracks of nothing that is here
  bool isLate = false;
  // What is shown by now, of each half (see showAt).
  struct Moment {
    size_t frame = SIZE_MAX;
    float share = 0.0f;
    PhMatrix4f toWorld;
    bool operator==(const Moment &) const = default;
  };
  std::optional<Moment> bodiesAt, gpuAt;

  void beginPlaying() {
    std::string why;
    reader = PhFrameCacheReader::open(self.file(), &why);
    shown.clear();
    foundAt.reset();
    bodiesAt.reset();
    gpuAt.reset();
    at = 0.0;
    state = reader && playOnStart ? PhPlaybackState::Playing
                                  : PhPlaybackState::Stopped;
    if (!reader)
      status.warning("There is no recording to play back, so all of it is "
                     "worked out. Choose Record and play the scene. (" +
                     PhFilePath::shorten(self.file()) + ": " + why + ")");
    else
      match();
  }

  void endPlaying() {
    for (Shown &each : shown)
      if (each.component)
        each.simulation->setReplayed(false);
    shown.clear();
    reader.reset();
    state = PhPlaybackState::Stopped;
  }

  // Which of what is here each track is of: the same component, or else one of
  // its kind in the same place.
  void match() {
    if (!find())
      return;
    const auto &tracks = reader->tracks();
    std::vector<char> isTaken(found.size());
    std::vector<int> foundOf(tracks.size(), -1);
    for (const bool byId : {true, false})
      for (size_t t = 0; t < tracks.size(); ++t)
        for (size_t f = 0; f < found.size() && foundOf[t] < 0; ++f)
          if (!isTaken[f] &&
              found[f].simulation->recordKind() == tracks[t].kind &&
              found[f].simulation->recordStride() == tracks[t].stride &&
              (byId ? found[f].component->id() == tracks[t].id
                    : found[f].name == tracks[t].name)) {
            isTaken[f] = 1;
            foundOf[t] = static_cast<int>(f);
          }
    std::vector<Shown> now;
    missing = 0;
    for (size_t t = 0; t < tracks.size(); ++t) {
      if (foundOf[t] < 0) {
        ++missing;
        continue;
      }
      const Found &one = found[static_cast<size_t>(foundOf[t])];
      now.push_back({PhRef<PhComponent3d>(one.component), one.simulation, t});
    }
    // Those that are no longer among them go on by themselves.
    for (const Shown &each : shown)
      if (PhComponent3d *component = each.component.get();
          component && std::ranges::none_of(now, [&](const Shown &other) {
            return other.component.get() == component;
          }))
        each.simulation->setReplayed(false);
    shown = std::move(now);
    for (const Shown &each : shown)
      each.simulation->setReplayed(true);
    bodiesAt.reset();
    gpuAt.reset();
  }

  void advance(double seconds) {
    if (!reader || state != PhPlaybackState::Playing)
      return;
    const double end = reader->duration();
    at += seconds * speed;
    if (at >= 0.0 && at <= end)
      return;
    if (loops && end > 0.0) {
      at = std::fmod(at, end);
      if (at < 0.0)
        at += end;
      return;
    }
    at = std::clamp(at, 0.0, end);
    state = PhPlaybackState::Ended;
  }

  // Bodies before physics takes its step, and what the GPU draws once it may be
  // told of it.
  void showAt(bool isOnGpu) {
    if (!reader)
      return;
    match();
    const size_t index = reader->frameAt(at);
    const bool isLast = index + 1 >= reader->frameCount();
    std::optional<Moment> &before = isOnGpu ? gpuAt : bodiesAt;
    const double from = reader->secondsOf(index);
    const double until = isLast ? from : reader->secondsOf(index + 1);
    const double share =
        until > from ? std::clamp((at - from) / (until - from), 0.0, 1.0) : 0.0;
    const Moment moment{index, static_cast<float>(share), place()};
    if (before == moment)
      return;
    // A movie waits for each of its frames, and so does the first.
    const bool waits = PhShowClock::isDriven() || !before;
    PhFrameCacheReader::Frame next;
    const auto frame = reader->frame(index, waits, speed < 0.0, loops, &next);
    isLate = !frame;
    if (!frame) {
      // It takes a moment to get to another place.
      if (state == PhPlaybackState::Playing)
        status.warning("The recording cannot be read as fast as it plays.");
      return;
    }
    before = moment;
    size_t strange = 0;
    for (Shown &each : shown) {
      if (!each.component || each.simulation->isRecordedFromGpu() != isOnGpu)
        continue;
      PhCachedSimulation3d::Replay replay;
      replay.from = frame.of(each.track);
      replay.to = next.of(each.track);
      replay.share = next ? moment.share : 0.0f;
      replay.later = static_cast<float>(at - from);
      replay.toWorld = moment.toWorld;
      replay.isOther = std::exchange(each.lastFrame, index) != index;
      if (!each.simulation->showRecord(replay) && !replay.from.empty())
        ++strange;
    }
    report(strange);
  }

  void report(size_t strange) {
    if (const std::string error = reader->error(); !error.empty())
      status.error(error);
    else if (shown.empty())
      status.warning("Nothing of the recording is under this node any more: "
                     "record it anew.");
    else if (strange > 0)
      status.warning(
          "Something is not what it was when it was recorded, and is "
          "not shown as it was: record it anew.");
    else if (missing > 0)
      status.warning(std::format(
          "{} of what was recorded {} not under this node any more.", missing,
          missing == 1 ? "is" : "are"));
    else
      status.ok(std::format("Playing back {:.1f} s of {}.", reader->duration(),
                            shown.size() == 1
                                ? std::string("one thing")
                                : std::format("{} things", shown.size())));
  }

  // ── PhTransport ──────────────────────────────────────────────────────────
  void play() override {
    if (!reader)
      return;
    if (state == PhPlaybackState::Ended)
      at = speed < 0.0 ? reader->duration() : 0.0;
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
    at = std::clamp(seconds, 0.0, duration());
    if (state == PhPlaybackState::Stopped || state == PhPlaybackState::Ended)
      state = PhPlaybackState::Paused;
  }
  PhPlaybackState playbackState() const override { return state; }
  double position() const override { return at; }
  double duration() const override { return reader ? reader->duration() : 0.0; }
  void setLoop(bool loop) override { loops = loop; }
  bool loop() const override { return loops; }
  void setRate(double rate) override { speed = std::isfinite(rate) ? rate : 1; }
  double rate() const override { return speed; }
  // It makes no sound.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

  void begin() {
    if (!self.node() || !self.isEnabled())
      return;
    if (mode == Mode::Record)
      beginRecording();
    else if (mode == Mode::PlayBack)
      beginPlaying();
  }
  void end() {
    if (mode == Mode::Record)
      finishRecording();
    else if (mode == Mode::PlayBack)
      endPlaying();
  }
  void tellWhatItWillDo() {
    if (mode == Mode::Live)
      status.info("It does nothing: all is worked out as the scene plays.");
    else if (mode == Mode::Record)
      status.info("Records once the scene plays, over what was recorded "
                  "before.");
    else
      status.info("Plays back once the scene plays.");
  }
};

PhSimulationCacheComponent3d::PhSimulationCacheComponent3d()
    : _impl(std::make_unique<Impl>(*this)) {
  _impl->status.setOwner(this);
  _impl->tellWhatItWillDo();
}

PhSimulationCacheComponent3d::~PhSimulationCacheComponent3d() = default;

PhSimulationCacheMode PhSimulationCacheComponent3d::mode() const {
  return _impl->mode;
}

void PhSimulationCacheComponent3d::setMode(PhSimulationCacheMode mode) {
  if (_impl->mode == mode)
    return;
  const bool runs = isStarted();
  if (runs)
    _impl->end();
  _impl->mode = mode;
  _impl->tellWhatItWillDo();
  if (runs)
    _impl->begin();
  notifyPropertyChanged("mode");
}

const std::string &PhSimulationCacheComponent3d::path() const {
  return _impl->path;
}
void PhSimulationCacheComponent3d::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}
std::string PhSimulationCacheComponent3d::file() const {
  return _impl->path.empty() ? "assets://caches/" + id() + Extension
                             : _impl->path;
}

const PhSimulationCacheComponent3d *
PhSimulationCacheComponent3d::playerOf(const PhComponent3d &component) {
  for (const PhNode3d *node = component.node(); node; node = node->parent())
    for (const auto *each : node->getComponents<PhSimulationCacheComponent3d>())
      if (each->isEnabled() && each->mode() != Mode::Live)
        return each->isPlayer() ? each : nullptr;
  return nullptr;
}

std::optional<size_t>
PhSimulationCacheComponent3d::trackOf(const PhFrameCacheReader &recording,
                                      const PhComponent3d &component) const {
  const auto *simulation =
      dynamic_cast<const PhCachedSimulation3d *>(&component);
  if (!simulation)
    return std::nullopt;
  std::string name; // as walk() has it
  for (const PhNode3d *each = component.node(); each && each != node();
       each = each->parent())
    name = "/" + each->name() + name;
  const auto &tracks = recording.tracks();
  for (const bool byId : {true, false})
    for (size_t t = 0; t < tracks.size(); ++t)
      if (tracks[t].kind == simulation->recordKind() &&
          tracks[t].stride == simulation->recordStride() &&
          (byId ? tracks[t].id == component.id() : tracks[t].name == name))
        return t;
  return std::nullopt;
}

float PhSimulationCacheComponent3d::frameRate() const {
  return _impl->frameRate;
}
void PhSimulationCacheComponent3d::setFrameRate(float rate) {
  rate = std::clamp(rate, 1.0f, 1000.0f);
  if (_impl->frameRate == rate)
    return;
  _impl->frameRate = rate;
  notifyPropertyChanged("frameRate");
}
float PhSimulationCacheComponent3d::length() const { return _impl->length; }
void PhSimulationCacheComponent3d::setLength(float seconds) {
  seconds = std::max(seconds, 0.0f);
  if (_impl->length == seconds)
    return;
  _impl->length = seconds;
  notifyPropertyChanged("length");
}
bool PhSimulationCacheComponent3d::keepsPace() const {
  return _impl->keepsPace;
}
void PhSimulationCacheComponent3d::setKeepsPace(bool keeps) {
  if (_impl->keepsPace == keeps)
    return;
  _impl->keepsPace = keeps;
  notifyPropertyChanged("keepsPace");
}

double PhSimulationCacheComponent3d::rate() const { return _impl->rate(); }
void PhSimulationCacheComponent3d::setRate(double rate) {
  if (_impl->speed == rate)
    return;
  _impl->setRate(rate);
  notifyPropertyChanged("rate");
}
bool PhSimulationCacheComponent3d::loop() const { return _impl->loops; }
void PhSimulationCacheComponent3d::setLoop(bool loop) {
  if (_impl->loops == loop)
    return;
  _impl->loops = loop;
  notifyPropertyChanged("loop");
}
bool PhSimulationCacheComponent3d::playOnStart() const {
  return _impl->playOnStart;
}
void PhSimulationCacheComponent3d::setPlayOnStart(bool play) {
  if (_impl->playOnStart == play)
    return;
  _impl->playOnStart = play;
  notifyPropertyChanged("playOnStart");
}

bool PhSimulationCacheComponent3d::isPlaying() const {
  return _impl->isPlaying();
}
void PhSimulationCacheComponent3d::setPlaying(bool playing) {
  playing ? play() : pause();
}
double PhSimulationCacheComponent3d::position() const { return _impl->at; }
void PhSimulationCacheComponent3d::setPosition(double seconds) {
  // Not held still by being told where it is.
  const PhPlaybackState before = _impl->state;
  _impl->seek(seconds);
  if (before == PhPlaybackState::Playing)
    _impl->state = before;
  notifyPropertyChanged("position");
}
double PhSimulationCacheComponent3d::duration() const {
  return isRecorder() ? _impl->recorded : _impl->duration();
}
void PhSimulationCacheComponent3d::play() {
  _impl->play();
  notifyPropertyChanged("playing");
}
void PhSimulationCacheComponent3d::pause() {
  _impl->pause();
  notifyPropertyChanged("playing");
}
void PhSimulationCacheComponent3d::stop() {
  _impl->stop();
  notifyPropertyChanged("playing");
}
void PhSimulationCacheComponent3d::seek(double seconds) {
  setPosition(seconds);
}

PhDiagnostic PhSimulationCacheComponent3d::status() const {
  return _impl->status.get();
}

PhTransport *PhSimulationCacheComponent3d::transport() { return _impl.get(); }

bool PhSimulationCacheComponent3d::hasLiveContent() const {
  return isStarted() && isPlayer() && (_impl->isPlaying() || _impl->isLate);
}

void PhSimulationCacheComponent3d::onStart() {
  PhComponent3d::onStart();
  if (node())
    _impl->begunAt = node()->transform().toMatrix();
  _impl->begin();
}

void PhSimulationCacheComponent3d::onStop() {
  _impl->end();
  PhComponent3d::onStop();
}

void PhSimulationCacheComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  if (!isStarted()) {
    _impl->tellWhatItWillDo();
  } else if (enabled) {
    _impl->begin();
  } else {
    _impl->end();
    _impl->tellWhatItWillDo();
  }
}

void PhSimulationCacheComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  if (isRecorder()) {
    d.takeWholeSteps(!d.isOver && !d.keepsPace);
    d.elapsed += deltaTime;
  } else if (isPlayer()) {
    d.advance(deltaTime);
    d.showAt(false);
  }
}

void PhSimulationCacheComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  if (!isStarted())
    return;
  // The step before, before anything of it is told of this one.
  if (isRecorder())
    _impl->addPending();
  else if (isPlayer()) {
    // Sought while the scene is held.
    _impl->showAt(false);
    _impl->showAt(true);
  }
}

void PhSimulationCacheComponent3d::lateUpdateContent() {
  PhComponent3d::lateUpdateContent();
  if (isStarted() && isRecorder())
    _impl->takeFrame();
}

PH_REGISTRATION {
  PhEnum<PhSimulationCacheMode>("SimulationCacheMode")
      .module("Scene3d")
      .value("Live", PhSimulationCacheMode::Live)
      .value("Record", PhSimulationCacheMode::Record)
      .value("PlayBack", PhSimulationCacheMode::PlayBack);

  using C = PhSimulationCacheComponent3d;
  PhType<C>("SimulationCacheComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Simulation Cache")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(
          PhMeta::Description,
          "Records the bodies, soft bodies, smoke and particles under its "
          "node, and plays them back without working them out again: "
          "heavy ones play lightly, and are the same each time.")
      .property("mode", &C::mode, &C::setMode)
      .meta(PhMeta::Description,
            "Live does nothing. Record writes down what happens the next time "
            "the scene plays. Play Back shows that in its place.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How the recording is doing.")
      .readOnlyProperty("isRecorder", &C::isRecorder)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("isPlayer", &C::isPlayer)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("path", &C::path, &C::setPath)
      .meta(PhMeta::Label, "File")
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Simulation caches (*.phcache)")
      .meta(PhMeta::Description,
            "Where the recording is. Empty for a file of its own in the "
            "caches folder of the assets. An exported project takes along what "
            "is among the assets.")
      .property("frameRate", &C::frameRate, &C::setFrameRate)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 240)
      .meta(PhMeta::Unit, "fps")
      .meta(PhMeta::EditorVisibleWhen, "isRecorder")
      .meta(PhMeta::Description,
            "How many moments of a second are recorded, at most. Fewer make a "
            "smaller file; bodies move evenly between them, smoke jumps from "
            "one to the next.")
      .property("length", &C::length, &C::setLength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::EditorVisibleWhen, "isRecorder")
      .meta(PhMeta::Description,
            "How long it records; 0 for as long as the scene plays.")
      .property("keepsPace", &C::keepsPace, &C::setKeepsPace)
      .meta(PhMeta::Label, "In Real Time")
      .meta(PhMeta::EditorVisibleWhen, "isRecorder")
      .meta(PhMeta::Description,
            "For what is done to the scene by hand or by sensors. Off, the "
            "scene plays as slowly as it takes to leave nothing out.")
      .property("rate", &C::rate, &C::setRate)
      .meta(PhMeta::Label, "Speed")
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "isPlayer")
      .meta(PhMeta::Description,
            "How fast it plays: 0.5 is slow motion, -1 backwards.")
      .property("loop", &C::loop, &C::setLoop)
      .meta(PhMeta::EditorVisibleWhen, "isPlayer")
      .meta(PhMeta::Description, "Begins again at the end.")
      .property("playOnStart", &C::playOnStart, &C::setPlayOnStart)
      .meta(PhMeta::EditorVisibleWhen, "isPlayer")
      .meta(PhMeta::Description, "Begins when the scene does.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "isPlayer")
      .meta(PhMeta::Description, "Whether it plays now.")
      .property("position", &C::position, &C::setPosition)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::EditorVisibleWhen, "isPlayer")
      .meta(PhMeta::Description, "Where in the recording it is.")
      .readOnlyProperty("duration", &C::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long the recording is.")
      .method("play", &C::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &C::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &C::stop)
      .meta(PhMeta::Description, "Goes back to the beginning.")
      .method("seek", &C::seek)
      .meta(PhMeta::Description, "Goes to so many seconds from the beginning.");
}
