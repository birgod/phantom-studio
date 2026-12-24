#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// The time of what is seen and heard: the scenes' contents, the mix, the
// movies. It is PhHostClock's until someone drives it, one frame after another
// (PhMovieRender): then it stands still while a frame is made, however long
// that takes, and the frame is of exactly that moment.
//
// ⚠️ Only for what a frame shows. A wait's deadline, a sensor's stamp and a
// measured latency are real time, PhHostClock's: a deadline on a clock that
// stands still never comes.
//
// Driven from before anything plays to the end of the process: the mix then
// opens no device and the outputs stay closed.
class PH_API PhShowClock {
public:
  // Nanoseconds. Any thread.
  static int64_t now();
  static bool isDriven();
  // Sets the time, on from the last one.
  static void drive(int64_t timeNs);

  // What the scenes' contents (a noise, a shader's time) count, at `showNs` of
  // now(): the seconds since the first time it was asked, so that what several
  // scenes show moves as one. While this machine follows another (PhShowGroup),
  // the seconds of that one.
  static double contentSeconds(int64_t showNs);
  // The moment it counts from by itself.
  static int64_t contentOrigin();
  // Where else the seconds come from; nothing from there leaves it to itself.
  // Asked from any thread. Null: from nowhere else.
  using Content = std::function<std::optional<double>(int64_t showNs)>;
  static void shareContent(Content content);

  // While a scene starts: how long the same one has run already on the machine
  // this one follows, for what counts from its beginning (a Time node). Nothing
  // on any other thread, and at any other time.
  static double headStart();
  class PH_API HeadStart {
  public:
    explicit HeadStart(double seconds);
    ~HeadStart();
    HeadStart(const HeadStart &) = delete;
    HeadStart &operator=(const HeadStart &) = delete;

  private:
    double _before;
  };

  // How far ahead to say when something starts, so that everyone hears of it
  // in time. Driven, everyone has: nothing.
  static double lead(double seconds) { return isDriven() ? 0.0 : seconds; }

  // Driven, waits until `ready` answers true, for what makes a frame's content
  // on a thread of its own. True at once on the real clock, where a frame is
  // made of what there is.
  //
  // What does not come within patience() is left out of this frame, named in
  // takeLate(), and not waited for again until it has been ready once: a
  // broken movie would otherwise cost that long every frame.
  static bool waitUntil(const std::string &what,
                        const std::function<bool()> &ready);
  static std::vector<std::string> takeLate();
  static std::chrono::milliseconds patience();
  static void setPatience(std::chrono::milliseconds patience);
};
