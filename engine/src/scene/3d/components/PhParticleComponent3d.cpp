#include "scene/3d/components/PhParticleComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhParticlePlayback.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace {

// White, and the orange every selected gizmo turns.
const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kGizmoWidthPx = 2.0f;
// The marker: a spray of dots, all of it clickable.
constexpr float kMarkerRadiusPx = 20.0f;
constexpr float kPi = std::numbers::pi_v<float>;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// A shape's outline, in the emitter's own space.
struct Outline {
  PhPrimitiveBatch &batch;
  const PhMatrix4f &world;
  const PhColor &color;

  PhVector3f place(const PhVector3f &point) const {
    const auto p = world * PhVector4f(point.x(), point.y(), point.z(), 1.0f);
    return {p(0), p(1), p(2)};
  }
  void line(const PhVector3f &from, const PhVector3f &to) const {
    batch.addLine(place(from), place(to), kGizmoWidthPx, color);
  }
  // Points rather than addCircle's axes: a node may stretch it.
  void circle(const PhVector3f &center, const PhVector3f &right,
              const PhVector3f &up, float radius) const {
    if (radius <= 0.0f)
      return;
    std::array<PhVector3f, 48> points;
    for (size_t i = 0; i < points.size(); ++i) {
      const float angle = 2.0f * kPi * float(i) / float(points.size());
      points[i] = place(
          center + (right * std::cos(angle) + up * std::sin(angle)) * radius);
    }
    batch.addPolyline(points.data(), points.size(), kGizmoWidthPx, color, true);
  }
  void box(const PhVector3f &size) const {
    for (int axis = 0; axis < 3; ++axis)
      for (int side = 0; side < 4; ++side) {
        PhVector3f from = size * 0.5f;
        from[(axis + 1) % 3] *= side & 1 ? 1.0f : -1.0f;
        from[(axis + 2) % 3] *= side & 2 ? 1.0f : -1.0f;
        PhVector3f to = from;
        to[axis] = -from[axis];
        line(from, to);
      }
  }
  // Where those that set off from a circle of `radius`, leaning out as far as
  // `lean`, are after `length`.
  void launch(float radius, float lean, float length) const {
    const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                     z = PhVector3f::UnitZ();
    const float height = std::cos(lean) * length;
    const float reach = radius + std::sin(lean) * length;
    circle(PhVector3f::Zero(), x, z, radius);
    circle(y * height, x, z, reach);
    for (const PhVector3f &out : {x, z, PhVector3f(-x), PhVector3f(-z)})
      line(out * radius, out * reach + y * height);
  }
};

} // namespace

struct PhParticleComponent3d::Impl {
  PhRef<PhParticleResource> particles;
  PhParticleSpace space = PhParticleSpace::World;
  float sizeScale = 1.0f;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  bool playOnStart = true;
  PhParticlePlayback playback;
  std::optional<double> lastMoment; // PhScene::contentTime
  PhStatus status;
};

PhParticleComponent3d::PhParticleComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhParticleComponent3d::~PhParticleComponent3d() = default;

PhRef<PhParticleResource> PhParticleComponent3d::particles() const {
  return _impl->particles;
}
void PhParticleComponent3d::setParticles(PhRef<PhParticleResource> particles) {
  if (_impl->particles.shared() == particles.shared())
    return;
  _impl->particles = std::move(particles);
  notifyPropertyChanged("particles");
}

PhParticleSpace PhParticleComponent3d::space() const { return _impl->space; }
void PhParticleComponent3d::setSpace(PhParticleSpace space) {
  if (_impl->space == space)
    return;
  _impl->space = space;
  // Where those alive are means something else now.
  _impl->playback.restart();
  notifyPropertyChanged("space");
}

float PhParticleComponent3d::rateScale() const {
  return _impl->playback.emitter().rateScale;
}
void PhParticleComponent3d::setRateScale(float scale) {
  scale = std::max(scale, 0.0f);
  if (rateScale() == scale)
    return;
  _impl->playback.emitter().rateScale = scale;
  notifyPropertyChanged("rateScale");
}

float PhParticleComponent3d::speedScale() const {
  return _impl->playback.emitter().speedScale;
}
void PhParticleComponent3d::setSpeedScale(float scale) {
  if (speedScale() == scale)
    return;
  _impl->playback.emitter().speedScale = scale;
  notifyPropertyChanged("speedScale");
}

float PhParticleComponent3d::sizeScale() const { return _impl->sizeScale; }
void PhParticleComponent3d::setSizeScale(float scale) {
  scale = std::max(scale, 0.0f);
  if (_impl->sizeScale == scale)
    return;
  _impl->sizeScale = scale;
  notifyPropertyChanged("sizeScale");
}

PhColor PhParticleComponent3d::tint() const { return _impl->tint; }
void PhParticleComponent3d::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}

int PhParticleComponent3d::seed() const {
  return static_cast<int>(_impl->playback.emitter().seed);
}
void PhParticleComponent3d::setSeed(int seed) {
  if (this->seed() == seed)
    return;
  _impl->playback.emitter().seed = static_cast<uint32_t>(seed);
  notifyPropertyChanged("seed");
}

double PhParticleComponent3d::emitDuration() const {
  return _impl->playback.emitter().duration;
}
void PhParticleComponent3d::setEmitDuration(double seconds) {
  seconds = std::max(seconds, PhParticleSystem::Step);
  if (emitDuration() == seconds)
    return;
  _impl->playback.emitter().duration = seconds;
  notifyPropertyChanged("emitDuration");
}

bool PhParticleComponent3d::loop() const { return _impl->playback.loop(); }
void PhParticleComponent3d::setLoop(bool loop) {
  if (this->loop() == loop)
    return;
  _impl->playback.setLoop(loop);
  notifyPropertyChanged("loop");
}

double PhParticleComponent3d::playbackRate() const {
  return _impl->playback.rate();
}
void PhParticleComponent3d::setPlaybackRate(double rate) {
  if (playbackRate() == rate)
    return;
  _impl->playback.setRate(rate);
  notifyPropertyChanged("playbackRate");
}

bool PhParticleComponent3d::playOnStart() const { return _impl->playOnStart; }
void PhParticleComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

bool PhParticleComponent3d::isPlaying() const {
  return _impl->playback.isPlaying();
}
void PhParticleComponent3d::setPlaying(bool playing) {
  if (playing)
    play();
  else
    pause();
}

void PhParticleComponent3d::play() {
  _impl->playback.play();
  notifyPropertyChanged("playing");
}
void PhParticleComponent3d::pause() {
  _impl->playback.pause();
  notifyPropertyChanged("playing");
}
void PhParticleComponent3d::stop() {
  _impl->playback.stop();
  notifyPropertyChanged("playing");
}
void PhParticleComponent3d::seek(double seconds) {
  _impl->playback.seek(seconds);
  notifyPropertyChanged("position");
}
double PhParticleComponent3d::position() const {
  return _impl->playback.position();
}

PhDiagnostic PhParticleComponent3d::status() const {
  return _impl->status.get();
}
int PhParticleComponent3d::liveCount() const {
  return static_cast<int>(_impl->playback.system().liveCount());
}

const PhParticleSystem &PhParticleComponent3d::system() const {
  return _impl->playback.system();
}

PhTransport *PhParticleComponent3d::transport() { return &_impl->playback; }

bool PhParticleComponent3d::drawsInPass(PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}

bool PhParticleComponent3d::hasLiveContent() const {
  return _impl->playback.isLive();
}

void PhParticleComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  const auto *scene = node() ? node()->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_impl->lastMoment && !isStarted())
    _impl->playback.advance(now - *_impl->lastMoment);
  _impl->lastMoment = now;
}

void PhParticleComponent3d::lateUpdateContent() {
  _impl->playback.prepare(_impl->particles.get(),
                          node() && _impl->space == PhParticleSpace::World
                              ? node()->worldMatrix()
                              : PhMatrix4f::Identity());
  _impl->status.report(_impl->playback.diagnostic());
}

void PhParticleComponent3d::render3d(const PhRender3dContext &context) {
  if (context.pass != PhRender3dPass::Transparent)
    return;
  PhParticleSystem::View view;
  if (node() && _impl->space == PhParticleSpace::Local)
    view.model = node()->worldMatrix();
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.viewportHeight;
  view.sampleCount = context.sampleCount;
  view.sizeScale = _impl->sizeScale;
  view.tint = _impl->tint;
  _impl->playback.draw(context.commandBuffer, view, _impl->particles.get());
}

void PhParticleComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = originOf(world);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;

  const float pixel = context.worldPerPixel(origin);
  context.batch.addPoint(origin, 5.0f, color);
  for (int row = 1; row <= 2; ++row)
    for (int i = -1; i <= 1; ++i) {
      const float angle = float(i) * 0.7f;
      const PhVector3f out = context.cameraRight * std::sin(angle) +
                             context.cameraUp * std::cos(angle);
      context.batch.addPoint(origin + out * (float(row) * 8.0f * pixel),
                             5.0f - float(row), color);
    }

  const auto *particles = _impl->particles.get();
  if (!context.selected || !particles)
    return;
  // Where they are born, and which way they set off: as far as the fastest
  // comes in half a second.
  const auto settings = particles->settings();
  const Outline outline{context.batch, world, color};
  const PhVector3f &size = settings->shapeSize;
  const float lean = settings->spread * kPi / 180.0f;
  const float length =
      settings->speed.cwiseAbs().maxCoeff() * std::abs(speedScale()) * 0.5f;
  switch (settings->shape) {
  case PhParticleShape::Point:
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Cone:
  case PhParticleShape::Circle:
    outline.launch(size.x(), lean, length);
    break;
  case PhParticleShape::Sphere: {
    const PhVector3f axes[] = {PhVector3f::UnitX(), PhVector3f::UnitY(),
                               PhVector3f::UnitZ()};
    for (int i = 0; i < 3; ++i) {
      const PhVector3f &right = axes[i], &up = axes[(i + 1) % 3];
      outline.circle(PhVector3f::Zero(), right, up, size.x());
      // Outwards, however they lean from there.
      outline.line(right * size.x(), right * (size.x() + length));
      outline.line(right * -size.x(), right * -(size.x() + length));
    }
    break;
  }
  case PhParticleShape::Box:
    outline.box(size);
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Line:
    outline.line(PhVector3f::UnitX() * (size.x() * -0.5f),
                 PhVector3f::UnitX() * (size.x() * 0.5f));
    outline.launch(0.0f, lean, length);
    break;
  }
}

float PhParticleComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhParticleComponent3d::pickRect(const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

void PhParticleComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->playback.stop();
  if (_impl->playOnStart)
    play();
}

void PhParticleComponent3d::onStop() {
  stop();
  _impl->playback.release();
  PhComponent3d::onStop();
}

void PhParticleComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _impl->playback.advance(deltaTime);
}

PH_REGISTRATION {
  PhEnum<PhParticleSpace>("ParticleSpace")
      .module("Scene3d")
      .value("World", PhParticleSpace::World)
      .value("Local", PhParticleSpace::Local);

  PhType<PhParticleComponent3d>("ParticleComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Particles")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Sends out the particles of an asset from where its node is.")
      .property("particles", &PhParticleComponent3d::particles,
                &PhParticleComponent3d::setParticles)
      .meta(PhMeta::Description, "The kind of particle to send out.")
      .property("playing", &PhParticleComponent3d::isPlaying,
                &PhParticleComponent3d::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for them. Works while the scene is stopped, "
            "to try them out.")
      .readOnlyProperty("status", &PhParticleComponent3d::status)
      .meta(PhMeta::Description, "How the emitter is doing.")
      .property("space", &PhParticleComponent3d::space,
                &PhParticleComponent3d::setSpace)
      .meta(PhMeta::Description,
            "World lets each go its own way, so a moving emitter leaves a "
            "trail; Local moves them all with the node.")
      .property("rateScale", &PhParticleComponent3d::rateScale,
                &PhParticleComponent3d::setRateScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "A factor on how many are born: 0 stops them coming, and those "
            "alive live on.")
      .property("speedScale", &PhParticleComponent3d::speedScale,
                &PhParticleComponent3d::setSpeedScale)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "A factor on how fast they set off.")
      .property("sizeScale", &PhParticleComponent3d::sizeScale,
                &PhParticleComponent3d::setSizeScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "A factor on how large they are.")
      .property("tint", &PhParticleComponent3d::tint,
                &PhParticleComponent3d::setTint)
      .meta(PhMeta::Description, "What multiplies their colour.")
      .property("seed", &PhParticleComponent3d::seed,
                &PhParticleComponent3d::setSeed)
      .meta(PhMeta::Description,
            "What their randomness follows from: the same seed is the same "
            "particles every time.")
      .property("loop", &PhParticleComponent3d::loop,
                &PhParticleComponent3d::setLoop)
      .meta(PhMeta::Description,
            "Goes on for as long as it plays. Off, it sends them out for "
            "Emit Duration and ends when the last has died.")
      .property("emitDuration", &PhParticleComponent3d::emitDuration,
                &PhParticleComponent3d::setEmitDuration)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it sends them out, and with Loop how often the burst "
            "comes again.")
      .property("playbackRate", &PhParticleComponent3d::playbackRate,
                &PhParticleComponent3d::setPlaybackRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast their time goes: 0.5 is slow motion.")
      .property("playOnStart", &PhParticleComponent3d::playOnStart,
                &PhParticleComponent3d::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &PhParticleComponent3d::position)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it has been playing.")
      .readOnlyProperty("liveCount", &PhParticleComponent3d::liveCount)
      .meta(PhMeta::Description,
            "How many there are, with those that died a little early still "
            "counted.")
      .method("play", &PhParticleComponent3d::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &PhParticleComponent3d::pause)
      .meta(PhMeta::Description, "Holds them where they are.")
      .method("stop", &PhParticleComponent3d::stop)
      .meta(PhMeta::Description, "Clears them and goes back to the start.")
      .method("seek", &PhParticleComponent3d::seek)
      .params({"seconds"})
      .meta(PhMeta::Description,
            "Shows them as they are that long after the start.");
}
