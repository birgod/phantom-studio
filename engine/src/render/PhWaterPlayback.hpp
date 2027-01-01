#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhWaterChurn.hpp"
#include "render/PhWaterRipples.hpp"
#include "render/PhWaterWaves.hpp"

#include <vector>

// Water being played: the clock, the wind's waves at that moment and the
// ripples that keep up with it. While it is stopped the waves stand as they are
// at the start, and there are no ripples.
//
// A picture that comes too late for all the steps of the ripples leaves some
// out. In a movie render (PhShowClock::isDriven) none is ever left out.
class PH_API PhWaterPlayback : public PhTransport {
public:
  static constexpr uint32_t LiveSteps = 6; // a frame, at most

  // `seconds` have passed for the owner. Nothing unless playing.
  void advance(double seconds);
  void setWaves(const PhWaterWaves::Settings &waves) {
    _waves.setSettings(waves);
  }
  // What is in it now, in its own space.
  struct Around {
    std::vector<PhParticleSystem::Collider> colliders;
    PhWaterRipples::Points points;
  };
  // The water of this moment. Outside any render pass.
  void prepare(const PhWaterRipples::Settings &ripples, Around around);
  // The next picture is another: it plays, and something moves.
  bool isLive() const;
  PhDiagnostic diagnostic() const;
  const PhWaterWaves &waves() const { return _waves; }
  const PhWaterRipples &ripples() const { return _ripples; }
  void add(const PhWaterRipples::Drop &drop);
  // Where it splashes, for what is born of that. It is worked out from the
  // next picture on, and for as long as it is asked for in each.
  const PhWaterChurn &churn();
  void release();

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override { _state = PhPlaybackState::Playing; }
  void pause() override;
  void stop() override;
  // The waves are those of that moment at once; the ripples begin anew.
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _position; }
  // It has no end.
  double duration() const override { return 0.0; }
  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

private:
  PhWaterWaves _waves;
  PhWaterRipples _ripples;
  PhWaterChurn _churn;
  bool _isChurnAsked = false;
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _position = 0.0;
  double _rate = 1.0;
  bool _failed = false;
};
