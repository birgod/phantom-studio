#pragma once

#include "cv/PhOpticalFlowProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// What is done with optical flow, whichever way found it
// (PhOpticalFlowProvider.hpp). Nothing here knows a library, an asset or a
// camera.
//
// A flow picture is RG32F: each pixel the (dx, dy) its part of the picture
// moved from one picture to the next, in the flow picture's own pixels, x
// right and y down as the picture. A flow picture smaller than the pictures it
// was found between says the motion at that size.

PH_API bool phIsFlow(const PhImage &image);

// The flow at a point of the flow picture (its pixels' centres at integers),
// between the four nearest; the edge's beyond the edge.
PH_API PhVector2f phFlowAt(const PhImage &flow, float x, float y);

// The flow at width x height: resampled between the nearest, the motions
// scaled to the new size.
PH_API std::shared_ptr<PhImage> phResizeFlow(const PhImage &flow, int width,
                                             int height);

// The largest motion in a flow picture, in its pixels.
PH_API float phLargestMotion(const PhImage &flow);

// How a flow is drawn in colour. Either way the hue is the direction and the
// strength how far.
enum class PhFlowColours : uint8_t {
  // The Middlebury benchmark's wheel: right red, down yellow-green, left cyan,
  // up purple; still is white.
  Wheel,
  // Hue the angle as OpenCV's tutorial draws it (right red, down
  // yellow-green, left cyan, up blue-purple), brightness the speed; still is
  // black -- nothing to see where nothing moves, as on a projector.
  Dark,
};

// A flow picture as colour (RGB8). `maxMotion` (flow pixels) is the full
// colour; 0 is the largest in the picture.
PH_API std::shared_ptr<PhImage>
phColorizeFlow(const PhImage &flow, float maxMotion = 0.0f,
               PhFlowColours colours = PhFlowColours::Wheel);

// A share of the picture, 0..1 from its top left.
struct PhFlowRegion {
  float x = 0.0f, y = 0.0f, width = 1.0f, height = 1.0f;
};

// How a region moved. Lengths are in the picture's widths (0.01 is a
// hundredth of it), so they read the same at any size the flow is found at.
// They are between the two pictures: per frame when every frame is looked at.
struct PhFlowMeasure {
  // The mean motion of what moves (faster than the threshold); 0 when
  // nothing does. x right, y down.
  PhVector2f motion = PhVector2f::Zero();
  // The mean length of every pixel's motion.
  float speed = 0.0f;
  // The share of the region that moves faster than the threshold.
  float activity = 0.0f;
  // The motion's angle, degrees: 0 right, 90 down, 180 left, -90 up.
  float direction = 0.0f;
};

PH_API PhFlowMeasure phMeasureFlow(const PhImage &flow,
                                   const PhFlowRegion &region, float threshold);

// The picture cut into columns x rows, each measured; row by row from the
// top left.
PH_API std::vector<PhFlowMeasure>
phMeasureFlowGrid(const PhImage &flow, int columns, int rows, float threshold);

// A picture as a way takes it: RGB8, its shorter side `resolution` pixels (0,
// or larger than it is, the picture's own), shrunk by averaging each output
// pixel's footprint so a finer picture does not shimmer.
PH_API std::shared_ptr<const PhImage>
phFlowPicture(const std::shared_ptr<const PhImage> &picture, int resolution);

// A dense way run over pictures one after another: the flow from each to the
// next. Not to be run from two threads at once.
class PH_API PhFlowSequence {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhFlowSequence(std::unique_ptr<PhDenseFlowStep> step);
  ~PhFlowSequence();

  // The flow from the last picture to this one, at `resolution`
  // (phFlowPicture). False with no error for the first picture, or the first
  // of another size; false with the reason when the way could not run.
  bool push(const std::shared_ptr<const PhImage> &picture, int resolution,
            std::shared_ptr<PhImage> &flow, std::string &error);
  // The next picture is the first.
  void reset();
  // The way's own time on the last pair, in milliseconds.
  float milliseconds() const;
};

// A dense way as a points way: each point where the flow takes it. The flow is
// found at the pictures' own size.
PH_API std::unique_ptr<PhPointFlowStep>
phPointsThroughFlow(std::unique_ptr<PhDenseFlowStep> dense);

struct PhTrackedPoint {
  PhVector2f position = PhVector2f::Zero();
  // Lost points stay where they were last seen, and are not followed again
  // until the tracker is given points anew.
  bool found = true;
  // How far the point lands from where it started when followed back (the
  // forward-backward check), in pixels; 0 when not checked.
  float error = 0.0f;
};

// Points followed through pictures one after another. Not to be run from two
// threads at once.
class PH_API PhPointTracker {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhPointTracker(std::unique_ptr<PhPointFlowStep> step);
  ~PhPointTracker();

  // Points to follow, in the pixels of the next picture it is given (where
  // they are): from that picture on.
  void seed(std::vector<PhVector2f> points);
  // A point followed forward and back that lands further than this from
  // where it started is lost (a point on something that went behind
  // something else); 0 does not check, and takes half the time.
  void setMaxError(float pixels);

  // The points where they are in this picture. False with the reason when
  // the way could not run; the points stay as they were.
  bool track(const std::shared_ptr<const PhImage> &picture, std::string &error);
  const std::vector<PhTrackedPoint> &points() const;
  int foundCount() const;
  // The way's own time on the last picture, in milliseconds.
  float milliseconds() const;
};
