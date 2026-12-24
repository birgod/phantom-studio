#pragma once

#include "audio/PhMusicalClock.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

// The musical clock as a player among others, for a timeline to start and stop:
// its second 0 is the beginning of the music. A speed, a loop and a loudness it
// has none of; a tempo is the clock's own.
class PH_API PhMusicalTransport : public PhTransport {
private:
  PhMusicalClock &_clock;

  double quarterAt(double seconds) const {
    return seconds * _clock.tempo() / 60.0;
  }

public:
  // The clock is its server's, which outlives what plays.
  explicit PhMusicalTransport(PhMusicalClock &clock) : _clock(clock) {}

  void play() override { _clock.play(); }
  void pause() override { _clock.stop(); }
  void stop() override {
    _clock.stop();
    _clock.seek(0.0);
  }
  void seek(double seconds) override { _clock.seek(quarterAt(seconds)); }
  void playAt(double mixTime, double position) override {
    _clock.playAt(quarterAt(position), mixTime);
  }
  bool pauseAt(double mixTime) override {
    if (!_clock.isPlaying())
      return false;
    _clock.stopAt(mixTime);
    return true;
  }

  PhPlaybackState playbackState() const override {
    return _clock.isPlaying() ? PhPlaybackState::Playing
                              : PhPlaybackState::Paused;
  }
  double position() const override {
    return _clock.position() * 60.0 / _clock.tempo();
  }
  double duration() const override { return 0.0; }

  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double) override {}
  double rate() const override { return 1.0; }
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
};
