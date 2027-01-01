#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhParticlePlayback.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// What a particle is left to do once it is born.
enum class PhParticleSpace {
  World, // it goes its own way: a moving emitter leaves a trail
  Local, // it moves, turns and grows with the node
};

// Where of a picture particles are born.
enum class PhParticleSourceArea {
  Opaque, // the more, the more opaque it is
  Bright, // the more, the brighter, too
};

// A component that sends out the particles of an asset: the same for each kind
// of scene, on that kind's component base. Played like any other content
// (PhTransport): by the scene, a timeline, or its own buttons while the scene
// is stopped. The kind says where the emitter is and draws them.
template <typename Base, typename Node>
class PhParticleHost : public Base, public PhTransportProvider {
public:
  PhParticleHost() { _status.setOwner(this); }

  PhRef<PhParticleResource> particles() const { return _particles; }
  void setParticles(PhRef<PhParticleResource> particles) {
    if (_particles.shared() == particles.shared())
      return;
    _particles = std::move(particles);
    this->notifyPropertyChanged("particles");
  }
  PhParticleSpace space() const { return _space; }
  void setSpace(PhParticleSpace space) {
    if (_space == space)
      return;
    _space = space;
    // Where those alive are means something else now.
    _playback.restart();
    this->notifyPropertyChanged("space");
  }

  // What they are born on in place of the asset's shape: what a node shows, as
  // the kind reads it, else a picture.
  PhRef<Node> source() const { return _source; }
  void setSource(PhRef<Node> source) {
    if (_source.get() == source.get())
      return;
    _source = std::move(source);
    sourceChanged("source");
  }
  PhRef<PhTextureResource> sourceTexture() const { return _sourceTexture; }
  void setSourceTexture(PhRef<PhTextureResource> texture) {
    if (_sourceTexture.shared() == texture.shared())
      return;
    _sourceTexture = std::move(texture);
    sourceChanged("sourceTexture");
  }
  PhParticleSourceArea sourceArea() const { return _sourceArea; }
  void setSourceArea(PhParticleSourceArea area) {
    if (_sourceArea == area)
      return;
    _sourceArea = area;
    sourceChanged("sourceArea");
  }
  // They take the colour of where they are born, times the asset's.
  bool sourceColor() const { return _sourceColor; }
  void setSourceColor(bool take) {
    if (_sourceColor == take)
      return;
    _sourceColor = take;
    sourceChanged("sourceColor");
  }

  // Factors on what the asset says, for this emitter: the knobs a graph, a
  // timeline or a sensor turns.
  float rateScale() const { return _playback.emitter().rateScale; }
  void setRateScale(float scale) {
    set(_playback.emitter().rateScale, std::max(scale, 0.0f), "rateScale");
  }
  float speedScale() const { return _playback.emitter().speedScale; }
  void setSpeedScale(float scale) {
    set(_playback.emitter().speedScale, scale, "speedScale");
  }
  float sizeScale() const { return _sizeScale; }
  void setSizeScale(float scale) {
    set(_sizeScale, std::max(scale, 0.0f), "sizeScale");
  }
  PhColor tint() const { return _tint; }
  void setTint(const PhColor &tint) { set(_tint, tint, "tint"); }

  // The groups of the forces that move them (PhParticleForceHost::group), a
  // bit each.
  uint32_t forceMask() const { return _forceMask; }
  void setForceMask(uint32_t mask) { set(_forceMask, mask, "forceMask"); }

  // Two emitters of one seed and one asset send out the same particles.
  int seed() const { return static_cast<int>(_playback.emitter().seed); }
  void setSeed(int seed) {
    set(_playback.emitter().seed, static_cast<uint32_t>(seed), "seed");
  }

  double emitDuration() const { return _playback.emitter().duration; }
  void setEmitDuration(double seconds) {
    set(_playback.emitter().duration, std::max(seconds, PhParticleSystem::Step),
        "emitDuration");
  }
  bool loop() const { return _playback.loop(); }
  void setLoop(bool loop) { set(_playback.emitter().loop, loop, "loop"); }
  double playbackRate() const { return _playback.rate(); }
  void setPlaybackRate(double rate) {
    if (playbackRate() == rate)
      return;
    _playback.setRate(rate);
    this->notifyPropertyChanged("playbackRate");
  }
  bool playOnStart() const { return _playOnStart; }
  void setPlayOnStart(bool playOnStart) {
    set(_playOnStart, playOnStart, "playOnStart");
  }

  bool isPlaying() const { return _playback.isPlaying(); }
  void setPlaying(bool playing) { playing ? play() : pause(); }
  void play() {
    _playback.play();
    this->notifyPropertyChanged("playing");
  }
  void pause() {
    _playback.pause();
    this->notifyPropertyChanged("playing");
  }
  void stop() {
    _playback.stop();
    this->notifyPropertyChanged("playing");
  }
  void seek(double seconds) {
    _playback.seek(seconds);
    this->notifyPropertyChanged("position");
  }
  double position() const { return _playback.position(); }

  PhDiagnostic status() const { return _status.get(); }
  // PhParticleSystem::liveCount.
  int liveCount() const {
    return static_cast<int>(_playback.system().liveCount());
  }
  const PhParticleSystem &system() const { return _playback.system(); }
  // Those there are now, for what else in the scene goes by them.
  PhParticleSystem::Points points() { return _playback.points(); }

  PhTransport *transport() override { return &_playback; }

  bool hasLiveContent() const override { return _playback.isLive(); }

  void onUpdateContent() override {
    Base::onUpdateContent();
    if (_sourceTexture)
      _sourceTexture->update();
    if (const auto *particles = _particles.get())
      particles->graphInputs().given()->updateTextures();
    const auto *node = this->ownerNode();
    const PhScene *scene = node ? node->scene() : nullptr;
    if (!scene)
      return;
    const double now = scene->contentTime();
    // A scene that plays says itself how much time passed (onUpdate), and none
    // does while it is paused.
    if (_lastMoment && !this->isStarted())
      _playback.advance(now - *_lastMoment);
    _lastMoment = now;
  }

  // No time passes for them while they are not shown.
  void onActiveInHierarchyChanged(bool active) override {
    Base::onActiveInHierarchyChanged(active);
    _lastMoment.reset();
  }

protected:
  // The particles of this moment, with the emitter at `matrix` in the space
  // they move in, and `source` at `sourceMatrix`. After everything has moved,
  // outside any render pass; `commands` as PhParticleSystem::prepare's.
  void prepareParticles(
      const PhMatrix4f &matrix, PhParticleSystem::Source source = {},
      const PhMatrix4f &sourceMatrix = PhMatrix4f::Identity(),
      PhGpuCommandBuffer *commands = nullptr,
      const std::vector<PhParticlePlayback::Follow> &followers = {}) {
    source.byBrightness = _sourceArea == PhParticleSourceArea::Bright;
    source.colored = _sourceColor;
    _playback.emitter().matrix = matrix;
    _playback.emitter().sourceMatrix = sourceMatrix;
    _playback.prepare(_particles.get(), source, commands, followers);
    _status.report(_playback.diagnostic());
  }
  // As one born of another's particles, which prepares it with its own:
  // prepareParticles is not for it, but then reportFollowed.
  PhParticlePlayback::Follow asFollower(const PhMatrix4f &matrix,
                                        const PhMatrix4f &sourceMatrix) {
    _playback.emitter().matrix = matrix;
    _playback.emitter().sourceMatrix = sourceMatrix;
    PhParticlePlayback::Follow follow;
    follow.playback = &_playback;
    follow.particles = _particles.get();
    follow.colored = _sourceColor;
    return follow;
  }
  void reportFollowed(const PhDiagnostic &instead = {}) {
    _status.report(instead.message.empty() ? _playback.diagnostic() : instead);
  }
  // What bore it is gone, and with it the time that passed.
  void stopFollowing(const PhDiagnostic &why) {
    _playback.stop();
    _playback.restart();
    _status.report(why);
  }
  // What they run into, before prepareParticles; `across` is how many metres
  // across one of size 1 is drawn, but for this emitter's own scale, and `unit`
  // how many one of the space they move in is.
  void setColliders(std::vector<PhParticleSystem::Collider> colliders,
                    float across, float unit) {
    _playback.emitter().colliders = std::move(colliders);
    _playback.emitter().metres = across * _sizeScale;
    _playback.emitter().unit = unit;
  }
  // What moves them, before prepareParticles; in an order of their own, for
  // what they add up to not to depend on how the scene came to be.
  void setForces(std::vector<PhParticleSystem::Force> forces) {
    std::ranges::sort(forces, {}, &PhParticleSystem::Force::id);
    _playback.emitter().forces = std::move(forces);
  }
  // A recording says where they are: no time passes for them.
  bool isReplayed() const { return _isReplayed; }
  void setReplayedParticles(bool replayed) {
    if (std::exchange(_isReplayed, replayed) != replayed)
      _playback.endShow();
  }
  bool showParticles(const PhParticleSystem::State &state, float later) {
    return _playback.show(_particles.get(), state, later);
  }
  // The source texture as one, to be placed by the kind.
  PhParticleSystem::Source textureSource() const {
    PhParticleSystem::Source source;
    source.kind = PhParticleSystem::Source::Kind::Texture;
    if (auto *texture = _sourceTexture.get();
        texture && texture->isGpuReady()) {
      source.texture = texture->gpuTexture();
      source.sampler = texture->gpuSampler();
      source.premultiplied = texture->isPremultiplied();
    }
    return source;
  }
  // Those alive go on; held still, the moment shown is worked out again.
  void sourceChanged(const char *property) {
    if (!isPlaying())
      _playback.restart();
    this->notifyPropertyChanged(property);
  }
  // Where each has its copy of a mesh (PhParticleSystem::placements), with
  // this emitter's size and tint. After prepareParticles.
  void placeParticles(const PhMatrix4f &model) {
    _playback.place({model, _sizeScale, _tint});
  }
  // Before the pass `view` is drawn in, where the near ones go over the far.
  void sortParticles(PhGpuCommandBuffer &commands,
                     const PhParticleSystem::View &view) {
    _playback.sort(commands, view);
  }
  // `view` as the pass that is open has it; the size and the tint are
  // multiplied by this emitter's.
  void drawParticles(PhGpuCommandBuffer &commands,
                     PhParticleSystem::View view) {
    view.sizeScale *= _sizeScale;
    view.tint = view.tint * _tint;
    _playback.draw(commands, view, _particles.get());
  }

  void onStart() override {
    Base::onStart();
    _playback.stop();
    if (_playOnStart)
      play();
  }
  void onStop() override {
    stop();
    _playback.release();
    Base::onStop();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    if (!_isReplayed)
      _playback.advance(deltaTime);
  }

private:
  template <typename V> void set(V &held, const V &value, const char *name) {
    if (held == value)
      return;
    held = value;
    this->notifyPropertyChanged(name);
  }

  PhRef<PhParticleResource> _particles;
  PhParticleSpace _space = PhParticleSpace::World;
  PhRef<Node> _source;
  PhRef<PhTextureResource> _sourceTexture;
  PhParticleSourceArea _sourceArea = PhParticleSourceArea::Opaque;
  bool _sourceColor = true;
  float _sizeScale = 1.0f;
  PhColor _tint{1.0f, 1.0f, 1.0f, 1.0f};
  uint32_t _forceMask = 0xffffffffu;
  bool _playOnStart = true;
  PhParticlePlayback _playback;
  bool _isReplayed = false;
  std::optional<double> _lastMoment; // PhScene::contentTime
  PhStatus _status;
};

// What it has in common, on the type of one kind. `source` is what the kind
// says of its property of that name.
template <typename T>
void phRegisterParticleHost(PhType<T> &type, const char *source) {
  type.typeMeta(PhMeta::NodePreset, "Particles")
      .typeMeta(PhMeta::Description,
                "Sends out the particles of an asset from where its node is.")
      .property("particles", &T::particles, &T::setParticles)
      .meta(PhMeta::Description, "The kind of particle to send out.")
      .property("playing", &T::isPlaying, &T::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for them. Works while the scene is stopped, "
            "to try them out.")
      .readOnlyProperty("status", &T::status)
      .meta(PhMeta::Description, "How the emitter is doing.")
      .property("space", &T::space, &T::setSpace)
      .meta(PhMeta::Description,
            "World lets each go its own way, so a moving emitter leaves a "
            "trail; Local moves them all with the node.")
      .property("source", &T::source, &T::setSource)
      .meta(PhMeta::Description, source)
      .property("sourceTexture", &T::sourceTexture, &T::setSourceTexture)
      .meta(PhMeta::Description,
            "A picture to send them out from in place of the asset's shape: "
            "an image, a camera, a person cut out of one.")
      .property("sourceArea", &T::sourceArea, &T::setSourceArea)
      .meta(PhMeta::Description,
            "Where of a picture they come from: Opaque is all it covers, "
            "Bright its lights the most.")
      .property("sourceColor", &T::sourceColor, &T::setSourceColor)
      .meta(PhMeta::Description,
            "They take the colour of where they are born, times their own.")
      .property("rateScale", &T::rateScale, &T::setRateScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "A factor on how many are born: 0 stops them coming, and those "
            "alive live on.")
      .property("speedScale", &T::speedScale, &T::setSpeedScale)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "A factor on how fast they set off.")
      .property("sizeScale", &T::sizeScale, &T::setSizeScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "A factor on how large they are.")
      .property("tint", &T::tint, &T::setTint)
      .meta(PhMeta::Description, "What multiplies their colour.")
      .property("forceMask", &T::forceMask, &T::setForceMask)
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move them, a bit for each "
            "group; 0 for none.")
      .property("seed", &T::seed, &T::setSeed)
      .meta(PhMeta::Description,
            "What their randomness follows from: the same seed is the same "
            "particles every time.")
      .property("loop", &T::loop, &T::setLoop)
      .meta(PhMeta::Description,
            "Goes on for as long as it plays. Off, it sends them out for "
            "Emit Duration and ends when the last has died.")
      .property("emitDuration", &T::emitDuration, &T::setEmitDuration)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it sends them out, and with Loop how often the burst "
            "comes again.")
      .property("playbackRate", &T::playbackRate, &T::setPlaybackRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast their time goes: 0.5 is slow motion.")
      .property("playOnStart", &T::playOnStart, &T::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &T::position)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it has been playing.")
      .readOnlyProperty("liveCount", &T::liveCount)
      .meta(PhMeta::Description,
            "How many there are, with those that died a little early still "
            "counted.")
      .method("play", &T::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &T::pause)
      .meta(PhMeta::Description, "Holds them where they are.")
      .method("stop", &T::stop)
      .meta(PhMeta::Description, "Clears them and goes back to the start.")
      .method("seek", &T::seek)
      .params({"seconds"})
      .meta(PhMeta::Description,
            "Shows them as they are that long after the start.");
}
