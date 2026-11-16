#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

/**
 * @brief The refresh of one display, as it actually happens
 *
 * A display shows a new picture only at its vertical blank, and keeps its own
 * time doing so: "60Hz" is 60.002 on one panel, 59.94 on the next, and never
 * the computer's clock. A scene stepping on the computer's clock at the same
 * nominal rate slides slowly through the display's refresh. While its frames
 * land mid-refresh nothing shows; each time they drift across a blank, the
 * spread of a frame's timing puts two of them in one refresh and none in the
 * next -- a frame shown twice and one never, again and again until the drift
 * has passed. Waiting for each new frame does not help: what has to agree is
 * the two clocks.
 *
 * So this watches the display's blanks themselves -- one thread per display,
 * shared by everything on it -- and gives the refresh period and a blank to
 * count from, filtered against the thread's wake-up jitter. (Where the system
 * says when a blank was or will be, as Linux and macOS do, there is no jitter
 * to filter.) A scene drawing for
 * the display times its steps from it (PhSceneRuntime), and the output
 * presenting there reports where its frames landed (presented), which sets
 * where in the refresh those steps begin: far enough ahead of a blank that the
 * frame is ready for it, by as much as the chain of scenes and the present
 * actually take.
 *
 * Times are PhFrameStamp::now() nanoseconds.
 */
class PH_API PhDisplayClock {
public:
  // The clock of the display a window is on (an SDL_Window *). Null where a
  // display's blanks cannot be had: on Linux when the display is not one the
  // kernel drives or cannot be told from another that it does (PhDrmVBlank),
  // on macOS when the window is on no screen. On macOS the window is asked
  // which screen it is on, so: the main thread.
  static std::shared_ptr<PhDisplayClock> forWindow(void *sdlWindow);
  // A clock nothing drives but blanked(): for tests.
  static std::shared_ptr<PhDisplayClock> manual();

  ~PhDisplayClock();
  PhDisplayClock(const PhDisplayClock &) = delete;
  PhDisplayClock &operator=(const PhDisplayClock &) = delete;

  // A vertical blank was seen at `timeNs`. The watcher thread's, or a test's.
  void blanked(int64_t timeNs);

  // Whether enough blanks have been seen, in a steady enough rhythm, to time
  // anything by.
  bool locked() const;
  int64_t periodNs() const;
  double refreshHz() const;
  // The first blank after `timeNs`.
  int64_t nextBlank(int64_t timeNs) const;

  // When a step after one begun at `previousNs` should begin, for a scene that
  // steps once every `refreshes` blanks: at the step phase past a blank, half a
  // step after the previous one at the earliest, and never more than half a
  // refresh in the past -- a step that ran late starts the next at once rather
  // than skipping a refresh. Skipping one is a frame never drawn; starting late
  // is usually still in time, since presents aim at the middle of a refresh.
  int64_t nextStep(int64_t previousNs, int64_t nowNs, int refreshes = 1) const;
  // Where in the refresh those steps begin, relative to a blank.
  int64_t stepPhaseNs() const;

  // An output frame handed to this display at `timeNs`. Moves the step phase
  // a little toward putting the presents mid-refresh: away from both blanks,
  // so that neither a frame a little late nor one a little early lands in
  // another refresh than the one it was meant for.
  void presented(int64_t timeNs);

private:
  PhDisplayClock();
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
