#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// What of a picture lies behind walls and the like. The few large solid things
// of a view are drawn by the CPU, their distance only, and a box is asked
// whether it is behind them all over. Of this picture and not of the one
// before, so nothing comes too late round a corner; and no answer has to come
// back from the GPU, so what is hidden costs nothing there or in recording it.
//
// It errs on the side of what is seen: what it calls hidden is, but for what
// would show through a gap of a pixel or less (two, in a picture larger than
// 2048x1024 or so).
class PH_API PhViewOccluders {
public:
  enum class Faces { Both, Front, Back };

  // Of a picture so large, made by `viewProjection`.
  PhViewOccluders(const PhMatrix4f &viewProjection, float width, float height);

  // Triangles that hide what is behind them, all but the `faces` that are not
  // drawn: those that are clockwise in the picture are its front. ⚠️ Nothing
  // that is drawn with holes, or elsewhere than here.
  void add(std::span<const PhMesh3d::Vertex> vertices,
           std::span<const uint32_t> indices, const PhMatrix4f &world,
           Faces faces);
  // Once all are there.
  void draw();

  // It hides nothing at all: there is no need to ask.
  bool isEmpty() const { return _isEmpty; }
  // Whether nothing in `box`, placed by `world`, can be seen. False for one
  // that is not valid.
  bool hides(const PhAABB &box) const { return isBehind(box, _toView); }
  bool hides(const PhAABB &box, const PhMatrix4f &world) const {
    return isBehind(box, _toView * world);
  }
  // The same, by the matrix from its coordinates to the picture's.
  bool isBehind(const PhAABB &box, const PhMatrix4f &transform) const;

private:
  static constexpr int kTile = 8; // samples, each way
  static constexpr float kFar = -std::numeric_limits<float>::infinity();

  // How near a point is: a number that changes evenly across the picture
  // for all of a plane: one over its distance, or less its depth where there
  // is no perspective.
  struct Corner {
    double x, y, nearness;
  };
  struct Triangle {
    Corner corners[3]; // from the top down
    // To the side for each sample down, along 0 to 2, 0 to 1 and 1 to 2.
    double slopes[3];
    // nearness at (0, 0) of the picture, and what a sample to the side adds
    float base, across, down;
  };

  void add(const Corner &a, const Corner &b, const Corner &c, Faces faces);

  PhMatrix4f _toView;
  bool _hasPerspective = true;
  // Samples, and how many there are to a pixel.
  int _width = 0;
  int _height = 0;
  float _scale = 1.0f;
  std::vector<Triangle> _triangles;
  // How near the furthest of a tile is.
  int _tilesAcross = 0;
  int _tilesDown = 0;
  std::vector<float> _tiles;
  bool _isEmpty = true;
};