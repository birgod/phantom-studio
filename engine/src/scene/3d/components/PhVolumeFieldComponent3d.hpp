#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhAirGrid.hpp"
#include "render/PhSmokeRecord.hpp"
#include "render/PhSmokeShadows.hpp"
#include "render/PhVolumeDraw.hpp"
#include "render/PhVolumeFlow.hpp"
#include "render/PhVolumePlayback.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class PhVolumeMaterialResource;

// Smoke in a box round its node (PhVolumeSolver), let in by the scene's Field
// Emitters that reach into it. The scene's Particle Forces and colliders act on
// it as on particles. Played like any other content: by the scene, a
// timeline, or its own buttons while the scene is stopped.
//
// It is lit and stands in the shadows of the scene and in its own; it takes
// light from things and floors, though not from other smoke. It moves as a
// whole with its node, whose scale stretches it. Of others that let light
// through it is before or behind all at once, by the tree's order.
class PH_API PhVolumeFieldComponent3d : public PhComponent3d,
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

  // What it looks like: plain smoke without one. The opacity and the tint here
  // multiply the material's.
  PhRef<PhVolumeMaterialResource> material() const;
  void setMaterial(PhRef<PhVolumeMaterialResource> material);
  float opacity() const { return _opacity; }
  void setOpacity(float opacity);
  const PhColor &tint() const { return _tint; }
  void setTint(const PhColor &tint);
  // Metres from the sides of the box that it gets thinner in.
  float edgeSoftness() const { return _edgeSoftness; }
  void setEdgeSoftness(float metres);
  int steps() const { return _steps; }
  void setSteps(int steps);
  bool castShadows() const { return _castShadows; }
  void setCastShadows(bool castShadows);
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

  // What is there to see of it, calculated or played back, as
  // PhVolumeSolver::smoke; null for nothing. And how, but for the view.
  PhGpuTexture *shownSmoke() const;
  PhVolumeDraw drawnBox() const;

  // What gets in the way of the scene's lights: nothing while it is stopped or
  // casts no shadows.
  std::optional<PhSmokeCaster> shadowCaster() const;

  PhTransport *transport() override { return &_playback; }

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  bool drawsInPass(PhRender3dPass pass) const override;
  bool readsSceneDepth() const override;
  void prepareView3d(const PhRender3dContext &context) override;
  void render3d(const PhRender3dContext &context) override;
  // In a view's masks alone: what light it stops is not all or nothing
  // (shadowCaster).
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  void onActiveInHierarchyChanged(bool active) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  template <typename V>
  void set(V &held, const V &value, const char *property) {
    if (held == value)
      return;
    held = value;
    notifyPropertyChanged(property);
  }
  // All that reach into it, in an order of their own.
  std::vector<PhVolumeSolver::Source> sources() const;
  PhDiagnostic diagnostic(size_t sources) const;
  PhVolumeDraw drawIn(const PhRender3dContext &context) const;

  Settings _settings;
  float _opacity = 8.0f;
  PhColor _tint{1.0f, 1.0f, 1.0f, 1.0f};
  float _edgeSoftness = 0.4f;
  int _steps = 128;
  bool _castShadows = true;
  PhRef<PhVolumeMaterialResource> _material;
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
  PhVolumeLight _light;
  std::optional<double> _lastMoment; // PhScene::contentTime
  PhStatus _status;
};
