#include "core/PhGeometryModify.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshParts.hpp"
#include "math/PhQuaternion.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <type_traits>
#include <utility>

using Eigen::Vector2f;
using Eigen::Vector3f;
using PhMeshParts::kNone;
using Part = PhGeometryPart;
using FaceKind = PhGeometry::FaceKind;
using Values = PhGeometry::Values;

namespace {

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

// 0 to 1, the same for the same numbers everywhere.
float randomOf(uint32_t seed, uint64_t index, uint32_t which) {
  const uint64_t bits = PhMeshParts::mixed((uint64_t(seed) << 32 | which) *
                                               0x9e3779b97f4a7c15ull ^
                                           PhMeshParts::mixed(index + 1));
  return float(bits >> 40) / float(1u << 24);
}

// ── Columns ──────────────────────────────────────────────────────────────────

// The values of the places in `from`, in that order.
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

// What a value nobody gave is.
void fallbackOf(std::string_view name, float (&numbers)[4]) {
  const float value = name == "color" || name == "size" ? 1.0f : 0.0f;
  std::ranges::fill(numbers, value);
}

template <typename T> T fromNumbers(const float (&numbers)[4]) {
  if constexpr (std::is_same_v<T, float>)
    return numbers[0];
  else if constexpr (std::is_same_v<T, int32_t>)
    return static_cast<int32_t>(std::lround(numbers[0]));
  else if constexpr (std::is_same_v<T, PhVector2f>)
    return {numbers[0], numbers[1]};
  else if constexpr (std::is_same_v<T, PhVector3f>)
    return {numbers[0], numbers[1], numbers[2]};
  else if constexpr (std::is_same_v<T, PhVector4f>)
    return {numbers[0], numbers[1], numbers[2], numbers[3]};
  else
    return {};
}

// `read` gives the numbers of each of `count` places, or the text.
template <typename Read, typename ReadText>
Values made(const Values &like, size_t count, const Read &read,
            const ReadText &text) {
  return std::visit(
      [&](const auto &all) -> Values {
        using T = std::decay_t<decltype(all[0])>;
        std::vector<T> values;
        values.reserve(count);
        for (size_t i = 0; i < count; ++i) {
          if constexpr (std::is_same_v<T, std::string>) {
            values.push_back(text(i));
          } else {
            float numbers[4];
            read(i, numbers);
            values.push_back(fromNumbers<T>(numbers));
          }
        }
        return values;
      },
      like);
}

const std::string &textAt(const PhGeometryColumn &column, size_t index) {
  static const std::string none;
  const auto *all = std::get_if<std::vector<std::string>>(column.values.get());
  return all ? (*all)[index] : none;
}

// ── Faces ────────────────────────────────────────────────────────────────────

// Twice the area long, the way the face faces: Newell's sum, which any polygon
// has.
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

// The corners at each point, one after the other.
struct Around {
  std::vector<uint32_t> first; // by point, and the end
  std::vector<uint32_t> corners;
  std::vector<uint32_t> faceOf; // by corner

  explicit Around(const PhGeometry &geometry) {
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
      for (uint32_t c = geometry.starts()[face];
           c < geometry.starts()[face + 1]; ++c)
        faceOf[c] = static_cast<uint32_t>(face);
  }
  std::span<const uint32_t> at(size_t point) const {
    return std::span(corners).subspan(first[point],
                                      first[point + 1] - first[point]);
  }
};

Vector3f normalized(const Vector3f &way, const Vector3f &otherwise) {
  const float length = way.norm();
  return length > 1e-20f ? Vector3f(way / length) : otherwise;
}

// The normal of every corner, where any of it says one.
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

// Without the points that `used` leaves out: no face has them any more.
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

// The faces in `from`, with what they and their corners have, on the points
// there are.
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

} // namespace

namespace PhGeometryModify {

// ── Triangles ────────────────────────────────────────────────────────────────

void triangulate(const PhGeometry &geometry, size_t face,
                 std::vector<uint32_t> &out) {
  out.clear();
  const auto corners = geometry.cornersOf(face);
  const auto count = static_cast<uint32_t>(corners.size());
  if (geometry.faceKind(face) != FaceKind::Polygon || count < 3)
    return;
  if (count == 3) {
    out = {0, 1, 2};
    return;
  }
  // As it is seen from where it faces: the two axes it is widest along.
  const Vector3f facing = facingSum(geometry, face);
  int away = 0;
  facing.cwiseAbs().maxCoeff(&away);
  const int u = (away + 1) % 3, v = (away + 2) % 3;
  const float side = facing[away] < 0.0f ? -1.0f : 1.0f;
  std::vector<Vector2f> at(count);
  for (uint32_t i = 0; i < count; ++i) {
    const PhVector3f &place = geometry.positions()[corners[i]];
    at[i] = {place[u], place[v]};
  }
  const auto turn = [&](uint32_t a, uint32_t b, uint32_t c) {
    const Vector2f ab = at[b] - at[a], ac = at[c] - at[a];
    return (ab.x() * ac.y() - ab.y() * ac.x()) * side;
  };
  bool isRound = true;
  for (uint32_t i = 0; i < count && isRound; ++i)
    isRound = turn(i, (i + 1) % count, (i + 2) % count) >= 0.0f;
  if (isRound) {
    // Not from a corner in a straight line with its neighbours, which would
    // leave a triangle with nothing in it.
    uint32_t from = 0;
    while (from + 1 < count &&
           turn((from + count - 1) % count, from, (from + 1) % count) <= 0.0f)
      ++from;
    for (uint32_t i = 1; i + 1 < count; ++i)
      out.insert(out.end(), {from, (from + i) % count, (from + i + 1) % count});
    return;
  }
  // One corner after the other that has nothing of the rest in it.
  std::vector<uint32_t> left(count);
  std::iota(left.begin(), left.end(), 0u);
  const auto isEar = [&](size_t i) {
    const uint32_t a = left[(i + left.size() - 1) % left.size()], b = left[i],
                   c = left[(i + 1) % left.size()];
    if (turn(a, b, c) <= 0.0f)
      return false;
    return std::ranges::none_of(left, [&](uint32_t p) {
      return p != a && p != b && p != c && at[p] != at[a] && at[p] != at[b] &&
             at[p] != at[c] && turn(a, b, p) >= 0.0f && turn(b, c, p) >= 0.0f &&
             turn(c, a, p) >= 0.0f;
    });
  };
  size_t i = 0, missed = 0;
  while (left.size() > 3) {
    // One that crosses itself has none in the end: any, then.
    if (isEar(i) || missed >= left.size()) {
      out.insert(out.end(), {left[(i + left.size() - 1) % left.size()], left[i],
                             left[(i + 1) % left.size()]});
      left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
      missed = 0;
    } else {
      ++i;
      ++missed;
    }
    i %= left.size();
  }
  out.insert(out.end(), left.begin(), left.end());
}

// ── From a mesh ──────────────────────────────────────────────────────────────

namespace {

Geometry fromLines(const PhMesh3d &mesh) {
  const auto held = mesh.vertices();
  std::vector<uint32_t> all;
  if (mesh.indexCount() > 0) {
    const auto *data =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    all.assign(data, data + mesh.indexCount());
  } else {
    all.resize(held.size());
    std::iota(all.begin(), all.end(), 0u);
  }
  std::vector<PhVector3f> positions;
  std::vector<PhVector4f> colors;
  bool isColored = false;
  for (const auto &vertex : held) {
    positions.push_back(vertex.position);
    colors.emplace_back(vertex.color.r, vertex.color.g, vertex.color.b,
                        vertex.color.a);
    isColored = isColored || vertex.color != PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  }
  std::vector<uint32_t> corners, starts{0};
  auto subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    subMeshes.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
  for (const auto &sub : subMeshes)
    for (size_t i = sub.firstIndex;
         i + 1 <
         std::min<size_t>(size_t(sub.firstIndex) + sub.indexCount, all.size());
         i += 2) {
      const uint32_t a = all[i] + uint32_t(sub.vertexOffset),
                     b = all[i + 1] + uint32_t(sub.vertexOffset);
      if (a >= held.size() || b >= held.size())
        continue;
      // It goes on from where the one before it ended.
      if (corners.empty() || corners.back() != a) {
        if (!corners.empty())
          starts.push_back(static_cast<uint32_t>(corners.size()));
        corners.push_back(a);
      }
      corners.push_back(b);
    }
  if (!corners.empty())
    starts.push_back(static_cast<uint32_t>(corners.size()));
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  std::vector<FaceKind> kinds(starts.size() - 1, FaceKind::Line);
  made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
  if (isColored)
    made->setColumn(Part::Points, "color", std::move(colors));
  return made;
}

// The corners of `soup` in rings: one for each lot of triangles that is one
// face to look at. `of` is the first triangle of each.
struct Rings {
  std::vector<uint32_t> corners; // in the soup's indices
  std::vector<uint32_t> starts{0};
  std::vector<uint32_t> of;
};

Rings joined(const PhMeshParts::Soup &soup,
             const std::vector<uint32_t> &pointOf,
             const std::vector<Vector3f> &at,
             const std::vector<uint32_t> &slotOf) {
  const auto triangles = static_cast<uint32_t>(soup.indices.size() / 3);
  std::vector<uint32_t> of(soup.indices.size());
  for (size_t c = 0; c < of.size(); ++c)
    of[c] = pointOf[soup.indices[c]];
  std::vector<Vector3f> facing(triangles);
  for (uint32_t t = 0; t < triangles; ++t)
    facing[t] = normalized((at[of[t * 3 + 1]] - at[of[t * 3]])
                               .cross(at[of[t * 3 + 2]] - at[of[t * 3]]),
                           Vector3f::Zero());
  // The corner a directed edge starts at.
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> startsAt;
  const auto next = [](uint32_t c) { return c - c % 3 + (c + 1) % 3; };
  std::vector<char> isShared(soup.indices.size(), 0);
  for (uint32_t c = 0; c < of.size(); ++c)
    if (const auto [found, isNew] =
            startsAt.try_emplace({of[c], of[next(c)]}, c);
        !isNew)
      isShared[c] = isShared[found->second] = 1;
  std::vector<uint32_t> group(triangles);
  std::iota(group.begin(), group.end(), 0u);
  const std::function<uint32_t(uint32_t)> top = [&](uint32_t t) {
    while (group[t] != t)
      t = group[t] = group[group[t]];
    return t;
  };
  const auto looksSame = [&](uint32_t a, uint32_t b) {
    const auto &one = soup.vertices[soup.indices[a]];
    const auto &other = soup.vertices[soup.indices[b]];
    return (one.normal - other.normal).length() < 1e-3f &&
           (one.texCoord - other.texCoord).length() < 1e-4f &&
           one.color == other.color;
  };
  std::vector<char> isInside(soup.indices.size(), 0); // the edge from it
  for (uint32_t c = 0; c < of.size(); ++c) {
    const auto across = startsAt.find({of[next(c)], of[c]});
    if (across == startsAt.end() || isShared[c] || isShared[across->second])
      continue;
    const uint32_t d = across->second;
    const uint32_t one = c / 3, other = d / 3;
    // Flat to a twentieth of a degree.
    if (slotOf[one] != slotOf[other] ||
        facing[one].dot(facing[other]) < 0.9999996f || !looksSame(c, next(d)) ||
        !looksSame(next(c), d))
      continue;
    isInside[c] = 1;
    group[top(one)] = top(other);
  }
  std::vector<std::vector<uint32_t>> members(triangles);
  for (uint32_t t = 0; t < triangles; ++t)
    members[top(t)].push_back(t);
  Rings rings;
  const auto add = [&](std::span<const uint32_t> corners, uint32_t triangle) {
    rings.corners.insert(rings.corners.end(), corners.begin(), corners.end());
    rings.starts.push_back(static_cast<uint32_t>(rings.corners.size()));
    rings.of.push_back(triangle);
  };
  for (uint32_t t = 0; t < triangles; ++t) {
    const auto &all = members[top(t)];
    if (all.front() != t)
      continue;
    // Round its edge, from one corner to the next.
    std::map<uint32_t, uint32_t> from; // by point
    size_t edges = 0;
    for (const uint32_t each : all)
      for (uint32_t c = each * 3; c < each * 3 + 3; ++c)
        if (!isInside[c]) {
          from.emplace(of[c], c);
          ++edges;
        }
    std::vector<uint32_t> ring;
    if (all.size() > 1 && from.size() == edges) {
      const uint32_t first = from.begin()->second;
      for (uint32_t c = first; ring.size() < edges;) {
        ring.push_back(c);
        const auto on = from.find(of[next(c)]);
        if (on == from.end() || on->second == first)
          break;
        c = on->second;
      }
    }
    // One with a hole in it, or that touches itself, has no one ring.
    if (all.size() > 1 && ring.size() == edges && edges >= 3) {
      add(ring, t);
      continue;
    }
    for (const uint32_t each : all)
      add(std::array{each * 3, each * 3 + 1, each * 3 + 2}, each);
  }
  return rings;
}

} // namespace

Geometry fromMesh(const PhMesh3d &mesh, bool joinFlat) {
  if (!mesh.isValid())
    return std::make_shared<PhGeometry>();
  if (mesh.topology() == PhMesh3d::Topology::Lines)
    return fromLines(mesh);
  PhMeshParts::Soup soup = PhMeshParts::soupOf(mesh);
  const PhMeshParts::Points points = PhMeshParts::pointsOf(soup.vertices);
  PhMeshParts::dropEmpty(soup, points);
  std::vector<uint32_t> slotOf(soup.indices.size() / 3);
  for (const auto &range : soup.ranges)
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3)
      slotOf[i / 3] = range.materialSlotIndex;

  Rings rings;
  if (joinFlat) {
    rings = joined(soup, points.of, points.at, slotOf);
  } else {
    rings.corners.resize(soup.indices.size());
    std::iota(rings.corners.begin(), rings.corners.end(), 0u);
    for (uint32_t t = 0; t < slotOf.size(); ++t) {
      rings.starts.push_back(t * 3 + 3);
      rings.of.push_back(t);
    }
  }
  const size_t count = rings.corners.size();
  std::vector<uint32_t> corners(count);
  std::vector<PhVector3f> normals(count);
  std::vector<PhVector2f> texCoords(count);
  std::vector<PhVector4f> colors(count);
  bool isColored = false;
  for (size_t c = 0; c < count; ++c) {
    const uint32_t vertex = soup.indices[rings.corners[c]];
    const auto &held = soup.vertices[vertex];
    corners[c] = points.of[vertex];
    normals[c] = held.normal;
    texCoords[c] = held.texCoord;
    colors[c] = {held.color.r, held.color.g, held.color.b, held.color.a};
    isColored = isColored || held.color != PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  }
  std::vector<int32_t> materials;
  for (const uint32_t triangle : rings.of)
    materials.push_back(static_cast<int32_t>(slotOf[triangle]));

  auto made = std::make_shared<PhGeometry>();
  std::vector<PhVector3f> positions;
  positions.reserve(points.at.size());
  for (const Vector3f &at : points.at)
    positions.emplace_back(at);
  std::vector<char> used(positions.size(), 0);
  for (const uint32_t point : corners)
    used[point] = 1;
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), std::move(rings.starts));
  made->setColumn(Part::Corners, "normal", std::move(normals));
  made->setColumn(Part::Corners, "uv", std::move(texCoords));
  if (isColored)
    made->setColumn(Part::Corners, "color", std::move(colors));
  if (std::ranges::any_of(materials, [](int32_t slot) { return slot != 0; }))
    made->setColumn(Part::Faces, "material", std::move(materials));
  dropPoints(*made, used);
  return made;
}

// ── To a mesh ────────────────────────────────────────────────────────────────

std::shared_ptr<PhMesh3d> toMesh(const Geometry &geometry, bool *cutShort) {
  auto mesh = std::make_shared<PhMesh3d>();
  const Geometry whole = written(geometry, cutShort);
  const PhGeometry &from = *whole;
  const auto corners = from.corners();
  const auto normals = cornerNormals(from, true);
  // Of the corner, of its point, or of its face.
  const auto numbersOf = [&](const char *name) {
    return [corner = from.column(Part::Corners, name),
            point = from.column(Part::Points, name),
            face = from.column(Part::Faces, name),
            corners](uint32_t c, uint32_t f, float (&numbers)[4]) {
      if (corner)
        corner->read(c, numbers);
      else if (point)
        point->read(corners[c], numbers);
      else if (face)
        face->read(f, numbers);
      else
        return false;
      return true;
    };
  };
  const auto uvOf = numbersOf("uv"), colorOf = numbersOf("color");
  const PhGeometryColumn *const colorColumn =
      from.column(Part::Corners, "color")  ? from.column(Part::Corners, "color")
      : from.column(Part::Points, "color") ? from.column(Part::Points, "color")
                                           : from.column(Part::Faces, "color");
  const bool isOpaque = colorColumn && colorColumn->width() < 4;

  // One vertex for the corners of a point that look the same.
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> firstOf(from.pointCount(), kNone), next;
  const auto vertexOf = [&](uint32_t c, uint32_t f) {
    float uv[4] = {}, color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    uvOf(c, f, uv);
    colorOf(c, f, color);
    PhMesh3d::Vertex vertex;
    vertex.position = from.positions()[corners[c]];
    vertex.normal = (*normals)[c];
    vertex.color =
        PhColor(color[0], color[1], color[2], isOpaque ? 1.0f : color[3]);
    vertex.texCoord = {uv[0], uv[1]};
    uint32_t &first = firstOf[corners[c]];
    for (uint32_t known = first; known != kNone; known = next[known])
      if ((vertices[known].normal - vertex.normal).length() < 1e-4f &&
          vertices[known].texCoord == vertex.texCoord &&
          vertices[known].color == vertex.color)
        return known;
    next.push_back(first);
    first = static_cast<uint32_t>(vertices.size());
    vertices.push_back(vertex);
    return first;
  };

  std::vector<uint32_t> indices, places;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
  const PhGeometryColumn *material = from.column(Part::Faces, "material");
  std::map<uint32_t, std::vector<uint32_t>> bySlot;
  bool hasPolygons = false;
  for (uint32_t face = 0; face < from.faceCount(); ++face) {
    triangulate(from, face, places);
    if (places.empty())
      continue;
    hasPolygons = true;
    float slot[4] = {};
    if (material)
      material->read(face, slot);
    auto &into = bySlot[static_cast<uint32_t>(std::max(slot[0], 0.0f))];
    for (const uint32_t place : places)
      into.push_back(vertexOf(from.starts()[face] + place, face));
  }
  if (!hasPolygons && from.hasLines()) {
    mesh->setTopology(PhMesh3d::Topology::Lines);
    auto &into = bySlot[0];
    for (uint32_t face = 0; face < from.faceCount(); ++face) {
      const uint32_t begin = from.starts()[face], end = from.starts()[face + 1];
      for (uint32_t c = begin; c + 1 < end; ++c)
        into.insert(into.end(), {vertexOf(c, face), vertexOf(c + 1, face)});
      if (from.faceKind(face) == FaceKind::Loop && end - begin > 2)
        into.insert(into.end(),
                    {vertexOf(end - 1, face), vertexOf(begin, face)});
    }
  }
  for (const auto &[slot, some] : bySlot) {
    if (some.empty())
      continue;
    ranges.push_back({static_cast<uint32_t>(indices.size()),
                      static_cast<uint32_t>(some.size()), 0, slot});
    indices.insert(indices.end(), some.begin(), some.end());
  }
  if (indices.empty())
    return mesh;
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  for (const auto &range : ranges)
    mesh->addSubMesh(range);
  return mesh;
}

// ── What to start from ───────────────────────────────────────────────────────

Geometry grid(float width, float depth, int columns, int rows) {
  columns = std::clamp(columns, 1, 4096);
  rows = std::clamp(rows, 1, 4096);
  const auto at = [&](int x, int z) {
    return static_cast<uint32_t>(z * (columns + 1) + x);
  };
  std::vector<PhVector3f> positions;
  std::vector<PhVector2f> pointUvs, uvs;
  for (int z = 0; z <= rows; ++z)
    for (int x = 0; x <= columns; ++x) {
      const float u = float(x) / float(columns), v = float(z) / float(rows);
      positions.emplace_back((u - 0.5f) * width, 0.0f, (v - 0.5f) * depth);
      // As the plane's: the right way round from above.
      pointUvs.emplace_back(1.0f - u, v);
    }
  std::vector<uint32_t> corners, starts{0};
  for (int z = 0; z < rows; ++z)
    for (int x = 0; x < columns; ++x) {
      corners.insert(corners.end(),
                     {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x + 1, z)});
      starts.push_back(static_cast<uint32_t>(corners.size()));
    }
  for (const uint32_t corner : corners)
    uvs.push_back(pointUvs[corner]);
  auto made = std::make_shared<PhGeometry>();
  const size_t count = corners.size();
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), std::move(starts));
  made->setColumn(Part::Corners, "normal",
                  std::vector<PhVector3f>(count, PhVector3f::UnitY()));
  made->setColumn(Part::Corners, "uv", std::move(uvs));
  return made;
}

Geometry circle(float radius, int corners, bool isLine) {
  corners = std::clamp(corners, 3, 65536);
  std::vector<PhVector3f> positions;
  std::vector<PhVector2f> uvs;
  std::vector<uint32_t> ring(static_cast<size_t>(corners));
  std::iota(ring.begin(), ring.end(), 0u);
  for (int i = 0; i < corners; ++i) {
    // Clockwise from above.
    const float turn =
        2.0f * std::numbers::pi_v<float> * float(i) / float(corners);
    const float x = std::sin(turn), z = std::cos(turn);
    positions.emplace_back(x * radius, 0.0f, z * radius);
    uvs.emplace_back(0.5f - 0.5f * x, 0.5f + 0.5f * z);
  }
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  made->setFaces(std::move(ring), {0, static_cast<uint32_t>(corners)},
                 isLine ? std::vector{FaceKind::Loop}
                        : std::vector<FaceKind>{});
  if (!isLine) {
    made->setColumn(
        Part::Corners, "normal",
        std::vector<PhVector3f>(size_t(corners), PhVector3f::UnitY()));
    made->setColumn(Part::Corners, "uv", std::move(uvs));
  }
  return made;
}

Geometry line(const PhVector3f &from, const PhVector3f &to, int points) {
  points = std::clamp(points, 2, 1'000'000);
  std::vector<PhVector3f> positions;
  std::vector<uint32_t> corners(static_cast<size_t>(points));
  std::iota(corners.begin(), corners.end(), 0u);
  for (int i = 0; i < points; ++i)
    positions.push_back(from + (to - from) * (float(i) / float(points - 1)));
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), {0, static_cast<uint32_t>(points)},
                 {FaceKind::Line});
  return made;
}

// ── Looking at it ────────────────────────────────────────────────────────────

Facing facingOf(const PhGeometry &geometry) {
  Facing facing;
  const size_t count = geometry.faceCount();
  facing.normals.reserve(count);
  facing.areas.reserve(count);
  facing.middles.reserve(count);
  for (size_t face = 0; face < count; ++face) {
    const Vector3f sum = geometry.faceKind(face) == FaceKind::Polygon
                             ? facingSum(geometry, face)
                             : Vector3f(Vector3f::Zero());
    Vector3f middle = Vector3f::Zero();
    const auto corners = geometry.cornersOf(face);
    for (const uint32_t point : corners)
      middle += geometry.positions()[point].toEigen();
    facing.normals.emplace_back(normalized(sum, Vector3f::Zero()));
    facing.areas.push_back(0.5f * sum.norm());
    facing.middles.emplace_back(
        Vector3f(middle / float(std::max<size_t>(corners.size(), 1))));
  }
  return facing;
}

std::vector<PhVector3f> pointNormals(const PhGeometry &geometry) {
  if (const auto *own = geometry.find<PhVector3f>(Part::Points, "normal"))
    return *own;
  std::vector<Vector3f> sums(geometry.pointCount(), Vector3f::Zero());
  const auto *corner = geometry.find<PhVector3f>(Part::Corners, "normal");
  for (size_t face = 0; face < geometry.faceCount(); ++face) {
    if (geometry.faceKind(face) != FaceKind::Polygon)
      continue;
    const Vector3f sum = facingSum(geometry, face);
    for (uint32_t c = geometry.starts()[face]; c < geometry.starts()[face + 1];
         ++c)
      sums[geometry.corners()[c]] +=
          corner ? Vector3f((*corner)[c].toEigen() * sum.norm()) : sum;
  }
  std::vector<PhVector3f> normals;
  normals.reserve(sums.size());
  for (const Vector3f &sum : sums)
    normals.emplace_back(normalized(sum, Vector3f::UnitY()));
  return normals;
}

// ── As a whole ───────────────────────────────────────────────────────────────

Geometry transform(const Geometry &geometry, const PhMatrix4f &by) {
  const Eigen::Matrix4f &all = by.toEigen();
  if (all.isIdentity(0.0f))
    return geometry;
  const Eigen::Matrix3f turn = all.topLeftCorner<3, 3>();
  const Vector3f shift = all.topRightCorner<3, 1>();
  const float volume = turn.determinant();
  // Of normals; flat, it has none to speak of.
  const Eigen::Matrix3f facing =
      volume != 0.0f ? Eigen::Matrix3f(turn.inverse().transpose()) : turn;
  auto made = std::make_shared<PhGeometry>(*geometry);
  std::vector<PhVector3f> positions;
  positions.reserve(geometry->pointCount());
  for (const PhVector3f &at : geometry->positions())
    positions.emplace_back(Vector3f(turn * at.toEigen() + shift));
  made->setPositions(std::move(positions));
  for (const Part part : {Part::Points, Part::Corners})
    if (const auto *normals = geometry->find<PhVector3f>(part, "normal")) {
      std::vector<PhVector3f> turned;
      turned.reserve(normals->size());
      for (const PhVector3f &normal : *normals)
        turned.emplace_back(
            normalized(facing * normal.toEigen(), normal.toEigen()));
      made->setColumn(part, "normal", std::move(turned));
    }
  if (const auto *moving =
          geometry->find<PhVector3f>(Part::Points, "velocity")) {
    std::vector<PhVector3f> turned;
    turned.reserve(moving->size());
    for (const PhVector3f &way : *moving)
      turned.emplace_back(Vector3f(turn * way.toEigen()));
    made->setColumn(Part::Points, "velocity", std::move(turned));
  }
  if (geometry->copyCount() > 0) {
    std::vector<PhGeometry::Copy> copies(geometry->copies().begin(),
                                         geometry->copies().end());
    for (auto &copy : copies)
      copy.place = PhMatrix4f(Eigen::Matrix4f(all * copy.place.toEigen()));
    made->setCopies(std::move(copies),
                    {geometry->shapes().begin(), geometry->shapes().end()});
  }
  if (volume >= 0.0f)
    return made;
  // A mirror image goes round the other way.
  std::vector<uint32_t> order(geometry->cornerCount()), corners;
  std::iota(order.begin(), order.end(), 0u);
  for (size_t face = 0; face < geometry->faceCount(); ++face)
    if (geometry->faceKind(face) == FaceKind::Polygon)
      std::reverse(order.begin() + geometry->starts()[face],
                   order.begin() + geometry->starts()[face + 1]);
  for (const uint32_t c : order)
    corners.push_back(geometry->corners()[c]);
  const PhGeometry before = *made;
  made->setFaces(std::move(corners),
                 {geometry->starts().begin(), geometry->starts().end()},
                 {geometry->faceKinds().begin(), geometry->faceKinds().end()});
  pickColumns(*made, before, Part::Corners, order);
  return made;
}

Geometry moved(const Geometry &geometry, std::vector<PhVector3f> positions) {
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->setPositions(std::move(positions));
  const auto *corner = geometry->find<PhVector3f>(Part::Corners, "normal");
  const auto *point = geometry->find<PhVector3f>(Part::Points, "normal");
  if ((!corner && !point) || geometry->faceCount() == 0)
    return made;
  const Around around(*geometry);
  std::vector<Vector3f> before(geometry->faceCount()), after(before.size());
  for (size_t face = 0; face < before.size(); ++face) {
    before[face] = facingSum(*geometry, face);
    after[face] = facingSum(*made, face);
  }
  const auto turned = [](const PhVector3f &normal, const Vector3f &from,
                         const Vector3f &to) {
    if (from.squaredNorm() < 1e-30f || to.squaredNorm() < 1e-30f)
      return normal;
    return PhVector3f(normalized(Eigen::Quaternionf::FromTwoVectors(from, to) *
                                     normal.toEigen(),
                                 normal.toEigen()));
  };
  if (corner) {
    std::vector<PhVector3f> normals(corner->size());
    for (size_t p = 0; p < geometry->pointCount(); ++p)
      for (const uint32_t c : around.at(p)) {
        // With the faces that share its normal: a hard edge stays one.
        Vector3f from = Vector3f::Zero(), to = Vector3f::Zero();
        for (const uint32_t other : around.at(p))
          if (((*corner)[other] - (*corner)[c]).length() < 1e-3f) {
            from += before[around.faceOf[other]];
            to += after[around.faceOf[other]];
          }
        normals[c] = turned((*corner)[c], from, to);
      }
    made->setColumn(Part::Corners, "normal", std::move(normals));
  }
  if (point) {
    std::vector<PhVector3f> normals(point->size());
    for (size_t p = 0; p < geometry->pointCount(); ++p) {
      Vector3f from = Vector3f::Zero(), to = Vector3f::Zero();
      for (const uint32_t c : around.at(p)) {
        from += before[around.faceOf[c]];
        to += after[around.faceOf[c]];
      }
      normals[p] = turned((*point)[p], from, to);
    }
    made->setColumn(Part::Points, "normal", std::move(normals));
  }
  return made;
}

Geometry merge(std::span<const Geometry> given) {
  std::vector<Geometry> all;
  for (const Geometry &each : given)
    if (each && !each->isEmpty())
      all.push_back(each);
  if (all.empty())
    return std::make_shared<PhGeometry>();
  if (all.size() == 1)
    return all.front();

  std::vector<PhVector3f> positions;
  std::vector<uint32_t> corners, starts{0};
  std::vector<FaceKind> kinds;
  std::vector<PhGeometry::Copy> copies;
  std::vector<Geometry> shapes;
  for (const Geometry &each : all) {
    const auto firstPoint = static_cast<uint32_t>(positions.size()),
               firstCorner = static_cast<uint32_t>(corners.size()),
               firstShape = static_cast<uint32_t>(shapes.size());
    positions.insert(positions.end(), each->positions().begin(),
                     each->positions().end());
    for (const uint32_t point : each->corners())
      corners.push_back(firstPoint + point);
    for (size_t face = 0; face < each->faceCount(); ++face) {
      starts.push_back(firstCorner + each->starts()[face + 1]);
      kinds.push_back(each->faceKind(face));
    }
    for (PhGeometry::Copy copy : each->copies()) {
      copy.shape += firstShape;
      copies.push_back(copy);
    }
    shapes.insert(shapes.end(), each->shapes().begin(), each->shapes().end());
  }
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
  made->setCopies(std::move(copies), std::move(shapes));

  for (const Part part :
       {Part::Points, Part::Corners, Part::Faces, Part::Copies}) {
    std::vector<const PhGeometryColumn *> columns; // the first of each name
    for (const Geometry &each : all)
      for (const PhGeometryColumn &column : each->columns(part))
        if (std::ranges::none_of(columns, [&](const auto *known) {
              return known->name == column.name;
            }))
          columns.push_back(&column);
    for (const PhGeometryColumn *like : columns) {
      // Where one place is, among the geometries and in its own.
      std::vector<size_t> firsts{0};
      std::vector<const PhGeometryColumn *> own, points;
      std::vector<std::vector<PhVector3f>> normals(all.size());
      for (size_t i = 0; i < all.size(); ++i) {
        firsts.push_back(firsts.back() + all[i]->count(part));
        own.push_back(all[i]->column(part, like->name));
        points.push_back(part == Part::Corners
                             ? all[i]->column(Part::Points, like->name)
                             : nullptr);
        if (!own.back() && like->name == "normal")
          normals[i] = part == Part::Corners
                           ? cornerNormals(*all[i], true).value()
                       : part == Part::Points ? pointNormals(*all[i])
                                              : std::vector<PhVector3f>{};
      }
      size_t in = 0;
      const auto locate = [&](size_t index) {
        if (index < firsts[in])
          in = 0;
        while (index >= firsts[in + 1])
          ++in;
        return index - firsts[in];
      };
      made->setColumn(
          part, like->name,
          ::made(
              *like->values, firsts.back(),
              [&](size_t index, float (&numbers)[4]) {
                const size_t place = locate(index);
                if (own[in]) {
                  own[in]->read(place, numbers);
                  if (like->width() == 4 && own[in]->width() < 4)
                    numbers[3] = 1.0f;
                } else if (!normals[in].empty()) {
                  for (int k = 0; k < 3; ++k)
                    numbers[k] = normals[in][place][k];
                } else if (points[in]) {
                  points[in]->read(all[in]->corners()[place], numbers);
                } else {
                  fallbackOf(like->name, numbers);
                }
              },
              [&](size_t index) -> std::string {
                const size_t place = locate(index);
                return own[in] ? textAt(*own[in], place) : std::string();
              }));
    }
  }
  return made;
}

Geometry written(const Geometry &geometry, bool *cutShort) {
  if (geometry->copyCount() == 0)
    return geometry;
  std::vector<Geometry> shapes;
  for (const Geometry &shape : geometry->shapes())
    shapes.push_back(written(shape, cutShort));
  auto own = std::make_shared<PhGeometry>(*geometry);
  own->setCopies({}, {});
  std::vector<Geometry> all{own};
  size_t points = own->pointCount();
  const PhGeometryColumn *color = geometry->column(Part::Copies, "color");
  for (uint32_t i = 0; i < geometry->copyCount(); ++i) {
    const PhGeometry::Copy &copy = geometry->copies()[i];
    if (copy.shape >= shapes.size())
      continue;
    const Geometry &shape = shapes[copy.shape];
    points += shape->pointCount();
    if (points > kMostPoints) {
      if (cutShort)
        *cutShort = true;
      break;
    }
    auto placed = std::make_shared<PhGeometry>(*transform(shape, copy.place));
    // What a copy has, each of its faces has.
    for (const PhGeometryColumn &column : geometry->columns(Part::Copies))
      if (column.name != "color")
        placed->setColumn(
            Part::Faces,
            picked(column, std::vector<uint32_t>(placed->faceCount(), i)));
    if (color) {
      float over[4];
      color->read(i, over);
      if (color->width() < 4)
        over[3] = 1.0f;
      bool isOnIt = false;
      for (const Part part : {Part::Corners, Part::Points, Part::Faces}) {
        const PhGeometryColumn *its = placed->column(part, "color");
        if (!its)
          continue;
        isOnIt = true;
        std::vector<PhVector4f> colors(its->count());
        for (size_t k = 0; k < colors.size(); ++k) {
          float numbers[4];
          its->read(k, numbers);
          if (its->width() < 4)
            numbers[3] = 1.0f;
          colors[k] = {numbers[0] * over[0], numbers[1] * over[1],
                       numbers[2] * over[2], numbers[3] * over[3]};
        }
        placed->setColumn(part, "color", std::move(colors));
      }
      if (!isOnIt)
        placed->setColumn(Part::Corners, "color",
                          std::vector<PhVector4f>(
                              placed->cornerCount(),
                              PhVector4f(over[0], over[1], over[2], over[3])));
    }
    all.push_back(std::move(placed));
  }
  return merge(all);
}

Geometry keep(const Geometry &geometry, PhGeometryPart part,
              std::span<const char> stays) {
  const auto isKept = [](char each) { return each != 0; };
  if (stays.size() != geometry->count(part) ||
      std::ranges::all_of(stays, isKept))
    return geometry;
  auto made = std::make_shared<PhGeometry>(*geometry);
  if (part == Part::Copies) {
    std::vector<uint32_t> from;
    std::vector<PhGeometry::Copy> copies;
    for (uint32_t i = 0; i < stays.size(); ++i)
      if (stays[i]) {
        from.push_back(i);
        copies.push_back(geometry->copies()[i]);
      }
    made->setCopies(std::move(copies),
                    {geometry->shapes().begin(), geometry->shapes().end()});
    pickColumns(*made, *geometry, Part::Copies, from);
    return made;
  }
  std::vector<char> points(geometry->pointCount(), 1);
  if (part == Part::Points)
    points.assign(stays.begin(), stays.end());
  std::vector<uint32_t> faces;
  std::vector<char> had(geometry->pointCount(), 0), has(had);
  for (uint32_t face = 0; face < geometry->faceCount(); ++face) {
    const auto corners = geometry->cornersOf(face);
    bool isThere = part != Part::Faces || stays[face];
    for (uint32_t c = 0; c < corners.size(); ++c)
      isThere = isThere && points[corners[c]] &&
                (part != Part::Corners || stays[geometry->starts()[face] + c]);
    for (const uint32_t point : corners) {
      had[point] = 1;
      has[point] |= char(isThere);
    }
    if (isThere)
      faces.push_back(face);
  }
  if (faces.size() != geometry->faceCount())
    pickFaces(*made, *geometry, faces);
  // Those left by the points that go stay: points are what was asked about.
  if (part != Part::Points)
    for (size_t p = 0; p < points.size(); ++p)
      points[p] = char(!had[p] || has[p]);
  dropPoints(*made, points);
  return made;
}

// ── More of it ───────────────────────────────────────────────────────────────

Geometry scatter(const Geometry &given, const Scatter &how) {
  const Geometry geometry = written(given);
  // Where each triangle ends in all of the area, as far as it is wanted.
  struct Triangle {
    std::array<uint32_t, 3> corners;
    uint32_t face;
  };
  std::vector<Triangle> triangles;
  std::vector<double> ends;
  std::vector<uint32_t> places;
  double area = 0.0;
  for (uint32_t face = 0; face < geometry->faceCount(); ++face) {
    const double much =
        how.much.size() == geometry->faceCount() ? how.much[face] : 1.0;
    if (!(much > 0.0))
      continue;
    triangulate(*geometry, face, places);
    const uint32_t start = geometry->starts()[face];
    for (size_t i = 0; i + 2 < places.size(); i += 3) {
      const Triangle triangle{
          {start + places[i], start + places[i + 1], start + places[i + 2]},
          face};
      const auto at = [&](int k) {
        return geometry->positions()[geometry->corners()[triangle.corners[k]]]
            .toEigen()
            .cast<double>();
      };
      const Eigen::Vector3d a = at(0), b = at(1), c = at(2);
      area += 0.5 * (b - a).cross(c - a).norm() * much;
      triangles.push_back(triangle);
      ends.push_back(area);
    }
  }
  auto made = std::make_shared<PhGeometry>();
  if (!(area > 0.0))
    return made;
  const auto count = static_cast<size_t>(
      std::clamp(std::round(how.perSquareMetre ? double(how.count) * area
                                               : double(how.count)),
                 0.0, double(kMostPoints)));
  std::vector<uint32_t> on(count);
  std::vector<PhVector3f> shares(count), positions(count);
  for (size_t i = 0; i < count; ++i) {
    // One in each equal part of the area: even, and yet not in rows.
    const double place =
        (double(i) + randomOf(how.seed, i, 0)) / double(count) * area;
    on[i] = static_cast<uint32_t>(std::min<size_t>(
        std::ranges::upper_bound(ends, place) - ends.begin(), ends.size() - 1));
    const float side = std::sqrt(randomOf(how.seed, i, 1)),
                along = randomOf(how.seed, i, 2);
    shares[i] = {1.0f - side, side * (1.0f - along), side * along};
    Vector3f at = Vector3f::Zero();
    for (int k = 0; k < 3; ++k)
      at += shares[i][k] *
            geometry
                ->positions()[geometry->corners()[triangles[on[i]].corners[k]]]
                .toEigen();
    positions[i] = PhVector3f(at);
  }
  made->setPositions(std::move(positions));

  // What the place has: of the face, then of its points, then of its corners,
  // the closest last.
  for (const PhGeometryColumn &column : geometry->columns(Part::Faces)) {
    std::vector<uint32_t> from;
    for (const uint32_t triangle : on)
      from.push_back(triangles[triangle].face);
    made->setColumn(Part::Points, picked(column, from));
  }
  const auto between = [&](const PhGeometryColumn &column, bool ofPoints) {
    const auto placeOf = [&](size_t i, int k) {
      const uint32_t corner = triangles[on[i]].corners[k];
      return ofPoints ? geometry->corners()[corner] : corner;
    };
    made->setColumn(
        Part::Points, column.name,
        ::made(
            *column.values, count,
            [&](size_t i, float (&numbers)[4]) {
              std::ranges::fill(numbers, 0.0f);
              for (int k = 0; k < 3; ++k) {
                float some[4];
                column.read(placeOf(i, k), some);
                for (int n = 0; n < 4; ++n)
                  numbers[n] += some[n] * shares[i][k];
              }
            },
            [&](size_t i) { return textAt(column, placeOf(i, 0)); }));
  };
  for (const PhGeometryColumn &column : geometry->columns(Part::Points))
    between(column, true);
  for (const PhGeometryColumn &column : geometry->columns(Part::Corners))
    between(column, false);
  const auto normals = cornerNormals(*geometry, true).value();
  std::vector<PhVector3f> facing(count);
  for (size_t i = 0; i < count; ++i) {
    Vector3f sum = Vector3f::Zero();
    for (int k = 0; k < 3; ++k)
      sum += shares[i][k] * normals[triangles[on[i]].corners[k]].toEigen();
    facing[i] = PhVector3f(normalized(sum, Vector3f::UnitY()));
  }
  made->setColumn(Part::Points, "normal", std::move(facing));
  return made;
}

Geometry copyTo(const Geometry &points, const Geometry &shape,
                const Placing &how) {
  auto made = std::make_shared<PhGeometry>();
  if (shape->isEmpty() || points->pointCount() == 0)
    return made;
  const PhGeometryColumn *size = points->column(Part::Points, "size"),
                         *rotation = points->column(Part::Points, "rotation");
  // Without faces and without normals of their own there is no way they face.
  const bool facesOut =
      how.facesOut && (points->faceCount() > 0 ||
                       points->column(Part::Points, "normal") != nullptr);
  const std::vector<PhVector3f> normals =
      facesOut ? pointNormals(*points) : std::vector<PhVector3f>{};
  std::vector<PhGeometry::Copy> copies(points->pointCount());
  for (size_t i = 0; i < copies.size(); ++i) {
    Eigen::Quaternionf turn = Eigen::Quaternionf::Identity();
    if (facesOut)
      turn = Eigen::Quaternionf::FromTwoVectors(Vector3f::UnitY(),
                                                normals[i].toEigen());
    float numbers[4];
    if (rotation) {
      rotation->read(i, numbers);
      turn = turn * PhQuaternionf::fromEulerYXZ({numbers[0] * kRadians,
                                                 numbers[1] * kRadians,
                                                 numbers[2] * kRadians})
                        .toEigen();
    }
    if (how.turnSpread != 0.0f)
      turn = turn * Eigen::AngleAxisf((randomOf(how.seed, i, 3) - 0.5f) *
                                          how.turnSpread * kRadians,
                                      Vector3f::UnitY());
    Vector3f scale = Vector3f::Constant(
        how.size * (1.0f - how.sizeSpread * randomOf(how.seed, i, 4)));
    if (size) {
      size->read(i, numbers);
      scale = size->width() == 3 ? Vector3f(scale.cwiseProduct(Vector3f(
                                       numbers[0], numbers[1], numbers[2])))
                                 : Vector3f(scale * numbers[0]);
    }
    Eigen::Matrix4f place = Eigen::Matrix4f::Identity();
    place.topLeftCorner<3, 3>() = turn.toRotationMatrix() * scale.asDiagonal();
    place.topRightCorner<3, 1>() = points->positions()[i].toEigen();
    copies[i].place = PhMatrix4f(place);
  }
  made->setCopies(std::move(copies), {shape});
  for (const PhGeometryColumn &column : points->columns(Part::Points))
    if (column.name != "size" && column.name != "rotation" &&
        column.name != "normal" && column.name != "uv")
      made->setColumn(Part::Copies, column);
  return made;
}

Geometry extrude(const Geometry &given, const Push &push) {
  const Geometry geometry = written(given);
  const size_t faces = geometry->faceCount();
  const auto muchOf = [&](size_t face) {
    if (geometry->faceKind(face) != FaceKind::Polygon ||
        geometry->cornersOf(face).size() < 3)
      return 0.0f;
    return push.much.size() == faces ? push.much[face] : 1.0f;
  };
  if (push.distance == 0.0f && (push.inset <= 0.0f || push.together))
    return geometry;
  const Facing facing = facingOf(*geometry);
  const auto normals = cornerNormals(*geometry, false);

  std::vector<PhVector3f> positions(geometry->positions().begin(),
                                    geometry->positions().end());
  std::vector<uint32_t> pointFrom(positions.size());
  std::iota(pointFrom.begin(), pointFrom.end(), 0u);
  const auto newPoint = [&](uint32_t like, const Vector3f &at) {
    positions.emplace_back(at);
    pointFrom.push_back(like);
    return static_cast<uint32_t>(positions.size() - 1);
  };
  std::vector<uint32_t> corners(geometry->corners().begin(),
                                geometry->corners().end()),
      starts(geometry->starts().begin(), geometry->starts().end());
  std::vector<uint32_t> cornerFrom(corners.size()), faceFrom(faces);
  std::iota(cornerFrom.begin(), cornerFrom.end(), 0u);
  std::iota(faceFrom.begin(), faceFrom.end(), 0u);
  std::vector<int32_t> top(faces, 0), side(faces, 0);
  std::vector<PhVector3f> sideNormals;
  std::vector<uint32_t> pushed;

  if (push.together) {
    // Each point as far along the mean of its faces as takes them where they
    // are to be.
    std::vector<Vector3f> ways(geometry->pointCount(), Vector3f::Zero());
    std::vector<float> much(geometry->pointCount(), 0.0f);
    std::vector<uint32_t> counts(geometry->pointCount(), 0);
    for (uint32_t face = 0; face < faces; ++face)
      if (const float wanted = muchOf(face); wanted != 0.0f)
        for (const uint32_t point : geometry->cornersOf(face)) {
          ways[point] += facing.normals[face].toEigen();
          much[point] += wanted;
          ++counts[point];
        }
    std::vector<float> least(geometry->pointCount(), 1.0f);
    for (uint32_t face = 0; face < faces; ++face)
      if (muchOf(face) != 0.0f)
        for (const uint32_t point : geometry->cornersOf(face))
          least[point] =
              std::min(least[point], normalized(ways[point], Vector3f::Zero())
                                         .dot(facing.normals[face].toEigen()));
    for (uint32_t point = 0; point < ways.size(); ++point)
      if (counts[point] > 0)
        pushed.push_back(newPoint(
            point, geometry->positions()[point].toEigen() +
                       normalized(ways[point], Vector3f::Zero()) *
                           (push.distance * much[point] / float(counts[point]) /
                            std::max(least[point], 0.3f))));
      else
        pushed.push_back(kNone);
  }

  // The edges that faces go up by, each the way its face has it.
  std::map<std::pair<uint32_t, uint32_t>, int> edges;
  if (push.together)
    for (uint32_t face = 0; face < faces; ++face)
      if (muchOf(face) != 0.0f) {
        const auto ring = geometry->cornersOf(face);
        for (size_t i = 0; i < ring.size(); ++i)
          ++edges[{ring[i], ring[(i + 1) % ring.size()]}];
      }

  for (uint32_t face = 0; face < faces; ++face) {
    const float much = muchOf(face);
    if (much == 0.0f)
      continue;
    top[face] = 1;
    const auto ring = geometry->cornersOf(face);
    const uint32_t start = geometry->starts()[face];
    const auto count = static_cast<uint32_t>(ring.size());
    std::vector<uint32_t> up(count);
    const Vector3f way = facing.normals[face].toEigen() * push.distance * much,
                   middle = facing.middles[face].toEigen();
    for (uint32_t i = 0; i < count; ++i) {
      if (push.together) {
        up[i] = pushed[ring[i]];
      } else {
        const Vector3f at = geometry->positions()[ring[i]].toEigen();
        up[i] = newPoint(
            ring[i],
            at + (middle - at) * std::clamp(push.inset, 0.0f, 1.0f) + way);
      }
      corners[start + i] = up[i];
    }
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t j = (i + 1) % count;
      if (push.together && edges.contains({ring[j], ring[i]}))
        continue;
      corners.insert(corners.end(), {ring[i], ring[j], up[j], up[i]});
      cornerFrom.insert(cornerFrom.end(),
                        {start + i, start + j, start + j, start + i});
      starts.push_back(static_cast<uint32_t>(corners.size()));
      faceFrom.push_back(face);
      top.push_back(0);
      side.push_back(1);
      if (normals) {
        const auto at = [&](uint32_t point) {
          return positions[point].toEigen();
        };
        const Vector3f normal =
            normalized((at(up[j]) - at(ring[i])).cross(at(up[i]) - at(ring[j])),
                       Vector3f::UnitY());
        sideNormals.insert(sideNormals.end(), 4, PhVector3f(normal));
      }
    }
  }
  if (std::ranges::find(top, 1) == top.end())
    return geometry;

  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  std::vector<FaceKind> kinds;
  for (const uint32_t face : faceFrom)
    kinds.push_back(geometry->faceKind(face));
  std::vector<char> used(made->pointCount(), 0), had(geometry->pointCount(), 0);
  for (const uint32_t point : corners)
    used[point] = 1;
  for (const uint32_t point : geometry->corners())
    had[point] = 1;
  for (size_t p = 0; p < had.size(); ++p)
    used[p] |= char(!had[p]);
  made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
  pickColumns(*made, *geometry, Part::Points, pointFrom);
  pickColumns(*made, *geometry, Part::Corners, cornerFrom);
  pickColumns(*made, *geometry, Part::Faces, faceFrom);
  if (normals) {
    std::vector<PhVector3f> all = *normals;
    all.insert(all.end(), sideNormals.begin(), sideNormals.end());
    made->removeColumn(Part::Points, "normal");
    made->setColumn(Part::Corners, "normal", std::move(all));
  }
  made->setColumn(Part::Faces, "top", std::move(top));
  made->setColumn(Part::Faces, "side", std::move(side));
  dropPoints(*made, used);
  return made;
}

} // namespace PhGeometryModify
