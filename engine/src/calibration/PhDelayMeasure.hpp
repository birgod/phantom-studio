#pragma once

#include "math/PhQuaternion.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// How late a tracker's readings are against a camera's picture, from the two
// moving together. Nothing has to be in view but something with detail in it,
// and no marks: the picture moves as the camera does.
//
// What moves the picture is a turn of the head, and the moment that turn shows
// in it is the moment it was made, plus however long the picture took to get
// here. So: how the picture moved between each two frames, against how the
// tracker says the camera turned over those same two moments -- read that many
// seconds earlier for each lag tried. The lag at which the two agree best is
// the one.

// How the picture moved between two frames, in pixels of the picture.
struct PhPictureStep {
  int64_t fromNs = 0;
  int64_t toNs = 0;
  float x = 0.0f; // of its content: + is to the right
  float y = 0.0f; // + is down
  // By how much it grew, as a fraction: what a zoom does.
  float scale = 0.0f;
};

// Measures the motion of whole pictures from their column and row profiles: an
// average per column shifts just as the picture does when it pans, a few
// thousand numbers instead of millions of pixels, and the left and right halves
// shifting apart is a zoom. It does not track anything in particular, so it
// needs no marks; what it cannot see is a blank wall.
class PH_API PhPictureMotionMeter {
public:
  PhPictureMotionMeter();
  ~PhPictureMotionMeter();

  // The motion since the last picture. False for the first, and for a picture
  // with nothing in it to follow.
  bool add(const PhImage &picture, int64_t timeNs, PhPictureStep &step);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

struct PhTurnSample {
  int64_t timeNs = 0;
  PhQuaternionf rotation = PhQuaternionf::Identity();
};

struct PhRingSample {
  int64_t timeNs = 0;
  float position = 0.0f;
};

struct PhDelaySolution {
  bool solved = false;
  std::string error;
  // How many seconds the tracker's reading of a moment comes before the picture
  // of it: what a Tracked Pose's or a Tracked Lens's delay is. Negative when
  // the picture comes first, which no delay can make up for.
  double seconds = 0.0;
  // How well the two agree there, 0 to 1 (correlation).
  double match = 0.0;
};

// From a pan and tilt of the camera. Lags from `shortest` to `longest` seconds
// are tried. Turning the camera regularly (a sine) agrees as well one period
// on: said rather than guessed at.
PH_API PhDelaySolution phMeasurePoseDelay(
    const std::vector<PhPictureStep> &steps,
    const std::vector<PhTurnSample> &turns, double shortest, double longest);

// The same for a zoom's ring against the picture growing.
PH_API PhDelaySolution phMeasureLensDelay(
    const std::vector<PhPictureStep> &steps,
    const std::vector<PhRingSample> &rings, double shortest, double longest);
