#pragma once

#include <codec/3d/PhBvh.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>

#include <deque>
#include <vector>

// A motion that goes on: generated parts played one after another, each
// continuing from where the one before ends. Frames are appended as parts
// arrive and dropped once played. When playing catches up with what has
// arrived it holds the last frame and waits -- the next part continues from
// that frame, so nothing jumps when it comes.
//
// Not thread-safe: whoever shares one between a generating thread and a
// playing one locks around it.
class PhKimodoPerformance {
public:
  struct Pose {
    std::vector<PhQuaternionf> rotations; // per joint, from the rest
    PhVector3f root = PhVector3f::Zero();
  };

  // The frames of `take` after the playhead's last. A take that continues
  // the last frame (generated from it) repeats it as its first: `continues`
  // leaves that one out. The first take sets the skeleton.
  void append(const PhBvhTake &take, bool continues);
  void clear();

  bool empty() const { return _frames.empty(); }
  // Not played yet, in seconds: from the playhead to the last frame.
  double ahead() const;
  // Whether playing has caught up and holds the last frame.
  bool waiting() const;

  void advance(double seconds);
  // The pose at the playhead, between the frames either side.
  bool pose(Pose &out) const;

  // The last frame as a one-frame take, to generate the next part from.
  PhBvhTake last() const;
  const std::vector<PhBvhJoint> &joints() const { return _joints; }

private:
  struct Frame {
    std::vector<PhQuaternionf> rotations;
    PhVector3f root;
  };
  std::vector<PhBvhJoint> _joints;
  double _frameTime = 1.0 / 30.0;
  std::deque<Frame> _frames;
  // Frames from the front: where playing is.
  double _playhead = 0.0;
};
