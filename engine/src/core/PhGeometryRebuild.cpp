#include "core/PhGeometryRebuild.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryNear.hpp"
#include "core/PhGeometryParts.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshRebuild.hpp"
#include "math/PhAABB.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

using namespace PhGeometryParts;
using Edge = Edges::Edge;
using Geometry = PhGeometry::Ref;

namespace {

// Of the triangles that close a cut, until they have the one they are to have.
// Values go from one geometry to another as floats, which have this one.
constexpr uint32_t kInside = 1u << 24;

Vector3f unitOf(const PhGeometry &geometry, size_t face) {
  return normalized(facingSum(geometry, face), Vector3f::Zero());
}

// Whether the two faces of an edge show as one there.
std::vector<char> sharpOf(const PhGeometry &geometry, const Edges &edges,
                          float crease) {
  std::vector<Vector3f> facing(geometry.faceCount());
  for (size_t face = 0; face < facing.size(); ++face)
    facing[face] = unitOf(geometry, face);
  // What lies in one plane is no edge, whatever is asked for.
  const float least = std::cos(std::max(crease, 0.05f) * kRadians);
  std::vector<char> sharp(edges.all.size(), 0);
  for (size_t i = 0; i < sharp.size(); ++i) {
    const Edge &edge = edges.all[i];
    sharp[i] = edge.faces != 2 ||
               (crease < 180.0f &&
                facing[edge.face[0]].dot(facing[edge.face[1]]) < least);
  }
  return sharp;
}

// A normal for each corner: the mean of the faces around its point, up to the
// sharp edges, each by its angle there.
std::vector<PhVector3f> normalsOf(const PhGeometry &geometry,
                                  const Edges &edges,
                                  const std::vector<char> &sharp) {
  const auto corners = geometry.corners();
  std::vector<uint32_t> group(corners.size());
  std::iota(group.begin(), group.end(), 0u);
  const auto top = [&](uint32_t c) {
    while (group[c] != c)
      c = group[c] = group[group[c]];
    return c;
  };
  const auto nextOf = [&](uint32_t face, uint32_t c) {
    return c + 1 < geometry.starts()[face + 1] ? c + 1
                                               : geometry.starts()[face];
  };
  for (size_t i = 0; i < edges.all.size(); ++i) {
    const Edge &edge = edges.all[i];
    if (sharp[i] || edge.faces != 2)
      continue;
    const uint32_t a = edge.corner[0], b = edge.corner[1],
                   afterA = nextOf(edge.face[0], a),
                   afterB = nextOf(edge.face[1], b);
    // The other face mostly goes along it the other way.
    if (corners[a] == corners[b]) {
      group[top(a)] = top(b);
      group[top(afterA)] = top(afterB);
    } else {
      group[top(a)] = top(afterB);
      group[top(afterA)] = top(b);
    }
  }
  std::vector<Vector3f> sums(corners.size(), Vector3f::Zero());
  for (uint32_t face = 0; face < geometry.faceCount(); ++face) {
    if (geometry.faceKind(face) != FaceKind::Polygon)
      continue;
    const Vector3f unit = unitOf(geometry, face);
    const uint32_t begin = geometry.starts()[face],
                   end = geometry.starts()[face + 1];
    for (uint32_t c = begin; c < end; ++c) {
      const auto at = [&](uint32_t corner) {
        return geometry.positions()[corners[corner]].toEigen();
      };
      const Vector3f to = at(nextOf(face, c)) - at(c),
                     back = at(c > begin ? c - 1 : end - 1) - at(c);
      const float angle = std::atan2(to.cross(back).norm(), to.dot(back));
      sums[top(c)] += unit * std::max(angle, 1e-4f);
    }
  }
  std::vector<PhVector3f> normals(corners.size());
  for (uint32_t c = 0; c < normals.size(); ++c)
    normals[c] = PhVector3f(normalized(sums[top(c)], Vector3f::UnitY()));
  return normals;
}

PhAABB boundsOf(const PhGeometry &geometry) {
  PhAABB bounds;
  for (const PhVector3f &at : geometry.positions())
    bounds.expand(at);
  return bounds;
}

bool hasPolygons(const PhGeometry &geometry) {
  if (!geometry.hasLines())
    return geometry.faceCount() > 0;
  return std::ranges::find(geometry.faceKinds(), FaceKind::Polygon) !=
         geometry.faceKinds().end();
}

// What a mesh holds itself.
bool isOfMesh(const std::string &name) {
  return name == "normal" || name == "color" || name == "uv" ||
         name == "material";
}

// The other values of `from` onto what was made of it.
void carry(PhGeometry &to, const Geometry &from) {
  const auto isOwn = [&](Part part) {
    return std::ranges::any_of(from->columns(part), [](const auto &column) {
      return !isOfMesh(column.name);
    });
  };
  const bool ofPoints = isOwn(Part::Points), ofCorners = isOwn(Part::Corners),
             ofFaces = isOwn(Part::Faces);
  if (!ofPoints && !ofCorners && !ofFaces)
    return;
  const PhGeometryNear near(from);
  const auto take = [&](Part part, const Mix &mix) {
    for (const PhGeometryColumn &column : from->columns(part))
      if (!isOfMesh(column.name))
        to.setColumn(part, mixed(column, mix));
  };
  if (ofPoints) {
    Mix mix;
    for (const PhVector3f &at : to.positions()) {
      const auto place = near.nearest(at);
      for (size_t k = 0; place && k < 3; ++k)
        mix.add(place->points[k], place->shares[k]);
      mix.end();
    }
    take(Part::Points, mix);
  }
  const PhGeometryModify::Facing facing = PhGeometryModify::facingOf(to);
  if (ofCorners) {
    Mix mix;
    for (uint32_t face = 0; face < to.faceCount(); ++face)
      for (const uint32_t point : to.cornersOf(face)) {
        // A little within its face, so that of the faces that meet there it is
        // the same one.
        const Vector3f at = to.positions()[point].toEigen();
        const auto place = near.nearest(PhVector3f(
            Vector3f(at + (facing.middles[face].toEigen() - at) * 0.01f)));
        for (size_t k = 0; place && k < 3; ++k)
          mix.add(place->corners[k], place->shares[k]);
        mix.end();
      }
    take(Part::Corners, mix);
  }
  if (ofFaces) {
    std::vector<uint32_t> faces;
    for (const PhVector3f &middle : facing.middles) {
      const auto place = near.nearest(middle);
      faces.push_back(place ? place->face : 0);
    }
    for (const PhGeometryColumn &column : from->columns(Part::Faces))
      if (!isOfMesh(column.name))
        to.setColumn(Part::Faces, picked(column, faces));
  }
}

// Its lines and loose points by themselves; null where there are none.
Geometry restOf(const Geometry &geometry) {
  std::vector<char> isMeant(geometry->faceCount(), 0);
  bool any = false;
  for (size_t face = 0; face < isMeant.size(); ++face) {
    isMeant[face] = geometry->faceKind(face) != FaceKind::Polygon;
    any = any || isMeant[face];
  }
  std::vector<char> had(geometry->pointCount(), 0);
  for (const uint32_t point : geometry->corners())
    had[point] = 1;
  if (!any && std::ranges::find(had, 0) == had.end())
    return nullptr;
  return PhGeometryModify::keep(geometry, Part::Faces, isMeant);
}

// The faces that close a cut told apart, with a material of their own.
void markInside(PhGeometry &geometry, int slot) {
  const auto *slots = geometry.find<int32_t>(Part::Faces, "material");
  std::vector<int32_t> inside(geometry.faceCount(), 0);
  if (!slots) {
    geometry.setColumn(Part::Faces, "inside", std::move(inside));
    return;
  }
  std::vector<int32_t> materials = *slots;
  for (size_t i = 0; i < materials.size(); ++i)
    if (materials[i] == int32_t(kInside)) {
      inside[i] = 1;
      materials[i] = std::max(slot, 0);
    }
  if (std::ranges::all_of(materials, [](int32_t each) { return each == 0; }))
    geometry.removeColumn(Part::Faces, "material");
  else
    geometry.setColumn(Part::Faces, "material", std::move(materials));
  geometry.setColumn(Part::Faces, "inside", std::move(inside));
}

} // namespace

namespace PhGeometryRebuild {

// ── Subdivide ────────────────────────────────────────────────────────────────

Geometry subdivide(const Geometry &given, const Subdivide &how, int *reached) {
  if (reached)
    *reached = 0;
  if (how.levels <= 0)
    return given;
  Geometry geometry = PhGeometryModify::written(given);
  if (!hasPolygons(*geometry)) {
    if (reached)
      *reached = how.levels;
    return given;
  }
  // By edge: a sharp one stays one, in both its halves, however flat it gets.
  std::vector<char> sharp;
  for (int level = 0; level < how.levels; ++level) {
    const PhGeometry &from = *geometry;
    if (from.cornerCount() > how.mostFaces)
      break;
    const Edges edges(from);
    if (level == 0)
      sharp = sharpOf(from, edges, how.crease);
    const auto corners = from.corners();
    const auto pointCount = static_cast<uint32_t>(from.pointCount()),
               edgeCount = static_cast<uint32_t>(edges.all.size());

    // The points there were, one for each edge, one for each face.
    std::vector<uint32_t> faceOf; // the polygons
    for (uint32_t face = 0; face < from.faceCount(); ++face)
      if (from.faceKind(face) == FaceKind::Polygon)
        faceOf.push_back(face);
    Mix points;
    if (how.round) {
      std::vector<uint32_t> sharpAt(pointCount, 0), first(pointCount, kNone),
          second(first);
      for (uint32_t i = 0; i < edgeCount; ++i)
        if (sharp[i])
          for (const auto &[at, other] :
               {std::pair(edges.all[i].a, edges.all[i].b),
                std::pair(edges.all[i].b, edges.all[i].a)}) {
            (sharpAt[at] == 0 ? first : second)[at] = other;
            ++sharpAt[at];
          }
      const Around around(from);
      for (uint32_t p = 0; p < pointCount; ++p) {
        uint32_t faces = 0;
        for (const uint32_t c : around.at(p))
          faces += from.faceKind(around.faceOf[c]) == FaceKind::Polygon;
        // The corner of a sheet stays one, as what no face has does.
        if (faces < 2 || sharpAt[p] > 2) {
          points.same(p);
          continue;
        }
        if (sharpAt[p] == 2) {
          points.add(p, 0.75f);
          points.add(first[p], 0.125f);
          points.add(second[p], 0.125f);
          points.end();
          continue;
        }
        // (faces' middles + 2 edges' middles + (n - 3) itself) / n, where each
        // of the n edges is counted from both faces it is in.
        const float n = float(faces), each = 1.0f / (n * n);
        float own = (n - 3.0f) / n;
        for (const uint32_t c : around.at(p)) {
          const uint32_t face = around.faceOf[c];
          if (from.faceKind(face) != FaceKind::Polygon)
            continue;
          const auto ring = from.cornersOf(face);
          const auto count = static_cast<uint32_t>(ring.size());
          for (const uint32_t point : ring)
            points.add(point, each / float(count));
          const uint32_t i = c - from.starts()[face];
          own += each;
          points.add(ring[(i + 1) % count], each * 0.5f);
          points.add(ring[(i + count - 1) % count], each * 0.5f);
        }
        points.add(p, own);
        points.end();
      }
    } else {
      for (uint32_t p = 0; p < pointCount; ++p)
        points.same(p);
    }
    for (uint32_t i = 0; i < edgeCount; ++i) {
      const Edge &edge = edges.all[i];
      if (!how.round || sharp[i]) {
        points.add(edge.a, 0.5f);
        points.add(edge.b, 0.5f);
      } else {
        points.add(edge.a, 0.25f);
        points.add(edge.b, 0.25f);
        for (const uint32_t face : edge.face) {
          const auto ring = from.cornersOf(face);
          for (const uint32_t point : ring)
            points.add(point, 0.25f / float(ring.size()));
        }
      }
      points.end();
    }
    for (const uint32_t face : faceOf) {
      const auto ring = from.cornersOf(face);
      for (const uint32_t point : ring)
        points.add(point, 1.0f / float(ring.size()));
      points.end();
    }

    // Around each corner there was, a face of four. Lines as they were.
    std::vector<uint32_t> into, starts{0}, fromFace;
    std::vector<FaceKind> kinds;
    Mix at; // of corners
    for (uint32_t face = 0, polygon = 0; face < from.faceCount(); ++face) {
      const uint32_t begin = from.starts()[face],
                     count = from.starts()[face + 1] - begin;
      if (from.faceKind(face) != FaceKind::Polygon) {
        for (uint32_t c = begin; c < begin + count; ++c) {
          into.push_back(corners[c]);
          at.same(c);
        }
        starts.push_back(static_cast<uint32_t>(into.size()));
        kinds.push_back(from.faceKind(face));
        fromFace.push_back(face);
        continue;
      }
      const uint32_t middle = pointCount + edgeCount + polygon++;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t c = begin + i, next = begin + (i + 1) % count,
                       before = begin + (i + count - 1) % count;
        into.insert(into.end(), {corners[c], pointCount + edges.of[c], middle,
                                 pointCount + edges.of[before]});
        starts.push_back(static_cast<uint32_t>(into.size()));
        kinds.push_back(FaceKind::Polygon);
        fromFace.push_back(face);
        at.same(c);
        at.add(c, 0.5f);
        at.add(next, 0.5f);
        at.end();
        for (uint32_t k = begin; k < begin + count; ++k)
          at.add(k, 1.0f / float(count));
        at.end();
        at.add(before, 0.5f);
        at.add(c, 0.5f);
        at.end();
      }
    }
    auto made = std::make_shared<PhGeometry>();
    made->setPositions(mixed(from.positions(), points));
    made->setFaces(std::move(into), std::move(starts), std::move(kinds));
    mixColumns(*made, from, Part::Points, points);
    mixColumns(*made, from, Part::Corners, at);
    pickColumns(*made, from, Part::Faces, fromFace);

    std::vector<char> halves;
    const Edges after(*made);
    halves.reserve(after.all.size());
    for (const Edge &edge : after.all) {
      // One end of a half is where the edge had its middle, the other an old
      // point; within a face it joins two new ones.
      const uint32_t old = std::min(edge.a, edge.b),
                     middle = std::max(edge.a, edge.b);
      halves.push_back(edge.faces != 2 ||
                       (old < pointCount && middle >= pointCount &&
                        middle < pointCount + edgeCount &&
                        sharp[middle - pointCount]));
    }
    sharp = std::move(halves);
    geometry = std::move(made);
    if (reached)
      *reached = level + 1;
  }
  if (!how.round || geometry->faceCount() == given->faceCount())
    return geometry;
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->removeColumn(Part::Points, "normal");
  made->setColumn(Part::Corners, "normal",
                  normalsOf(*made, Edges(*made), sharp));
  return made;
}

// ── Normals ──────────────────────────────────────────────────────────────────

Geometry shade(const Geometry &given, float crease, Facing facing,
               Shading *shading) {
  if (shading)
    *shading = {};
  const Geometry geometry = PhGeometryModify::written(given);
  if (!hasPolygons(*geometry))
    return given;
  auto made = std::make_shared<PhGeometry>(*geometry);
  if (facing != Facing::Keep) {
    // From face to face: whether each agrees with the first of its part.
    const Edges edges(*made);
    const size_t faces = made->faceCount();
    std::vector<std::vector<std::pair<uint32_t, bool>>> beside(faces);
    for (const Edge &edge : edges.all) {
      if (edge.faces != 2 || edge.face[0] == edge.face[1])
        continue;
      const bool agrees =
          made->corners()[edge.corner[0]] != made->corners()[edge.corner[1]];
      beside[edge.face[0]].emplace_back(edge.face[1], agrees);
      beside[edge.face[1]].emplace_back(edge.face[0], agrees);
    }
    std::vector<char> turns(faces, 0), isSeen(faces, 0);
    const Vector3f origin = boundsOf(*made).isValid()
                                ? boundsOf(*made).min.toEigen()
                                : Vector3f(Vector3f::Zero());
    for (uint32_t first = 0; first < faces; ++first) {
      if (isSeen[first] || made->faceKind(first) != FaceKind::Polygon)
        continue;
      std::vector<uint32_t> part{first};
      isSeen[first] = 1;
      bool isClosed = true;
      double volume = 0.0;
      size_t other = 0;
      for (size_t i = 0; i < part.size(); ++i) {
        const uint32_t face = part[i];
        const float sign = turns[face] ? -1.0f : 1.0f;
        other += turns[face] ? 1 : 0;
        const Vector3f sum = facingSum(*made, face);
        const uint32_t point = made->cornersOf(face).front();
        volume += double(sign) *
                  (made->positions()[point].toEigen() - origin).dot(sum);
        for (uint32_t c = made->starts()[face]; c < made->starts()[face + 1];
             ++c)
          isClosed = isClosed && edges.all[edges.of[c]].faces == 2;
        for (const auto &[next, agrees] : beside[face])
          if (!isSeen[next]) {
            isSeen[next] = 1;
            turns[next] = agrees ? turns[face] : char(!turns[face]);
            part.push_back(next);
          }
      }
      if (isClosed ? (volume >= 0.0) != (facing == Facing::Outward)
                   : other * 2 > part.size())
        for (const uint32_t face : part)
          turns[face] = !turns[face];
    }
    turnFaces(*made, turns, false);
    if (shading)
      shading->turned = static_cast<size_t>(std::ranges::count(turns, char(1)));
  }
  const Edges edges(*made);
  const std::vector<char> sharp = sharpOf(*made, edges, crease);
  if (shading)
    for (size_t i = 0; i < sharp.size(); ++i)
      shading->hard += sharp[i] && edges.all[i].faces >= 2 ? 1 : 0;
  std::vector<PhVector3f> normals = normalsOf(*made, edges, sharp);
  made->removeColumn(Part::Points, "normal");
  made->setColumn(Part::Corners, "normal", std::move(normals));
  return made;
}

// ── Smooth ───────────────────────────────────────────────────────────────────

Geometry smooth(const Geometry &geometry, const Smooth &how) {
  const size_t count = geometry->pointCount();
  if (how.times <= 0 || how.strength <= 0.0f || count == 0)
    return geometry;
  std::vector<std::pair<uint32_t, uint32_t>> joins;
  std::vector<char> held(count, 0);
  for (const Edge &edge : Edges(*geometry).all) {
    if (edge.a == edge.b)
      continue;
    joins.emplace_back(edge.a, edge.b);
    if (edge.faces == 1)
      held[edge.a] = held[edge.b] = 1;
  }
  for (size_t face = 0; face < geometry->faceCount(); ++face) {
    const FaceKind kind = geometry->faceKind(face);
    const auto ring = geometry->cornersOf(face);
    if (kind == FaceKind::Polygon || ring.empty())
      continue;
    for (size_t i = 0; i + 1 < ring.size(); ++i)
      joins.emplace_back(ring[i], ring[i + 1]);
    if (kind == FaceKind::Loop)
      joins.emplace_back(ring.back(), ring.front());
    else
      held[ring.front()] = held[ring.back()] = 1;
  }
  if (joins.empty())
    return geometry;
  std::vector<uint32_t> joined(count, 0);
  for (const auto &[a, b] : joins) {
    ++joined[a];
    ++joined[b];
  }
  std::vector<Vector3f> at, sum(count);
  for (const PhVector3f &position : geometry->positions())
    at.push_back(position.toEigen());
  const auto muchOf = [&](size_t p) {
    return how.much.size() == count ? how.much[p] : 1.0f;
  };
  const auto step = [&](float by) {
    std::ranges::fill(sum, Vector3f::Zero());
    for (const auto &[a, b] : joins) {
      sum[a] += at[b];
      sum[b] += at[a];
    }
    for (size_t p = 0; p < count; ++p)
      if (!held[p] && joined[p] > 0)
        at[p] += (sum[p] / float(joined[p]) - at[p]) * (by * muchOf(p));
  };
  // Taubin, as PhMeshModify::smooth has it.
  const float in = std::min(how.strength, 1.0f) * 0.63f;
  const float out = 1.0f / (0.1f - 1.0f / in);
  for (int i = 0; i < how.times; ++i) {
    step(in);
    if (how.keepVolume)
      step(out);
  }
  return PhGeometryModify::moved(geometry, {at.begin(), at.end()});
}

Geometry move(const Geometry &geometry,
              const std::function<PhVector3f(const PhVector3f &)> &to,
              std::span<const float> much) {
  if (!to || geometry->pointCount() == 0)
    return geometry;
  std::vector<PhVector3f> places;
  places.reserve(geometry->pointCount());
  for (size_t p = 0; p < geometry->pointCount(); ++p) {
    const PhVector3f &at = geometry->positions()[p];
    const float share = much.size() == geometry->pointCount() ? much[p] : 1.0f;
    places.push_back(share == 0.0f ? at : at + (to(at) - at) * share);
  }
  return PhGeometryModify::moved(geometry, std::move(places));
}

Geometry number(const Geometry &geometry, const std::string &column,
                int *count) {
  std::vector<uint32_t> group(geometry->pointCount());
  std::iota(group.begin(), group.end(), 0u);
  const auto top = [&](uint32_t p) {
    while (group[p] != p)
      p = group[p] = group[group[p]];
    return p;
  };
  for (size_t face = 0; face < geometry->faceCount(); ++face) {
    const auto ring = geometry->cornersOf(face);
    for (size_t i = 1; i < ring.size(); ++i) {
      const uint32_t a = top(ring[0]), b = top(ring[i]);
      group[std::max(a, b)] = std::min(a, b);
    }
  }
  std::vector<int32_t> points(group.size()), of(group.size(), -1);
  int32_t next = 0;
  for (uint32_t p = 0; p < group.size(); ++p) {
    int32_t &its = of[top(p)];
    if (its < 0)
      its = next++;
    points[p] = its;
  }
  if (count)
    *count = next;
  std::vector<int32_t> faces;
  for (size_t face = 0; face < geometry->faceCount(); ++face) {
    const auto ring = geometry->cornersOf(face);
    faces.push_back(ring.empty() ? 0 : points[ring[0]]);
  }
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->setColumn(Part::Points, column, std::move(points));
  made->setColumn(Part::Faces, column, std::move(faces));
  return made;
}

// ── Values ───────────────────────────────────────────────────────────────────

namespace {

// Of each lot of faces, with the points they are on, and of points that no face
// is on: what comes after the last lot of faces is of points alone.
struct Lot {
  std::vector<uint32_t> faces, points;
};

std::vector<Geometry> taken(const PhGeometry &geometry,
                            std::vector<Lot> &lots) {
  std::vector<Geometry> all;
  std::vector<uint32_t> to(geometry.pointCount()),
      in(geometry.pointCount(), kNone);
  for (uint32_t lot = 0; lot < lots.size(); ++lot) {
    auto &[faces, points] = lots[lot];
    for (const uint32_t point : points)
      in[point] = lot;
    for (const uint32_t face : faces)
      for (const uint32_t point : geometry.cornersOf(face))
        if (std::exchange(in[point], lot) != lot)
          points.push_back(point);
    std::ranges::sort(points);
    std::vector<PhVector3f> positions;
    for (const uint32_t point : points) {
      to[point] = static_cast<uint32_t>(positions.size());
      positions.push_back(geometry.positions()[point]);
    }
    std::vector<uint32_t> corners, starts{0}, from;
    std::vector<FaceKind> kinds;
    for (const uint32_t face : faces) {
      for (uint32_t c = geometry.starts()[face];
           c < geometry.starts()[face + 1]; ++c) {
        from.push_back(c);
        corners.push_back(to[geometry.corners()[c]]);
      }
      starts.push_back(static_cast<uint32_t>(corners.size()));
      kinds.push_back(geometry.faceKind(face));
    }
    auto made = std::make_shared<PhGeometry>();
    made->setPositions(std::move(positions));
    made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
    pickColumns(*made, geometry, Part::Points, points);
    pickColumns(*made, geometry, Part::Corners, from);
    pickColumns(*made, geometry, Part::Faces, faces);
    all.push_back(std::move(made));
  }
  return all;
}

} // namespace

std::vector<Geometry> split(const Geometry &given, const std::string &column) {
  Geometry geometry = PhGeometryModify::written(given);
  const PhGeometryColumn *ofFaces = geometry->column(Part::Faces, column),
                         *ofPoints = geometry->column(Part::Points, column);
  if (!ofFaces && !ofPoints) {
    geometry = number(geometry, "piece");
    ofFaces = geometry->column(Part::Faces, "piece");
    ofPoints = geometry->column(Part::Points, "piece");
  }
  // Text by itself, and numbers in their order.
  using Key = std::pair<std::array<float, 4>, std::string>;
  std::map<Key, Lot> lots;
  const auto lotOf = [&](const PhGeometryColumn &from,
                         uint32_t index) -> Lot & {
    Key key;
    float numbers[4] = {};
    from.read(index, numbers);
    // What is no number is in no order.
    std::ranges::transform(numbers, key.first.begin(), [](float each) {
      return std::isfinite(each) ? each : 0.0f;
    });
    if (from.width() == 0)
      key.second = textAt(from, index);
    return lots[std::move(key)];
  };
  std::vector<char> used(geometry->pointCount(), 0);
  for (uint32_t face = 0; face < geometry->faceCount(); ++face) {
    const auto ring = geometry->cornersOf(face);
    for (const uint32_t point : ring)
      used[point] = 1;
    if (ofFaces || !ring.empty())
      lotOf(ofFaces ? *ofFaces : *ofPoints, ofFaces ? face : ring[0])
          .faces.push_back(face);
  }
  if (ofPoints)
    for (uint32_t point = 0; point < used.size(); ++point)
      if (!used[point])
        lotOf(*ofPoints, point).points.push_back(point);
  std::vector<Lot> all;
  for (auto &[key, lot] : lots)
    all.push_back(std::move(lot));
  return taken(*geometry, all);
}

std::vector<Geometry> each(const Geometry &given, PhGeometryPart part) {
  const Geometry geometry = PhGeometryModify::written(given);
  std::vector<Lot> lots(geometry->count(part));
  for (uint32_t i = 0; i < lots.size(); ++i)
    (part == Part::Points ? lots[i].points : lots[i].faces).push_back(i);
  return taken(*geometry, lots);
}

Geometry stick(const Geometry &geometry, const Geometry &onto,
               const Sticking &how) {
  const PhGeometryNear near(PhGeometryModify::written(onto));
  const Geometry &surface = near.geometry();
  if (surface->pointCount() == 0 || geometry->pointCount() == 0)
    return geometry;
  const std::vector<PhVector3f> normals =
      PhGeometryModify::pointNormals(*surface);
  std::vector<PhVector3f> positions(geometry->positions().begin(),
                                    geometry->positions().end());
  std::vector<PhVector3f> ways = PhGeometryModify::pointNormals(*geometry);
  for (size_t p = 0; p < positions.size(); ++p) {
    const float much = how.much.size() == positions.size() ? how.much[p] : 1.0f;
    if (!(much > 0.0f))
      continue;
    const auto place = near.nearest(positions[p], how.within);
    if (!place)
      continue;
    Vector3f normal = Vector3f::Zero();
    for (int k = 0; k < 3; ++k)
      normal += place->shares[k] * normals[place->points[k]].toEigen();
    normal = normalized(normal, Vector3f::UnitY());
    const Vector3f at = place->at.toEigen() + normal * how.above;
    positions[p] = PhVector3f(Vector3f(positions[p].toEigen() +
                                       (at - positions[p].toEigen()) * much));
    if (much >= 0.5f)
      ways[p] = PhVector3f(normal);
  }
  const Geometry moved =
      PhGeometryModify::moved(geometry, std::move(positions));
  if (!how.turn)
    return moved;
  auto made = std::make_shared<PhGeometry>(*moved);
  made->setColumn(Part::Points, "normal", std::move(ways));
  return made;
}

Geometry measure(const Geometry &geometry, const Geometry &to,
                 const std::string &column, float most) {
  const PhGeometryNear near(PhGeometryModify::written(to));
  std::vector<float> distances;
  distances.reserve(geometry->pointCount());
  for (const PhVector3f &at : geometry->positions()) {
    const auto place = near.nearest(at, most);
    distances.push_back(place ? std::min(place->distance, most) : most);
  }
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->setColumn(Part::Points, column, std::move(distances));
  return made;
}

Geometry copyValues(const Geometry &to, const Geometry &given,
                    const Copying &how, std::vector<std::string> *missing) {
  const Geometry from = PhGeometryModify::written(given);
  if (missing)
    missing->clear();
  if (from->pointCount() == 0 || to->count(how.part) == 0)
    return to;
  constexpr std::array nearestFirst = {Part::Corners, Part::Points,
                                       Part::Faces};
  std::vector<std::string> names = how.names;
  if (names.empty())
    for (const Part part : nearestFirst)
      for (const PhGeometryColumn &column : from->columns(part))
        if (column.name != "normal" &&
            std::ranges::find(names, column.name) == names.end())
          names.push_back(column.name);

  // Where each of the part is.
  std::vector<PhVector3f> at;
  switch (how.part) {
  case Part::Points:
    at.assign(to->positions().begin(), to->positions().end());
    break;
  case Part::Corners:
    for (const uint32_t point : to->corners())
      at.push_back(to->positions()[point]);
    break;
  case Part::Faces:
    at = PhGeometryModify::facingOf(*to).middles;
    break;
  case Part::Copies:
    for (const PhGeometry::Copy &copy : to->copies())
      at.push_back({copy.place(0, 3), copy.place(1, 3), copy.place(2, 3)});
    break;
  }
  const PhGeometryNear near(from);
  std::vector<std::optional<PhGeometryNear::Place>> places;
  places.reserve(at.size());
  for (const PhVector3f &place : at)
    places.push_back(near.nearest(place, how.within));

  auto result = std::make_shared<PhGeometry>(*to);
  for (const std::string &name : names) {
    const PhGeometryColumn *like = nullptr;
    for (const Part part : nearestFirst)
      if (!like)
        like = from->column(part, name);
    if (!like && name != "position") {
      if (missing)
        missing->push_back(name);
      continue;
    }
    if (name == "position") {
      if (how.part != Part::Points)
        continue;
      // Onto it.
      std::vector<PhVector3f> onto = at;
      for (size_t i = 0; i < onto.size(); ++i)
        if (places[i])
          onto[i] = places[i]->at;
      result = std::make_shared<PhGeometry>(
          *PhGeometryModify::moved(result, std::move(onto)));
      continue;
    }
    const PhGeometryColumn *before = to->column(how.part, name);
    result->setColumn(
        how.part, name,
        made(
            *like->values, at.size(),
            [&](size_t i, float (&numbers)[4]) {
              if (places[i]) {
                PhGeometryNear::read(*from, name, *places[i], numbers);
                if (name == "color" && like->width() < 4)
                  numbers[3] = 1.0f;
              } else if (before) {
                before->read(i, numbers);
              } else {
                fallbackOf(name, numbers);
              }
            },
            [&](size_t i) -> std::string {
              if (!places[i])
                return before ? textAt(*before, i) : std::string();
              const auto &place = *places[i];
              const size_t k =
                  static_cast<size_t>(std::ranges::max_element(place.shares) -
                                      place.shares.begin());
              for (const Part part : nearestFirst)
                if (from->column(part, name) == like)
                  return textAt(*like, part == Part::Corners  ? place.corners[k]
                                       : part == Part::Points ? place.points[k]
                                                              : place.face);
              return {};
            }));
  }
  return result;
}

// ── By way of a mesh ─────────────────────────────────────────────────────────

Geometry throughMesh(const Geometry &given, const Change &change,
                     std::span<const float> much) {
  const Geometry geometry = PhGeometryModify::written(given);
  if (!hasPolygons(*geometry))
    return given;
  std::vector<uint32_t> points;
  const Mesh mesh = PhGeometryModify::toMesh(geometry, nullptr, &points);
  std::vector<float> shares;
  if (much.size() == geometry->pointCount())
    for (const uint32_t point : points)
      shares.push_back(much[point]);
  const Mesh changed = change(mesh, shares);
  if (changed == mesh)
    return given;
  auto made =
      std::make_shared<PhGeometry>(*PhGeometryModify::fromMesh(*changed, true));
  carry(*made, geometry);
  if (const Geometry rest = restOf(geometry))
    return PhGeometryModify::merge(std::array<Geometry, 2>{made, rest});
  return made;
}

Geometry fracture(const Geometry &given, const Break &how, Broken *broken) {
  if (broken)
    *broken = {};
  const Geometry geometry = PhGeometryModify::written(given);
  if (!hasPolygons(*geometry) || how.cells.isNothing())
    return given;
  PhMeshRebuild::Break breaking{.gap = how.gap,
                                .slot = kInside,
                                .threads = how.threads,
                                .rough = how.rough};
  const std::vector<Mesh> pieces = PhMeshRebuild::fracture(
      PhGeometryModify::toMesh(geometry), how.cells, breaking);
  if (broken)
    *broken = {.pieces = static_cast<int>(pieces.size()),
               .left = breaking.left};
  std::vector<Geometry> all;
  const PhAABB whole = boundsOf(*geometry);
  for (size_t i = 0; i < pieces.size(); ++i) {
    auto piece = std::make_shared<PhGeometry>(
        *PhGeometryModify::fromMesh(*pieces[i], true));
    piece->setColumn(
        Part::Faces, "piece",
        std::vector<int32_t>(piece->faceCount(), static_cast<int32_t>(i)));
    all.push_back(std::move(piece));
  }
  auto made = std::make_shared<PhGeometry>(*PhGeometryModify::merge(all));
  const auto numbers = made->column(Part::Faces, "piece");
  const auto pieceOf = numbers ? numbers->values : nullptr;
  markInside(*made, how.slot);
  carry(*made, geometry);
  if (pieceOf) // of this breaking, not of one before it
    made->setColumn(Part::Faces, PhGeometryColumn{"piece", pieceOf});
  if (how.apart != 0.0f) {
    // After what is nearest was looked for.
    std::vector<PhVector3f> places(made->positions().begin(),
                                   made->positions().end());
    size_t first = 0;
    for (const Geometry &piece : all) {
      const PhAABB box = boundsOf(*piece);
      const PhVector3f by =
          ((box.min + box.max) - (whole.min + whole.max)) * (0.5f * how.apart);
      for (size_t p = first; p < first + piece->pointCount(); ++p)
        places[p] += by;
      first += piece->pointCount();
    }
    made->setPositions(std::move(places));
  }
  if (const Geometry rest = restOf(geometry))
    return PhGeometryModify::merge(std::array<Geometry, 2>{made, rest});
  return made;
}

Geometry cut(const Geometry &given, const Slab &slab, int *left) {
  if (left)
    *left = 0;
  const Vector3f way = normalized(slab.way.toEigen(), Vector3f::Zero());
  if (way.isZero() || (slab.from <= 0.0f && slab.to >= 1.0f))
    return given;
  const Geometry geometry = PhGeometryModify::written(given);
  float low = PhMeshRebuild::kNowhere, high = -low;
  for (const PhVector3f &position : geometry->positions()) {
    const float at = position.toEigen().dot(way);
    low = std::min(low, at);
    high = std::max(high, at);
  }
  PhMeshRebuild::Slab between{.way = PhVector3f(way)};
  // At an end there is nothing to cut off.
  if (slab.from > 0.0f)
    between.from = std::lerp(low, high, slab.from);
  if (slab.to < 1.0f)
    between.to = std::lerp(low, high, slab.to);
  auto made = std::make_shared<PhGeometry>(
      *throughMesh(geometry, [&](const Mesh &mesh, std::span<const float>) {
        return PhMeshRebuild::cut(mesh, between, slab.close, kInside, left);
      }));
  if (made->faceCount() > 0)
    markInside(*made, slab.slot);
  return made;
}

Geometry mirror(const Geometry &geometry, int axis, float at, bool cut,
                bool below) {
  axis = std::clamp(axis, 0, 2);
  if (cut)
    return throughMesh(geometry, [&](const Mesh &mesh, std::span<const float>) {
      return PhMeshRebuild::mirror(mesh, axis, at, cut, below);
    });
  if (geometry->isEmpty())
    return geometry;
  PhMatrix4f over = PhMatrix4f::Identity();
  over(axis, axis) = -1.0f;
  over(axis, 3) = 2.0f * at;
  return PhGeometryModify::merge(std::array<Geometry, 2>{
      geometry, PhGeometryModify::transform(geometry, over)});
}

// ── Pictures ─────────────────────────────────────────────────────────────────

Geometry layOut(const Geometry &given, Layout layout, int axis, bool fit,
                const PhVector2f &repeat) {
  const Geometry geometry = PhGeometryModify::written(given);
  if (!hasPolygons(*geometry))
    return given;
  const PhAABB bounds = boundsOf(*geometry);
  const PhMeshRebuild::Laying how{
      .layout = static_cast<PhMeshRebuild::Layout>(layout),
      .axis = axis,
      .fit = fit,
      .repeat = repeat,
      .low = bounds.min,
      .high = bounds.max};
  std::vector<PhVector2f> uvs(geometry->cornerCount(), PhVector2f(0.0f, 0.0f));
  std::vector<PhVector3f> at;
  for (uint32_t face = 0; face < geometry->faceCount(); ++face) {
    if (geometry->faceKind(face) != FaceKind::Polygon)
      continue;
    at.clear();
    for (const uint32_t point : geometry->cornersOf(face))
      at.push_back(geometry->positions()[point]);
    PhMeshRebuild::layFace(
        how, at, PhVector3f(facingSum(*geometry, face)),
        std::span(uvs).subspan(geometry->starts()[face], at.size()));
  }
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->setColumn(Part::Corners, "uv", std::move(uvs));
  return made;
}

} // namespace PhGeometryRebuild
