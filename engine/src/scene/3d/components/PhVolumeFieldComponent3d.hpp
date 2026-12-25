#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhTransportProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumePlayback.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <optional>
#include <vector>

// Smoke in a box round its node (PhVolumeSolver), let in by the scene's Field
// Emitters that reach into it. Played like any other content: by the scene, a
// timeline, or its own buttons while the scene is stopped.
//
// It is lit and stands in the shadows of the scene and in its own; it casts
// none. It moves as a whole with its node, whose scale stretches it. Of others
// that let light through it is before or behind all at once, by the tree's
// order.
class PH_API PhVolumeFieldComponent3d : public PhComponent3d,
                                        public PhTransportProvider {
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

  float opacity() const { return _opacity; }
  void setOpacity(float opacity);
  const PhColor &tint() const { return _tint; }
  void setTint(const PhColor &tint);
  int steps() const { return _steps; }
  void setSteps(int steps);
  // The groups of the emitters it takes (PhFieldEmitterComponent3d::group).
  uint32_t emitterMask() const { return _emitterMask; }
  void setEmitterMask(uint32_t mask);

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

  PhTransport *transport() override { return &_playback; }

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  bool drawsInPass(PhRender3dPass pass) const override;
  bool readsSceneDepth() const override;
  void render3d(const PhRender3dContext &context) override;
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

  Settings _settings;
  float _opacity = 8.0f;
  PhColor _tint{1.0f, 1.0f, 1.0f, 1.0f};
  int _steps = 128;
  uint32_t _emitterMask = 0xffffffffu;
  bool _playOnStart = true;
  PhVolumePlayback _playback;
  std::optional<double> _lastMoment; // PhScene::contentTime
  PhStatus _status;
};
