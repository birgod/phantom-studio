#pragma once

#include "audio/dsp/PhAudioHandover.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <limits>
#include <memory>

/**
 * @brief What several sounds in the mix have in common: a level, and going on
 *
 * All that one scene plays is a stem, whichever buses it plays on. It fades in
 * and out as one, on the mix clock (PhAudioServer::mixTime), and held it is
 * silent and stands still: what is read of it when it goes on is what came
 * next.
 *
 * A sound becomes part of the stem whose Joining is alive, on the same thread,
 * as it is added to the mix. What plays it need not know.
 *
 * What works on a bus (an effect) hears a stem as it is; it is no part of one.
 */
class PH_API PhAudioStem {
public:
  static constexpr double kNever = std::numeric_limits<double>::infinity();
  // The least a sound cut off is let out over, in seconds.
  static constexpr double kCut = 0.005;

  // Its level over time, in seconds of the mix clock. Two that cross are as
  // loud together as each alone.
  struct Fade {
    double begin = -kNever;
    double fadeIn = 0.0;
    double end = kNever; // silent from here on
    double fadeOut = 0.0;
    double open = kNever; // as if there were no fade from here on

    bool operator==(const Fade &) const = default;
  };

  class PH_API Joining {
  public:
    explicit Joining(std::shared_ptr<PhAudioStem> stem);
    ~Joining();
    Joining(const Joining &) = delete;
    Joining &operator=(const Joining &) = delete;

  private:
    std::shared_ptr<PhAudioStem> _previous;
  };
  static std::shared_ptr<PhAudioStem> joining();

  // ── The one thread that conducts it ───────────────────────────────────────
  void setFade(const Fade &fade);
  const Fade &fade() const { return _told; }
  void setHeld(bool held) { _held = held; }
  bool isHeld() const { return _held; }

  // ── Audio thread ──────────────────────────────────────────────────────────
  // Once a block, `begin` being its first frame.
  void beginBlock(int64_t begin, int frames, int sampleRate);
  // Whether nothing of it is to be read in this block.
  bool isStill() const { return _from == 0.0f && _to == 0.0f; }
  // Whether it is heard in this block as it is.
  bool isOpen() const { return _isOpen; }
  void apply(float *samples, int channels) const;

private:
  double level(double time) const;

  std::atomic<bool> _held{false};
  Fade _told;
  PhAudioHandover<Fade> _fades;

  // The audio thread's.
  Fade _fade;
  double _begin = 0.0;
  int _frames = 0;
  int _rate = 48000;
  // For being held.
  float _from = 1.0f;
  float _to = 1.0f;
  bool _isOpen = true;
};
