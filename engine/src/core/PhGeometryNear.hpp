#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhBoxTree.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// Finds the place on a geometry that is nearest to one in space: on its faces
// and lines, or where it has none of those, among its points. Its copies are
// not looked at.
class PH_API PhGeometryNear {
public:
  struct Place {
    PhVector3f at;
    float distance = 0.0f;
    uint32_t face = ~0u; // ~0u: a point of no face
    // What it lies between, and how near to each: shares that come to 1.
    std::array<uint32_t, 3> points{};
    std::array<uint32_t, 3> corners{}; // of a face alone
    std::array<float, 3> shares{};
  };

  explicit PhGeometryNear(PhGeometry::Ref geometry);

  const PhGeometry::Ref &geometry() const { return _geometry; }
  // Nothing when there is none within that far.
  std::optional<Place>
  nearest(const PhVector3f &at,
          float within = std::numeric_limits<float>::infinity()) const;

  // The numbers a column of any part has there, the closest part to a place
  // first: its corners, its points, its face. Nothing when there is no such
  // column.
  static bool read(const PhGeometry &geometry, const std::string &column,
                   const Place &place, float (&numbers)[4]);

private:
  // A triangle, a piece of a line with its end twice, or a point three times.
  struct Piece {
    std::array<uint32_t, 3> points{};
    std::array<uint32_t, 3> corners{};
    uint32_t face = ~0u;
  };

  PhGeometry::Ref _geometry;
  std::vector<Piece> _pieces;
  PhBoxTree _tree;
};
