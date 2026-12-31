#include "core/PhGeometryNear.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhMeshParts.hpp"
#include "math/PhAABB.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Eigen/Core>

namespace {

using Eigen::Vector3f;
using Part = PhGeometryPart;

} // namespace

PhGeometryNear::PhGeometryNear(PhGeometry::Ref geometry)
    : _geometry(std::move(geometry)) {
  const PhGeometry &from = *_geometry;
  const auto corners = from.corners();
  std::vector<uint32_t> places;
  for (uint32_t face = 0; face < from.faceCount(); ++face) {
    const uint32_t begin = from.starts()[face], end = from.starts()[face + 1];
    const auto add = [&](uint32_t a, uint32_t b, uint32_t c) {
      _pieces.push_back(
          {{corners[a], corners[b], corners[c]}, {a, b, c}, face});
    };
    if (from.faceKind(face) == PhGeometry::FaceKind::Polygon) {
      PhGeometryModify::triangulate(from, face, places);
      for (size_t i = 0; i + 2 < places.size(); i += 3)
        add(begin + places[i], begin + places[i + 1], begin + places[i + 2]);
      continue;
    }
    for (uint32_t c = begin; c + 1 < end; ++c)
      add(c, c + 1, c + 1);
    if (from.faceKind(face) == PhGeometry::FaceKind::Loop && end - begin > 2)
      add(end - 1, begin, begin);
  }
  if (_pieces.empty())
    for (uint32_t point = 0; point < from.pointCount(); ++point)
      _pieces.push_back({{point, point, point}, {}, ~0u});
  std::vector<PhAABB> boxes(_pieces.size());
  for (size_t i = 0; i < _pieces.size(); ++i)
    for (const uint32_t point : _pieces[i].points)
      boxes[i].expand(from.positions()[point]);
  _tree.build(boxes);
}

std::optional<PhGeometryNear::Place>
PhGeometryNear::nearest(const PhVector3f &at, float within) const {
  std::optional<Place> best;
  float reach = within;
  const Vector3f p = at.toEigen();
  const auto positions = _geometry->positions();
  _tree.around(at, within, [&](uint32_t index) {
    const Piece &piece = _pieces[index];
    const Vector3f a = positions[piece.points[0]].toEigen(),
                   b = positions[piece.points[1]].toEigen(),
                   c = positions[piece.points[2]].toEigen();
    const auto shares = PhMeshParts::nearestOn(a, b, c, p).share;
    const Vector3f there = a * shares[0] + b * shares[1] + c * shares[2];
    const float distance = (there - p).norm();
    // Of two as near the first, whichever way the tree has them.
    if (distance > reach ||
        (best && distance == reach && best->face <= piece.face &&
         best->points[0] <= piece.points[0]))
      return reach;
    reach = distance;
    best = Place{.at = PhVector3f(there),
                 .distance = distance,
                 .face = piece.face,
                 .points = piece.points,
                 .corners = piece.corners,
                 .shares = shares};
    return reach;
  });
  return best;
}

bool PhGeometryNear::read(const PhGeometry &geometry, const std::string &name,
                          const Place &place, float (&numbers)[4]) {
  std::ranges::fill(numbers, 0.0f);
  const bool isOnFace = place.face != ~0u;
  const auto between = [&](const PhGeometryColumn &column,
                           const std::array<uint32_t, 3> &from) {
    if (std::holds_alternative<std::vector<int32_t>>(*column.values)) {
      column.read(
          from[static_cast<size_t>(std::ranges::max_element(place.shares) -
                                   place.shares.begin())],
          numbers);
      return true;
    }
    for (size_t k = 0; k < 3; ++k) {
      float some[4];
      column.read(from[k], some);
      for (int n = 0; n < 4; ++n)
        numbers[n] += some[n] * place.shares[k];
    }
    return true;
  };
  if (isOnFace)
    if (const auto *column = geometry.column(Part::Corners, name))
      return between(*column, place.corners);
  if (const auto *column = geometry.column(Part::Points, name))
    return between(*column, place.points);
  if (isOnFace)
    if (const auto *column = geometry.column(Part::Faces, name)) {
      column->read(place.face, numbers);
      return true;
    }
  return false;
}
