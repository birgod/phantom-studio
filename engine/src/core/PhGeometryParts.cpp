#include "core/PhGeometryParts.hpp"

#include "core/PhMeshParts.hpp"

#include <numeric>

namespace PhGeometryParts {

float randomOf(uint32_t seed, uint64_t index, uint32_t which) {
  const uint64_t bits = PhMeshParts::mixed((uint64_t(seed) << 32 | which) *
                                               0x9e3779b97f4a7c15ull ^
                                           PhMeshParts::mixed(index + 1));
  return float(bits >> 40) / float(1u << 24);
}

PhGeometryColumn picked(const PhGeometryColumn &column,
                        std::span<const uint32_t> from) {
  return {column.name, std::make_shared<const Values>(std::visit(
                           [&](const auto &all) -> Values {
                             std::decay_t<decltype(all)> some;
                             some.reserve(from.size());
                             for (const uint32_t index : from)
                               some.push_back(all[index]);
                             return some;
                           },
                           *column.values))};
}

void pickColumns(PhGeometry &to, const PhGeometry &geometry, Part part,
                 std::span<const uint32_t> from) {
  for (const PhGeometryColumn &column : geometry.columns(part))
    to.setColumn(part, picked(column, from));
}

void fallbackOf(std::string_view name, float (&numbers)[4]) {
  const float value = name == "color" || name == "size" ? 1.0f : 0.0f;
  std::ranges::fill(numbers, value);
}

const std::string &textAt(const PhGeometryColumn &column, size_t index) {
  static const std::string none;
  const auto *all = std::get_if<std::vector<std::string>>(column.values.get());
  return all ? (*all)[index] : none;
}

PhGeometryColumn mixed(const PhGeometryColumn &column, const Mix &mix) {
  const auto largest = [&](size_t i) {
    uint32_t best = mix.starts[i];
    for (uint32_t k = best; k < mix.starts[i + 1]; ++k)
      if (mix.shares[k] > mix.shares[best])
        best = k;
    return mix.from[best];
  };
  const bool isWhole =
      std::holds_alternative<std::vector<int32_t>>(*column.values);
  return {column.name,
          std::make_shared<const Values>(made(
              *column.values, mix.count(),
              [&](size_t i, float (&numbers)[4]) {
                if (isWhole) {
                  column.read(largest(i), numbers);
                  return;
                }
                std::ranges::fill(numbers, 0.0f);
                for (uint32_t k = mix.starts[i]; k < mix.starts[i + 1]; ++k) {
                  float some[4];
                  column.read(mix.from[k], some);
                  for (int n = 0; n < 4; ++n)
                    numbers[n] += some[n] * mix.shares[k];
                }
              },
              [&](size_t i) { return textAt(column, largest(i)); }))};
}

void mixColumns(PhGeometry &to, const PhGeometry &geometry, Part part,
                const Mix &mix) {
  for (const PhGeometryColumn &column : geometry.columns(part)) {
    PhGeometryColumn some = mixed(column, mix);
    if (column.name == "normal")
      if (const auto *ways =
              std::get_if<std::vector<PhVector3f>>(some.values.get())) {
        std::vector<PhVector3f> normals = *ways;
        for (PhVector3f &normal : normals)
          normal = PhVector3f(normalized(normal.toEigen(), Vector3f::UnitY()));
        some.values = std::make_shared<const Values>(std::move(normals));
      }
    to.setColumn(part, std::move(some));
  }
}

std::vector<PhVector3f> mixed(std::span<const PhVector3f> positions,
                              const Mix &mix) {
  std::vector<PhVector3f> all;
  all.reserve(mix.count());
  for (size_t i = 0; i < mix.count(); ++i) {
    Vector3f sum = Vector3f::Zero();
    for (uint32_t k = mix.starts[i]; k < mix.starts[i + 1]; ++k)
      sum += positions[mix.from[k]].toEigen() * mix.shares[k];
    all.emplace_back(sum);
  }
  return all;
}

Vector3f facingSum(const PhGeometry &geometry, size_t face) {
  const auto corners = geometry.cornersOf(face);
  const auto at = geometry.positions();
  Vector3f sum = Vector3f::Zero();
  if (corners.empty())
    return sum;
  // About its first corner, for one far from the origin.
  const Vector3f origin = at[corners[0]].toEigen();
  for (size_t i = 1; i + 1 < corners.size(); ++i)
    sum += (at[corners[i]].toEigen() - origin)
               .cross(at[corners[i + 1]].toEigen() - origin);
  return sum;
}

Around::Around(const PhGeometry &geometry) {
  const auto points = geometry.corners();
  first.assign(geometry.pointCount() + 1, 0);
  for (const uint32_t point : points)
    ++first[point + 1];
  std::partial_sum(first.begin(), first.end(), first.begin());
  corners.resize(points.size());
  std::vector<uint32_t> next(first.begin(), first.end() - 1);
  for (uint32_t c = 0; c < points.size(); ++c)
    corners[next[points[c]]++] = c;
  faceOf.resize(points.size());
  for (size_t face = 0; face < geometry.faceCount(); ++face)
    for (uint32_t c = geometry.starts()[face]; c < geometry.starts()[face + 1];
         ++c)
      faceOf[c] = static_cast<uint32_t>(face);
}

Edges::Edges(const PhGeometry &geometry) : of(geometry.cornerCount(), kNone) {
  PhMeshParts::Pairs known(geometry.cornerCount() / 2 + 1);
  const auto corners = geometry.corners();
  for (uint32_t face = 0; face < geometry.faceCount(); ++face) {
    if (geometry.faceKind(face) != FaceKind::Polygon)
      continue;
    const uint32_t begin = geometry.starts()[face],
                   end = geometry.starts()[face + 1];
    for (uint32_t c = begin; c < end; ++c) {
      const uint32_t a = corners[c], b = corners[c + 1 < end ? c + 1 : begin];
      bool isNew = false;
      uint32_t &index = known.at(a, b, isNew);
      if (isNew) {
        index = static_cast<uint32_t>(all.size());
        all.push_back({.a = a, .b = b});
      }
      Edge &edge = all[index];
      if (edge.faces < 2) {
        edge.face[edge.faces] = face;
        edge.corner[edge.faces] = c;
      }
      ++edge.faces;
      of[c] = index;
    }
  }
}

std::optional<std::vector<PhVector3f>> cornerNormals(const PhGeometry &geometry,
                                                     bool flatOtherwise) {
  if (const auto *own = geometry.find<PhVector3f>(Part::Corners, "normal"))
    return *own;
  const auto corners = geometry.corners();
  std::vector<PhVector3f> normals(corners.size());
  if (const auto *points = geometry.find<PhVector3f>(Part::Points, "normal")) {
    for (size_t c = 0; c < corners.size(); ++c)
      normals[c] = (*points)[corners[c]];
    return normals;
  }
  if (!flatOtherwise)
    return std::nullopt;
  for (size_t face = 0; face < geometry.faceCount(); ++face) {
    const PhVector3f normal(
        normalized(facingSum(geometry, face), Vector3f::UnitY()));
    for (uint32_t c = geometry.starts()[face]; c < geometry.starts()[face + 1];
         ++c)
      normals[c] = normal;
  }
  return normals;
}

void dropPoints(PhGeometry &geometry, const std::vector<char> &used) {
  std::vector<uint32_t> from, to(used.size(), kNone);
  for (uint32_t point = 0; point < used.size(); ++point)
    if (used[point]) {
      to[point] = static_cast<uint32_t>(from.size());
      from.push_back(point);
    }
  if (from.size() == used.size())
    return;
  std::vector<PhGeometryColumn> columns;
  for (const PhGeometryColumn &column : geometry.columns(Part::Points))
    columns.push_back(picked(column, from));
  std::vector<PhVector3f> positions;
  positions.reserve(from.size());
  for (const uint32_t point : from)
    positions.push_back(geometry.positions()[point]);
  std::vector<uint32_t> corners(geometry.corners().begin(),
                                geometry.corners().end());
  for (uint32_t &corner : corners)
    corner = to[corner];
  geometry.setPositions(std::move(positions));
  geometry.setFaces(std::move(corners),
                    {geometry.starts().begin(), geometry.starts().end()},
                    {geometry.faceKinds().begin(), geometry.faceKinds().end()});
  for (PhGeometryColumn &column : columns)
    geometry.setColumn(Part::Points, std::move(column));
}

void pickFaces(PhGeometry &to, const PhGeometry &geometry,
               std::span<const uint32_t> from) {
  std::vector<uint32_t> corners, starts{0}, fromCorners;
  std::vector<FaceKind> kinds;
  for (const uint32_t face : from) {
    for (uint32_t c = geometry.starts()[face]; c < geometry.starts()[face + 1];
         ++c) {
      fromCorners.push_back(c);
      corners.push_back(geometry.corners()[c]);
    }
    starts.push_back(static_cast<uint32_t>(corners.size()));
    kinds.push_back(geometry.faceKind(face));
  }
  to.setFaces(std::move(corners), std::move(starts), std::move(kinds));
  // Those that stayed as many have the columns of before.
  for (const Part part : {Part::Corners, Part::Faces}) {
    const auto old = to.columns(part);
    for (const PhGeometryColumn &column : old)
      to.removeColumn(part, column.name);
  }
  pickColumns(to, geometry, Part::Corners, fromCorners);
  pickColumns(to, geometry, Part::Faces, from);
}

void turnFaces(PhGeometry &geometry, std::span<const char> turns,
               bool normals) {
  std::vector<uint32_t> order(geometry.cornerCount()), corners;
  std::iota(order.begin(), order.end(), 0u);
  bool any = false;
  for (size_t face = 0; face < geometry.faceCount(); ++face)
    if (turns[face] && geometry.faceKind(face) == FaceKind::Polygon) {
      any = true;
      std::reverse(order.begin() + geometry.starts()[face],
                   order.begin() + geometry.starts()[face + 1]);
    }
  if (!any)
    return;
  corners.reserve(order.size());
  for (const uint32_t c : order)
    corners.push_back(geometry.corners()[c]);
  const PhGeometry before = geometry;
  geometry.setFaces(std::move(corners),
                    {before.starts().begin(), before.starts().end()},
                    {before.faceKinds().begin(), before.faceKinds().end()});
  pickColumns(geometry, before, Part::Corners, order);
  const auto *held =
      normals ? geometry.find<PhVector3f>(Part::Corners, "normal") : nullptr;
  if (!held)
    return;
  std::vector<PhVector3f> turned = *held;
  for (size_t face = 0; face < geometry.faceCount(); ++face)
    if (turns[face] && geometry.faceKind(face) == FaceKind::Polygon)
      for (uint32_t c = geometry.starts()[face];
           c < geometry.starts()[face + 1]; ++c)
        turned[c] = turned[c] * -1.0f;
  geometry.setColumn(Part::Corners, "normal", std::move(turned));
}

} // namespace PhGeometryParts
