#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"

#include <cstddef>
#include <memory>
#include <vector>

class PhParticleResource;

// An emitter being played: the asset, the clock and the particles
// (PhParticleSystem). What whoever shows particles shares; where they are
// shown, and when time passes, stays with the owner.
class PH_API PhParticlePlayback : public PhTransport {
public:
  PhParticlePlayback();
  ~PhParticlePlayback() override;

  PhParticlePlayback(const PhParticlePlayback &) = delete;
  PhParticlePlayback &operator=(const PhParticlePlayback &) = delete;

  // The owner's knobs on the emitter, and where it is.
  PhParticleSystem::Emitter &emitter() { return _emitter; }
  const PhParticleSystem::Emitter &emitter() const { return _emitter; }

  // `seconds` have passed for the owner. Nothing unless playing.
  void advance(double seconds);
  // Another that is born of this one's particles (PhParticleSystem::Follower):
  // it has this one's clock, whatever its own says.
  struct Follow {
    PhParticlePlayback *playback = nullptr;
    PhParticleResource *particles = nullptr;
    PhParticleEvent event = PhParticleEvent::Alive;
    float inherit = 0.0f;
    float splashFrom = 1.0f;
    bool colored = true;
    std::vector<Follow> followers;
  };

  // The particles of this moment on the GPU, with the emitter where emitter()
  // says and born on `source`. After everything has moved, outside any render
  // pass; `commands` as PhParticleSystem::prepare's. Those of `followers` too.
  void prepare(PhParticleResource *particles,
               const PhParticleSystem::Source &source = {},
               PhGpuCommandBuffer *commands = nullptr,
               const std::vector<Follow> &followers = {});
  // As PhParticleSystem's.
  void sort(PhGpuCommandBuffer &commands, const PhParticleSystem::View &view) {
    _system.sort(commands, view);
  }
  void draw(PhGpuCommandBuffer &commands, const PhParticleSystem::View &view,
            PhParticleResource *particles);
  bool place(const PhParticleSystem::Placing &placing) {
    return _system.place(placing);
  }
  PhParticleSystem::Points points() { return _system.points(); }
  // The picture is not finished with itself: playing, or behind.
  bool isLive() const;
  PhDiagnostic diagnostic() const;
  const PhParticleSystem &system() const { return _system; }
  // The moment shown is worked out again from nothing.
  void restart() { _system.clear(); }
  void release();

  // In place of prepare(): the particles as they were written down, `later`
  // seconds after (PhParticleSystem::showState), whatever the clock says. False
  // when the GPU would not, or that is none.
  bool show(PhParticleResource *particles, const PhParticleSystem::State &state,
            float later);
  // They are worked out again from now on.
  void endShow();

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _position; }
  // How long it emits, and for one that does not loop until the last has died.
  double duration() const override;
  void setLoop(bool loop) override { _emitter.loop = loop; }
  bool loop() const override { return _emitter.loop; }
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  // Particles make no sound.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

private:
  double end() const;
  // Has the system go by the asset now. False without one, or stopped.
  bool take(PhParticleResource *particles);
  std::vector<PhParticleSystem::Follower>
  lead(const std::vector<Follow> &followers);
  void led(const std::vector<Follow> &followers, PhGpuCommandBuffer *commands);

  PhParticleSystem _system;
  PhParticleSystem::Emitter _emitter;
  // What the graph has to do with the particles now. True when it is another
  // than before.
  bool takeGraph(const PhParticleResource &particles);

  std::shared_ptr<const PhParticleSettings> _settings;
  PhParticleSystem::Graph _graph;
  size_t _graphTextures = 0; // how many of those given are there
  PhDiagnostic _graphStatus;
  bool _hasAsset = false;
  bool _failed = false;
  bool _sourceReady = true;
  // How long those that follow can go on after the last of these has died.
  double _tail = 0.0;
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _position = 0.0;
  double _rate = 1.0;
};
