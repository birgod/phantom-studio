#pragma once

#include "codec/3d/Ph3dClip.hpp"

#include <algorithm>
#include <limits>
#include <vector>

#include <pxr/usd/usd/stage.h>

// Gathers what moves on a stage into one clip that starts with it.
class PhUsdAnimation {
public:
  explicit PhUsdAnimation(const pxr::UsdStageRefPtr &stage);

  // When to look at something whose samples are at these times: at them, as
  // far as they lie in the stage's range, and at its ends. With `between`, at
  // each frame between two of them as well, for what does not go straight from
  // one to the next. Empty when it stands still.
  std::vector<double> timesFor(std::vector<double> samples, bool between) const;

  // What moves, in the stage's time codes.
  Ph3dClip clip;
  // Has the clip start no later than this, though nothing in it moves yet.
  void startBy(double time) { _first = std::min(_first, time); }
  // The seconds into the clip that is, once all that moves is known.
  double secondsAt(double time) const;
  // Adds the clip, if anything moves.
  void finish(std::string name, Ph3dDecodeResult &out);

private:
  double start() const;

  double _first = std::numeric_limits<double>::infinity();
  bool _ranged = false; // the stage says from when to when
  double _start = 0.0;
  double _end = 0.0;
  double _perSecond = 24.0;
};
