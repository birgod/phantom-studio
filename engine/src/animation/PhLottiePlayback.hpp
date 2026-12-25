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

  // Only this part of it, which is then all there is: moments and the length
  // are the part's. Nothing for the whole.
  struct Part {
    double start = 0.0; // in seconds
    double duration = 0.0;
    bool operator==(const Part &) const = default;
  };
  void setPart(std::optional<Part> part);
  // From its start, playing on if it did, also to its end.
  void restart();

  // How it is played, all of it at once.
  struct Course {
    std::optional<Part> part;
    double rate = 1.0; // below 0 backwards
    bool isLooping = true;
    int rounds = 0;          // of a loop, 0 for no end
    bool isBouncing = false; // there and back is one round
    bool isPlaying = true;
  };
  // From the moment of the animation it shows, if that is in the part and not
  // where it would be over at once; or from where the course begins.
  void take(const Course &course, bool fromStart = false);
  // Goes to a frame of the animation, or as near to it as the part has.
  void seekFrame(double frame);
  // As seen where such a course begins.
  float firstFrame(const Course &course) const;

  // `seconds` have passed for the owner. Nothing unless playing.
  void advance(double seconds);
  // What was played to its end since the last time this was asked.
  struct Played {
    int rounds = 0; // of a loop
    bool isOver = false;
  };
  Played takePlayed();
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
  float frameAt(const std::optional<Part> &part, double position) const;
  // Keeps to its length: round again, or over.
  void settle();
  void bounce(double seconds);
  // It came round so often. True if that was the last time.
  bool isOverAfter(double rounds);
  void anchorHere();

  std::shared_ptr<PhLottie> _animation;
  std::optional<Part> _part;
  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _position = 0.0;
  double _rate = 1.0;
  bool _loop = true;
  int _rounds = 0;
  bool _isBouncing = false;
  bool _isBack = false; // and on its way back
  int _done = 0;        // rounds of them
  Played _played;
  std::optional<Anchor> _anchor;
  std::optional<Anchor> _next; // from playAt(), until its moment has come
  bool _waits = false;         // nothing goes on until then
};
