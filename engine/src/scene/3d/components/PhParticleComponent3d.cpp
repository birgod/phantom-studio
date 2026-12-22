#include "scene/3d/components/PhParticleComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhParticlePlayback.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <optional>
#include <utility>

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
