#pragma once

#include "calibration/PhCalibrationSolve.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class PhImage;
struct PhSegmentation;

// Things standing in space, from a depth camera's points and what a picture's
// segments (PhSegmentation) say they are. Points are in a level frame: the
// scene's axes (x right, y up, z forward, metres) with y along gravity -- a
// camera's axes levelled by its IMU, or a map's.

struct PhObject3d {
  // The class's index (PhSegment::label); -1 for a thing no segment named.
  int label = -1;
  float score = 0.0f;
  // Its upright box: its middle, how big it is along its own x, y (up) and z,
  // and how far it is turned about y (radians, as a node's yaw turns: its x
  // is (cos, 0, -sin) of it).
  PhVector3f centre = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f size = PhVector3f(0.0f, 0.0f, 0.0f);
  float yaw = 0.0f;
  std::vector<PhVector3f> points;
};

// Groups of points that touch: points in neighbouring cubes of `cell` (the 26
// around) are one group. Biggest first; groups of fewer than `minPoints` are
// left out. Indices into `points`.
PH_API std::vector<std::vector<uint32_t>>
phClusterPoints(const std::vector<PhVector3f> &points, float cell,
                uint32_t minPoints);

// The smallest upright box around `object.points`: along y their extent;
// across, the smallest rectangle around them seen from above, which lies
// along one of the edges of their outline.
PH_API void phUprightBox(PhObject3d &object);

// The floor: the lowest level surface (heights in steps of `tolerance`)
// holding at least `share` of the points, then a plane fitted through what
// is near it -- the level frame's up is a few degrees off on a moving camera,
// which is centimetres a couple of metres away. Facing up. Nothing when no
// surface does (a camera looking at a wall), or its plane leans more than 15
// degrees.
PH_API std::optional<PhPlane>
phFloorPlane(const std::vector<PhVector3f> &points, float tolerance = 0.03f,
             float share = 0.05f);

// What a depth picture's pixels are as points: every `stride`-th pixel each
// way, on a grid of columns x rows, nearer than `farthest` (0: any), carried
// from the camera's scene axes into the level frame by `cameraToLevel`.
struct PhDepthPoints {
  int columns = 0, rows = 0;
  std::vector<PhVector3f> points;
  // Each point's segment -- -1 for none, and for a pixel on a segment's
  // edge, where a mask bleeds onto what is behind.
  std::vector<int32_t> segments;
  // Each grid cell's point, -1 for a pixel with no reading.
  std::vector<int32_t> pointAt;
  // Where the camera is in the level frame.
  PhVector3f origin = PhVector3f(0.0f, 0.0f, 0.0f);
};

// `depth` is R32F metres along the optical axis, 0 for none. With
// `segmentation` (of the same picture; any size), the segment each point is
// in.
PH_API PhDepthPoints phDepthPoints(const PhImage &depth,
                                   const PhCameraIntrinsics &intrinsics,
                                   const PhMatrix4f &cameraToLevel, int stride,
                                   float farthest,
                                   const PhSegmentation *segmentation);

struct PhObjects3dOptions {
  // Two neighbouring readings are one thing unless the line between them is
  // within this many degrees of the farther one's ray: a jump in depth from
  // one thing to what is behind it. A surface seen at a slant is still one
  // (Bogoslavskyi and Stachniss, 2016). A table top seen from just above
  // it is a slant of a few degrees.
  float jumpAngle = 5.0f;
  // Neighbours nearer each other than this (metres) are one thing whatever
  // the angle: a depth camera's noise along its rays would otherwise cut a
  // far wall into crumbs.
  float joinDistance = 0.05f;
  // Fewer points, or smaller every way than `smallest` (metres), is no thing.
  uint32_t minPoints = 40;
  float smallest = 0.1f;
  // Points less than this above the floor are the floor.
  float floorMargin = 0.04f;
  // A thing no segment names that is wider or taller than this is a wall or
  // a room's furniture, not a thing in it: left out. 0 keeps everything.
  float largest = 2.0f;
  // Things no segment names are found too.
  bool unnamed = true;
};

// The things a depth picture's points (phDepthPoints) hold, whatever is at
// or below `floor` (phFloorPlane) + floorMargin left out. Each segment's points
// are a thing of its class -- of an instance model, its biggest piece (the rest
// is what its mask bled onto); of a semantic model (`apart`), each piece, so
// two people touching in the picture are two. The rest, in pieces, are things
// of no class. Biggest first.
PH_API std::vector<PhObject3d>
phFindObjects3d(const PhDepthPoints &seen, const PhSegmentation *segmentation,
                bool apart, const std::optional<PhPlane> &floor,
                const PhObjects3dOptions &options);

// Things that stay where they are (a map's), as tracked objects keeping their
// ids from one update to the next: one of the same class near where one was
// -- half a metre, or half its size -- is the same. Each stands where its box's
// bottom is, its class named by `names` (PhClassNames). Not thread safe.
class PH_API PhStandingObjects {
public:
  std::vector<PhTrackedObject> update(const std::vector<PhObject3d> &things,
                                      const std::vector<std::string> &names);
  void clear();

private:
  std::vector<PhTrackedObject> _last;
  int _next = 1;
};
