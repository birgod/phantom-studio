#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeSolver.hpp"

#include <vector>

// Smoke being played: the clock and the PhVolumeSolver that keeps up with it.
//
// Live, a picture that comes too late for all of its steps leaves some out, and
// the smoke is slower than it should be rather than the picture slower still.
// In a movie render (PhShowClock::isDriven) none is ever left out.
class PH_API PhVolumePlayback : public PhTransport {
public:
  // Steps a frame at most while it plays, and while it makes up for a jump.
  static constexpr uint32_t LiveSteps = 4;
  static constexpr uint32_t JumpSteps = 8;

  // `seconds` have passed for the owner. Nothing unless playing.
  void advance(double seconds);
  // What acts on the smoke now, in the box's frame.
  struct Around {
    std::vector<PhVolumeSolver::Source> sources;
    std::vector<PhParticleSystem::Force> forces;
    std::vector<PhParticleSystem::Collider> colliders;
  };
  // The smoke of this moment, or on the way to it. Outside any render pass.
  void prepare(const PhVolumeSolver::Settings &settings, Around around);
  // The picture is not finished with itself: playing, or behind.
  bool isLive() const;
  PhDiagnostic diagnostic() const;
  const PhVolumeSolver &solver() const { return _solver; }
  // Null while it is stopped.
  PhGpuTexture *smoke() const;
  void release();

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override { _state = PhPlaybackState::Playing; }
  void pause() override;
  void stop() override;
  // Everything since the start is worked out again when it is before now, and
  // everything between when it is after.
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _position; }
  // It has no end.
  double duration() const override { return 0.0; }
  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  // Smoke makes no sound.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

private:
  PhVolumeSolver _solver;
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _position = 0.0;
  double _rate = 1.0;
  // Where steps were last left out.
  double _leftOutAt = -1.0;
  bool _makesUp = false; // for a jump
  bool _failed = false;
};
