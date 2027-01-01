#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

class PhFrameCacheReader;

enum class PhSimulationCacheMode {
  Live,     // it does nothing
  Record,   // writes down what is worked out while the scene plays
  PlayBack, // shows that in its place
};

// Writes down what is worked out under its node -- bodies, copies that are
// bodies, soft bodies, smoke and particles (PhCachedSimulation3d) -- and shows
// it again without working it out: a wall that takes a second for each of its
// frames plays as light as any animation, the same each time, forwards and
// backwards.
//
// What is under another cache's node is that one's. A replay is where this node
// is, wherever it was recorded; bodies in it still push others about.
class PH_API PhSimulationCacheComponent3d : public PhComponent3d,
                                            public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr const char *Extension = ".phcache";

  PhSimulationCacheComponent3d();
  ~PhSimulationCacheComponent3d() override;

  PhSimulationCacheMode mode() const;
  void setMode(PhSimulationCacheMode mode);
  bool isRecorder() const { return mode() == PhSimulationCacheMode::Record; }
  bool isPlayer() const { return mode() == PhSimulationCacheMode::PlayBack; }

  // Empty: one of this component's own among the project's assets.
  const std::string &path() const;
  void setPath(const std::string &path);
  std::string file() const;

  // The one that plays back what is of `component`, whether the scene plays or
  // not; null when it is worked out.
  static const PhSimulationCacheComponent3d *
  playerOf(const PhComponent3d &component);
  // Which track of the recording is of it: its own, or else one of its kind in
  // the same place. `component` is a PhCachedSimulation3d.
  std::optional<size_t> trackOf(const PhFrameCacheReader &recording,
                                const PhComponent3d &component) const;

  // ── Recording ─────────────────────────────────────────────────────────────
  // At most; a step in between is not written down.
  float frameRate() const;
  void setFrameRate(float rate);
  // Seconds; 0 for as long as the scene plays.
  float length() const;
  void setLength(float seconds);
  // Otherwise each step is worked out in full, and the scene as slow as that
  // is (PhScene::setTakesWholeSteps).
  bool keepsPace() const;
  void setKeepsPace(bool keeps);

  // ── Playing back ──────────────────────────────────────────────────────────
  // Below 0 it goes backwards.
  double rate() const;
  void setRate(double rate);
  bool loop() const;
  void setLoop(bool loop);
  bool playOnStart() const;
  void setPlayOnStart(bool play);
  bool isPlaying() const;
  void setPlaying(bool playing);
  double position() const;
  void setPosition(double seconds);
  // Of the recording that is played, or has been made so far.
  double duration() const;
  void play();
  void pause();
  void stop();
  void seek(double seconds);

  PhDiagnostic status() const;

  PhTransport *transport() override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onEnabledChanged(bool enabled) override;
};
