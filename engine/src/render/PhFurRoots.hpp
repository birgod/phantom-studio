#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class PhMesh3d;

// Where the strands of a fur grow on a mesh and how they lie there, which
// stays as it is while the mesh bends. They are spread evenly, and the first
// few of them are so, too: a view that needs fewer draws those.
//
// A few are its guides. Only these swing, and every strand does as the nearest
// of them do.
class PH_API PhFurRoots {
public:
  // Points along a guide, the first at the skin.
  static constexpr uint32_t Knots = 8;
  static constexpr uint32_t MostStrands = 2000000;
  static constexpr uint32_t MostGuides = 20000;

  struct Groom {
    uint32_t count = 100000;
    uint32_t guides = 1500;
    int materialSlot = -1; // of the mesh, where it grows; -1: all of it
    uint32_t seed = 0;
    // The way it lies, in the mesh's own space, and by how many degrees each
    // strand may be off it.
    PhVector3f comb{0.0f, -1.0f, 0.0f};
    float combSpread = 10.0f;
    float lean = 0.5f; // 0 stands up, 1 lies on the skin
    float bend = 0.3f; // and how much further down its tip is
    // How soon it goes the way of the comb whatever the skin does, over which
    // it then lies: 0 never, as fur, 1 at once, as long hair.
    float hang = 0.0f;
    float length = 0.0f; // metres, for that alone
    // How far from the nearest line it grows, in metres; 0 is everywhere.
    float reach = 0.0f;
    // How far apart the middles of clumps are, in metres; 0 for none.
    float clumpSize = 0.0f;
    // Metres that one of the mesh's units is.
    float unit = 1.0f;
    bool operator==(const Groom &) const = default;
  };
  // Lines in the mesh's space, each of at least two points: where there are any
  // they are the guides, and say how the fur lies and how long it is.
  using Lines = std::vector<std::vector<PhVector3f>>;

  // As fur.hlsli reads them.
  struct Root {
    std::array<uint32_t, 3> corners{}; // vertices of the mesh
    float second = 0.0f, third = 0.0f; // how near to the last two, of 1
    // The way it lies, along the sides to the last two.
    float way[2]{};
    float number = 0.0f; // its own, 0 to 1
    float texCoord[2]{};
    uint32_t clump = 0;  // the strand in the middle of it
    float length = 1.0f; // of a guide: times the fur's, or metres of a line
    std::array<uint32_t, 3> guides{};
    uint32_t shares = 0; // of the first two guides, in 16 bits each
  };
  static_assert(sizeof(Root) == 64);
  // A guide's knots by its own way, up and across, where it is 1 long.
  using Shape = std::array<PhVector4f, Knots>;

  // Nothing grows on a mesh without a surface.
  static std::shared_ptr<const PhFurRoots>
  grow(const PhMesh3d &mesh, const Groom &groom, const Lines &lines = {});

  const std::vector<Root> &strands() const { return _strands; }
  const std::vector<Root> &guides() const { return _guides; }
  const std::vector<Shape> &shapes() const { return _shapes; }
  // Whether the guides' lengths are metres, and not times the fur's.
  bool areMetres() const { return _areMetres; }
  float area() const { return _area; } // it grows on, in square metres
  // It may lie over the body, far from where it grows.
  bool isDraped() const { return _isDraped; }

private:
  std::vector<Root> _strands, _guides;
  std::vector<Shape> _shapes;
  bool _areMetres = false;
  bool _isDraped = false;
  float _area = 0.0f;
};
