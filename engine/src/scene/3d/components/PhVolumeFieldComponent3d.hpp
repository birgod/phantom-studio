#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransportProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhAirGrid.hpp"
#include "render/PhSmokeRecord.hpp"
#include "render/PhVolumeFlow.hpp"
#include "render/PhVolumePlayback.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhDrawnVolume3d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// Smoke in a box round its node (PhVolumeSolver), let in by the scene's Field
// Emitters that reach into it. The scene's Particle Forces and colliders act on
// it as on particles. Played like any other content: by the scene, a
// timeline, or its own buttons while the scene is stopped.
class PH_API PhVolumeFieldComponent3d : public PhDrawnVolume3d,
                                        public PhTransportProvider,
                                        public PhCachedSimulation3d {
public:
  using Settings = PhVolumeSolver::Settings;

  PhVolumeFieldComponent3d();
  ~PhVolumeFieldComponent3d() override;

  // How it is worked out. `up` is the world's, whatever it says there.
  const Settings &settings() const { return _settings; }
  template <typename V>
  void change(V Settings::*member, V value, const char *property) {
    set(_settings.*member, value, property);
  }

  // The groups of the emitters it takes (PhFieldEmitterComponent3d::group).
  uint32_t emitterMask() const { return _emitterMask; }
  void setEmitterMask(uint32_t mask);
  // As a particle emitter's (PhParticleHost): the groups of the forces that
  // blow it about, and the layers of the colliders it goes round.
  uint32_t forceMask() const { return _forceMask; }
  void setForceMask(uint32_t mask);
  uint32_t collisionMask() const { return _collisionMask; }
  void setCollisionMask(uint32_t mask);

  double playbackRate() const { return _playback.rate(); }
  void setPlaybackRate(double rate);
  bool playOnStart() const { return _playOnStart; }
  void setPlayOnStart(bool playOnStart);
  bool isPlaying() const { return _playback.isPlaying(); }
  void setPlaying(bool playing);
  void play();
  void pause();
  void stop();
  void seek(double seconds);
  double position() const { return _playback.position(); }
  PhDiagnostic status() const { return _status.get(); }
  const PhVolumeSolver &solver() const { return _playback.solver(); }
  // Its air as it was last worked out, in its box's frame; none while it is
  // stopped.
  PhVolumeFlow air() const;
  // The same where the CPU can ask for it, for what physics moves: of a picture
  // or two before, and of the last one in a movie render. It comes from the GPU
  // only while someone asks, so the first time there is none.
  const std::shared_ptr<const PhAirGrid> &airRead() const;

  // ── PhCachedSimulation3d ──────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Smoke"; }
  bool isRecordedFromGpu() const override { return true; }
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  // Replayed there is no air: nothing goes along with it.
  void setReplayed(bool replayed) override;
  bool showRecord(const Replay &replay) override;

  // ── PhDrawnVolume3d ───────────────────────────────────────────────────────
  // Worked out or played back.
  PhGpuTexture *shownSmoke() const override;
  PhVolumeDraw drawnBox() const override;
  PhMatrix4f boxMatrix() const override;
  PhVector3f boxSize() const override { return _settings.size; }

  PhTransport *transport() override { return &_playback; }

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  void onActiveInHierarchyChanged(bool active) override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  // All that reach into it, in an order of their own.
  std::vector<PhVolumeSolver::Source> sources() const;
  PhDiagnostic diagnostic(size_t sources) const;

  Settings _settings;
  uint32_t _emitterMask = 0xffffffffu;
  uint32_t _forceMask = 0xffffffffu;
  uint32_t _collisionMask = 0xffffffffu;
  bool _playOnStart = true;
  PhVolumePlayback _playback;
  PhAirReader _air;
  mutable int _airAsked = 0; // for so many pictures more
  double _preparedAt = 0.0;  // position() as of the smoke there is
  bool _isReplayed = false;
  PhRecordedSmoke _recorded;
  // Of whichever is shown.
  const PhVolumeSolver::Grid &shownGrid() const;
  std::optional<double> _lastMoment; // PhScene::contentTime
  PhStatus _status;
};
