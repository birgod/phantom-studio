#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhMesh3d;

// How a thing breaks: into lumps, or as what it is made of does.
enum class PhBreakKind : uint8_t {
  Even,   // lumps of about one size
  Impact, // small ones where it was hit, larger ones further away
  Glass,  // a pane: cracks away from where it was hit, and rings about it
  Wood,   // splinters along the grain
  Bricks, // laid in rows, each row half a brick on
};

// What each piece is to have of a thing. Either all that is nearer to its seed
// than to any other, or all within its planes.
struct PH_API PhBreakCells {
  struct Plane {
    PhVector3f normal; // what it points to stays
    float offset = 0.0f;
  };
  std::vector<PhVector3f> seeds;
  // Along the grain things count as so many times nearer than they are, so
  // that the pieces are that much longer that way.
  PhVector3f grain{0.0f, 1.0f, 0.0f};
  float longer = 1.0f;
  // Convex, and none over another: without seeds.
  std::vector<std::vector<Plane>> cells;

  bool isNothing() const { return seeds.empty() && cells.empty(); }
};

struct PH_API PhBreakPattern {
  PhBreakKind kind = PhBreakKind::Even;
  int count = 30; // about; of all but bricks
  int seed = 0;
  // In the space of the mesh: where it was hit.
  PhVector3f center{0.0f, 0.0f, 0.0f};
  float focus = 0.6f; // 0 to 1: how much smaller the pieces are there
  PhVector3f grain{0.0f, 1.0f, 0.0f};
  float longer = 6.0f; // times as long as wide
  // Along the longer way of the thing, up, and through it. As many as fit are
  // made to fill it, each a little larger or smaller for that.
  PhVector3f brick{0.24f, 0.08f, 0.12f};

  // Whether it matters where it was hit, and how many pieces are asked for.
  bool isHit() const {
    return kind == PhBreakKind::Impact || kind == PhBreakKind::Glass;
  }
  bool isCounted() const { return kind != PhBreakKind::Bricks; }

  // The same for the same settings, wherever it runs. No more than `most`:
  // bricks are larger rather than more.
  PhBreakCells cellsOn(const std::shared_ptr<PhMesh3d> &mesh, int most) const;
};
