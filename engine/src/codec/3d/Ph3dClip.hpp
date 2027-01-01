#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <string>
#include <vector>

// How a node stands, by its parent.
struct Ph3dPose {
  PhVector3f position{0.0f, 0.0f, 0.0f};
  PhQuaternionf rotation;
  PhVector3f scale{1.0f, 1.0f, 1.0f};
};

// Takes a transform apart; false when it is sheared, which is left out. What it
// flattens to a point keeps the rotation `out` came with.
PH_API bool ph3dPose(const Eigen::Matrix4d &matrix, Ph3dPose &out);

// Gathers how the nodes of a file go, for a format that says where each is at
// one time and the next, into one clip. What stands still is left out, and so
// are the keys the others go through by themselves. The times are the file's,
// in whatever unit it has.
class PH_API Ph3dClip {
public:
  // By the poses it has at those times.
  void addPoses(int node, const std::vector<double> &times,
                const std::vector<Ph3dPose> &poses);
  // As many values for each time as Ph3dDecodeChannel::values has.
  void add(int node, Ph3dDecodeChannel::Property property,
           const std::vector<double> &times, std::vector<float> values);

  // When the first of it moves; infinity when nothing does.
  double start() const;
  // Adds the clip, if anything moves: from `start`, with so many of the file's
  // times to a second.
  void finish(std::string name, double start, double perSecond,
              Ph3dDecodeResult &out);

private:
  struct Moving {
    Ph3dDecodeChannel channel;
    std::vector<double> times;
  };
  std::vector<Moving> _moving;
};
