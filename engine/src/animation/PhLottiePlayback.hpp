#pragma once

#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>

class PhLottie;

// A Lottie animation being played: which moment of it is shown. Time passes
// when the owner says so, and once playAt() has set it going by the mix clock,
// so that it keeps with the sound it was started with.
class PH_API PhLottiePlayback : public PhTransport {
public:
  PhLottiePlayback();
  ~PhLottiePlayback() override;

  PhLottiePlayback(const PhLottiePlayback &) = delete;
  PhLottiePlayback &operator=(const PhLottiePlayback &) = delete;

  // Another one goes on from the same moment. Null for none.
  void setAnimation(std::shared_ptr<PhLottie> animation);
  PhLottie *animation() const { return _animation.get(); }

  // `seconds` have passed for the owner. Nothing unless playing.
  void advance(double seconds);
  // Which frame is shown, and those between two.
  float frame() const;
  // It is another one soon.
  bool isLive() const;

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _position; }
  double duration() const override;
  void setLoop(bool loop) override { _loop = loop; }
  bool loop() const override { return _loop; }
  // Below 0 it plays backwards.
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  // Its sounds are not played.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
  // What it was doing goes on until then.
  void playAt(double mixTime, double position) override;
  void nudge(double seconds) override;

private:
  // Where it is at a moment of the mix clock.
  struct Anchor {
    double clock = 0.0;
    double position = 0.0;
  };
  // Keeps to its length: round again, or over.
  void settle();
  void anchorHere();

  std::shared_ptr<PhLottie> _animation;
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _position = 0.0;
  double _rate = 1.0;
  bool _loop = true;
  std::optional<Anchor> _anchor;
  std::optional<Anchor> _next; // from playAt(), until its moment has come
  bool _waits = false;         // nothing goes on until then
};
