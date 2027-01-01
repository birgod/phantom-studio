#include "scene/3d/components/PhVolumeFieldComponent3d.hpp"

#include "core/PhShowClock.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhVolumeLookProperties3d.hpp"
#include "scene/3d/components/PhFieldEmitterComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace {

constexpr float kSmallest = 0.01f; // metres

using Found =
    std::vector<std::pair<const std::string *, PhVolumeSolver::Source>>;

void collectSources(const PhNode3d &node, uint32_t mask,
                    const PhMatrix4f &field, const PhVector3f &size,
                    Found &found) {
  if (!node.isActiveInHierarchy())
    return;
  for (auto *emitter : node.getComponents<PhFieldEmitterComponent3d>()) {
    if (!emitter || !emitter->isEnabled() || !(emitter->group() & mask) ||
        emitter->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    if (auto source = emitter->in(field, size))
      found.emplace_back(&emitter->id(), *source);
  }
  for (size_t i = 0; i < node.childCount(); ++i)
    collectSources(*node.getChild(i), mask, field, size, found);
}

} // namespace

PhVolumeFieldComponent3d::PhVolumeFieldComponent3d() {
  _status.setOwner(this);
  _opacity = 8.0f;
  _edgeSoftness = 0.4f;
  // Smoke curls.
  _settings.swirl = 4.0f;
  _settings.turbulence = 0.6f;
}
PhVolumeFieldComponent3d::~PhVolumeFieldComponent3d() = default;

void PhVolumeFieldComponent3d::setEmitterMask(uint32_t mask) {
  set(_emitterMask, mask, "emitterMask");
}
void PhVolumeFieldComponent3d::setForceMask(uint32_t mask) {
  set(_forceMask, mask, "forceMask");
}
void PhVolumeFieldComponent3d::setCollisionMask(uint32_t mask) {
  set(_collisionMask, mask, "collisionMask");
}

void PhVolumeFieldComponent3d::setPlaybackRate(double rate) {
  if (playbackRate() == rate)
    return;
  _playback.setRate(rate);
  notifyPropertyChanged("playbackRate");
}
void PhVolumeFieldComponent3d::setPlayOnStart(bool playOnStart) {
  set(_playOnStart, playOnStart, "playOnStart");
}
void PhVolumeFieldComponent3d::setPlaying(bool playing) {
  playing ? play() : pause();
}
void PhVolumeFieldComponent3d::play() {
  _playback.play();
  notifyPropertyChanged("playing");
}
void PhVolumeFieldComponent3d::pause() {
  _playback.pause();
  notifyPropertyChanged("playing");
}
void PhVolumeFieldComponent3d::stop() {
  _playback.stop();
  notifyPropertyChanged("playing");
}
void PhVolumeFieldComponent3d::seek(double seconds) {
  _playback.seek(seconds);
  notifyPropertyChanged("position");
}

void PhVolumeFieldComponent3d::onStart() {
  PhComponent3d::onStart();
  _playback.stop();
  if (_playOnStart)
    play();
}

void PhVolumeFieldComponent3d::onStop() {
  stop();
  _playback.release();
  releaseLight();
  PhComponent3d::onStop();
}

void PhVolumeFieldComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  if (!_isReplayed)
    _playback.advance(deltaTime);
}

// No time passes for it while it is not shown.
void PhVolumeFieldComponent3d::onActiveInHierarchyChanged(bool active) {
  PhComponent3d::onActiveInHierarchyChanged(active);
  _lastMoment.reset();
}

bool PhVolumeFieldComponent3d::hasLiveContent() const {
  return _playback.isLive();
}

void PhVolumeFieldComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  const PhScene *scene = node() ? node()->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_lastMoment && !isStarted())
    _playback.advance(now - *_lastMoment);
  _lastMoment = now;
}

std::vector<PhVolumeSolver::Source> PhVolumeFieldComponent3d::sources() const {
  const PhNode3d *root = node();
  if (!root)
    return {};
  while (root->parent())
    root = root->parent();
  Found found;
  collectSources(*root, _emitterMask, node()->worldMatrix(), _settings.size,
                 found);
  // For what they add up to not to depend on how the scene came to be.
  std::ranges::sort(found, {}, [](const auto &entry) { return *entry.first; });
  std::vector<PhVolumeSolver::Source> sources;
  for (const auto &entry : found)
    sources.push_back(entry.second);
  return sources;
}

void PhVolumeFieldComponent3d::lateUpdateContent() {
  PhComponent3d::lateUpdateContent();
  if (_isReplayed) {
    _status.ok("Played back by the Simulation Cache.");
    return;
  }
  Settings settings = _settings;
  if (node()) {
    // The world's up in the box, however that is turned.
    const Eigen::Matrix3f linear =
        node()->worldMatrix().toEigen().topLeftCorner<3, 3>();
    const Eigen::Vector3f up =
        (linear.inverse() * Eigen::Vector3f::UnitY()).normalized();
    if (up.allFinite())
      settings.up = PhVector3f(up);
  }
  PhVolumePlayback::Around around;
  around.sources = sources();
  const size_t count = around.sources.size();
  // Nothing looks for them while it is stopped.
  if (node() && _playback.playbackState() != PhPlaybackState::Stopped) {
    const PhMatrix4f world = node()->worldMatrix();
    around.forces = phForcesOn(*node(), _forceMask, world);
    // For what they add up to not to depend on how the scene came to be.
    std::ranges::sort(around.forces, {}, &PhParticleSystem::Force::id);
    around.colliders = phCollidersNear(*node(), _collisionMask, world);
  }
  _playback.prepare(settings, std::move(around));
  _preparedAt = position();
  if (_airAsked > 0) {
    --_airAsked;
    _air.read(air(), PhShowClock::isDriven());
  } else {
    _air.clear();
  }
  _status.report(diagnostic(count));
}

PhDiagnostic PhVolumeFieldComponent3d::diagnostic(size_t sources) const {
  PhDiagnostic playing = _playback.diagnostic();
  if (playing.severity == PhSeverity::Warning && !_settings.onlyNearSmoke)
    playing.message += " Only Near Smoke leaves out what is empty.";
  if (playing.severity == PhSeverity::Error ||
      playing.severity == PhSeverity::Warning)
    return playing;
  if (sources == 0)
    return PhDiagnostic::info(
        "Nothing lets smoke in: put a Field Emitter in the box.");
  if (sources > PhVolumeSolver::MaxSources)
    return PhDiagnostic::warning(
        std::format("{} emitters reach into the box, and only {} count.",
                    sources, PhVolumeSolver::MaxSources));
  const auto grid = PhVolumeSolver::gridOf(_settings);
  const float cell = grid.flowCell / float(grid.ratio);
  if (cell > _settings.cellSize * 1.001f)
    return PhDiagnostic::warning(
        _settings.onlyNearSmoke
            ? std::format("Cells of {:.3g} m: smaller ones would be more than "
                          "there may be in the box.",
                          cell)
            : std::format("Cells of {:.3g} m: smaller ones would be more than "
                          "{} along the box. In a narrow one Only Near Smoke "
                          "allows more.",
                          cell, PhVolumeSolver::MaxCells));
  return playing;
}

PhGpuTexture *PhVolumeFieldComponent3d::shownSmoke() const {
  return _isReplayed ? _recorded.smoke() : _playback.smoke();
}

const PhVolumeSolver::Grid &PhVolumeFieldComponent3d::shownGrid() const {
  return _isReplayed ? _recorded.grid() : solver().grid();
}

PhCachedSimulation3d::Record
PhVolumeFieldComponent3d::takeRecord(const PhMatrix4f &) {
  Record record;
  if (!_playback.smoke())
    return record;
  auto taken = PhSmokeRecord::take(solver(), _preparedAt);
  if (!taken)
    return record;
  record.held = taken->bytes();
  record.pack = [smoke =
                     std::make_shared<const PhSmokeRecord>(std::move(*taken))](
                    std::vector<uint8_t> &bytes) { bytes = smoke->pack(); };
  return record;
}

void PhVolumeFieldComponent3d::setReplayed(bool replayed) {
  if (_isReplayed == replayed)
    return;
  _isReplayed = replayed;
  _recorded.release();
  // What was worked out is of no use meanwhile, and large.
  _playback.release();
  releaseLight();
}

bool PhVolumeFieldComponent3d::showRecord(const Replay &replay) {
  if (!_isReplayed)
    return false;
  return (!replay.isOther && _recorded.smoke()) || _recorded.show(replay.from);
}

PhVolumeFlow PhVolumeFieldComponent3d::air() const {
  if (_isReplayed || !_playback.smoke())
    return {};
  const auto &grid = solver().grid();
  return {solver().flow(), grid.flow, grid.flowCell};
}

const std::shared_ptr<const PhAirGrid> &
PhVolumeFieldComponent3d::airRead() const {
  // Physics may be slower than the pictures.
  _airAsked = 30;
  return _air.grid();
}

PhVolumeDraw PhVolumeFieldComponent3d::drawnBox() const {
  const auto &grid = shownGrid();
  PhVolumeDraw draw;
  draw.world = node()->worldMatrix();
  draw.size = grid.size();
  draw.cellSize = grid.flowCell / float(grid.ratio);
  draw.look = look();
  draw.edgeSoftness = _edgeSoftness;
  const PhVector3f &up = _isReplayed ? _recorded.up() : solver().settings().up;
  const double seconds = _isReplayed ? _recorded.seconds() : position();
  draw.drift =
      PhVector3f(up.toEigen() * float(seconds * draw.look.detailSpeed));
  draw.flow = _isReplayed ? _recorded.flow() : solver().flow();
  draw.flowCells = grid.flow;
  draw.gaps = _isReplayed ? _recorded.gaps() : solver().gaps();
  draw.gapBlock = _isReplayed ? _recorded.gapBlock() : solver().gapBlock();
  draw.steps = _steps;
  return draw;
}

PhMatrix4f PhVolumeFieldComponent3d::boxMatrix() const {
  return node() ? node()->worldMatrix() : PhMatrix4f::Identity();
}

PH_REGISTRATION {
  using C = PhVolumeFieldComponent3d;
  using S = PhVolumeSolver::Settings;
  PhType<C> type("VolumeFieldComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhDrawnVolume3d>()
      .typeMeta(PhMeta::NodePreset, "Volume Field")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Smoke in a box round its node, let in by the Field Emitters "
                "that reach into it.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for it. Works while the scene is stopped, to "
            "try it out.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "How the field is doing.")
      .property(
          "size", [](const C &c) { return c.settings().size; },
          [](C &c, const PhVector3f &size) {
            c.change(&S::size, PhVector3f(size.toEigen().cwiseMax(kSmallest)),
                     "size");
          })
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The sides of the box. Smoke goes nowhere else, so leave room for "
            "it to rise. Another size begins again.")
      .property(
          "cellSize", [](const C &c) { return c.settings().cellSize; },
          [](C &c, float size) {
            c.change(&S::cellSize, std::max(size, 0.001f), "cellSize");
          })
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How fine the smoke is. Half as large is eight times the memory "
            "and the work.")
      .property(
          "flowRatio",
          [](const C &c) { return static_cast<int>(c.settings().flowRatio); },
          [](C &c, int ratio) {
            c.change(&S::flowRatio,
                     static_cast<uint32_t>(std::clamp(ratio, 1, 4)),
                     "flowRatio");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Description,
            "How many cells of smoke along each side go into one of the air "
            "that moves it. 1 has the finest swirls and costs the most.")
      .property(
          "pressureRounds",
          [](const C &c) {
            return static_cast<int>(c.settings().pressureRounds);
          },
          [](C &c, int rounds) {
            c.change(&S::pressureRounds,
                     static_cast<uint32_t>(std::clamp(rounds, 1, 200)),
                     "pressureRounds");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "How exactly the air makes way for itself: more swirl better, and "
            "take longer.")
      .property(
          "closed", [](const C &c) { return c.settings().closed; },
          [](C &c, bool closed) { c.change(&S::closed, closed, "closed"); })
      .meta(PhMeta::Description,
            "Walls all round the box. Off, smoke leaves it where it gets to "
            "the edge.")
      .property(
          "sharp", [](const C &c) { return c.settings().sharp; },
          [](C &c, bool sharp) { c.change(&S::sharp, sharp, "sharp"); })
      .meta(PhMeta::Description,
            "Keeps fine detail from blurring as the air takes it along. It "
            "takes longer, and more memory.")
      .property(
          "onlyNearSmoke",
          [](const C &c) { return c.settings().onlyNearSmoke; },
          [](C &c, bool only) {
            c.change(&S::onlyNearSmoke, only, "onlyNearSmoke");
          })
      .meta(PhMeta::Description,
            "Works out the air only round where there is smoke or warmth, "
            "which is several times as fast where most of the box is empty. "
            "Further off the air stands still, for what it carries too.")
      .property(
          "lift", [](const C &c) { return c.settings().lift; },
          [](C &c, float lift) { c.change(&S::lift, lift, "lift"); })
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How strongly warm air rises.")
      .property(
          "weight", [](const C &c) { return c.settings().weight; },
          [](C &c, float weight) { c.change(&S::weight, weight, "weight"); })
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How strongly smoke sinks: a heavy mist, with emitters that have "
            "no heat.")
      .property(
          "swirl", [](const C &c) { return c.settings().swirl; },
          [](C &c, float swirl) {
            c.change(&S::swirl, std::max(swirl, 0.0f), "swirl");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description,
            "Keeps the small swirls turning that cells of this size would "
            "smooth out.")
      .property(
          "turbulence", [](const C &c) { return c.settings().turbulence; },
          [](C &c, float turbulence) {
            c.change(&S::turbulence, turbulence, "turbulence");
          })
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How strongly smoke and warm air are pushed here and there. 0 is "
            "a smooth column.")
      .property(
          "turbulenceSize",
          [](const C &c) { return c.settings().turbulenceSize; },
          [](C &c, float size) {
            c.change(&S::turbulenceSize, std::max(size, 1e-3f),
                     "turbulenceSize");
          })
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large a swirl of that is.")
      .property(
          "turbulenceSpeed",
          [](const C &c) { return c.settings().turbulenceSpeed; },
          [](C &c, float speed) {
            c.change(&S::turbulenceSpeed, speed, "turbulenceSpeed");
          })
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast those swirls change.")
      .property(
          "drag", [](const C &c) { return c.settings().drag; },
          [](C &c, float drag) {
            c.change(&S::drag, std::max(drag, 0.0f), "drag");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast the air comes to rest.")
      .property(
          "cooling", [](const C &c) { return c.settings().cooling; },
          [](C &c, float cooling) {
            c.change(&S::cooling, std::max(cooling, 0.0f), "cooling");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast warm air cools down.")
      .property(
          "fading", [](const C &c) { return c.settings().fading; },
          [](C &c, float fading) {
            c.change(&S::fading, std::max(fading, 0.0f), "fading");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast smoke disappears.");
  phAddVolumeLook(type);
  type.property("emitterMask", &C::emitterMask, &C::setEmitterMask)
      .meta(PhMeta::Description,
            "Which of the scene's Field Emitters it takes, a bit for each "
            "group; 0 for none.")
      .property("forceMask", &C::forceMask, &C::setForceMask)
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces blow it about, a bit for "
            "each group; 0 for none.")
      .property("collisionMask", &C::collisionMask, &C::setCollisionMask)
      .meta(PhMeta::Description,
            "Which layers' colliders it goes round, a bit each; 0 for none. "
            "What is thinner than its cells it may go through.")
      .property("playbackRate", &C::playbackRate, &C::setPlaybackRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast its time goes: 0.5 is slow motion.")
      .property("playOnStart", &C::playOnStart, &C::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &C::position)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it has been playing.")
      .method("play", &C::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &C::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &C::stop)
      .meta(PhMeta::Description, "Clears it and goes back to the start.")
      .method("seek", &C::seek)
      .params({"seconds"})
      .meta(PhMeta::Description,
            "Shows it as it is that long after the start, once it has worked "
            "that out from there.");
}
