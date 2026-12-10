#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

struct PhDepthFrame;

// A moving robot's depth camera, in its map: the points of a depth frame
// carried into the map's frame by the camera's pose there, their heights
// taken from the floor the depth sees. A SLAM pose's tilt is a few degrees off
// after a turn, which lifts or sinks a point 1.5 m away by up to 8 cm; and a
// map finds its floor from voxels, a few centimetres off. So heights are
// measured from the plane the frame's floor lies on (phFloorPlane), when it
// lies within `floorSearch` of the map's floor under the camera; else from
// the height most points share there (phFloorFromPoints); else from the
// map's floor.
struct PhLevelledDepth {
  // The scene's axes in the map's frame; a point's height over the floor is
  // y - floorY.
  std::vector<PhVector3f> points;
  // Each point as the camera saw it, in its scene axes (x right, y up, z
  // forward): where it was in the view.
  std::vector<PhVector3f> inCamera;
  float floorY = 0.0f;
  // The floor's height under the camera as the depth sees it (the map's when
  // not seen), and how far the plane it lies on leans against the pose's up,
  // degrees (0 without a plane).
  float floor = 0.0f;
  bool floorSeen = false;
  float tilt = 0.0f;
};

// Every `stride`-th pixel each way, nearer than `maxDepth` metres along the
// view. `cameraRotation` turns the camera's scene axes (x right, y up, z
// forward) into the map's.
PH_API PhLevelledDepth phLevelledDepth(const PhDepthFrame &depth,
                                       const PhVector3f &cameraPosition,
                                       const PhQuaternionf &cameraRotation,
                                       float mapFloorY, int stride,
                                       float maxDepth,
                                       float floorSearch = 0.15f);
