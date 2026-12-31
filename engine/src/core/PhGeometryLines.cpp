#include "core/PhGeometryLines.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryParts.hpp"
#include "core/PhGeometryRebuild.hpp"
#include "math/PhSplinePath3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <queue>
#include <sstream>
#include <string>
#include <utility>

using namespace PhGeometryParts;
using Geometry = PhGeometry::Ref;

namespace {

constexpr size_t kMostPoints = 2'000'000;
// A sharp corner reaches no further out than this many times its width.
constexpr float kMostMitre = 4.0f;

struct Line {
  std::vector<uint32_t> points;
  bool isClosed = false;
  uint32_t face = 0;

  size_t segments() const {
    return points.size() < 2 ? 0 : points.size() - (isClosed ? 0 : 1);
  }
  uint32_t end(size_t segment) const {
    return points[(segment + 1) % points.size()];
  }
};

std::vector<Line> linesOf(const PhGeometry &geometry) {
  std::vector<Line> lines;
  for (uint32_t face = 0; face < geometry.faceCount(); ++face) {
    const FaceKind kind = geometry.faceKind(face);
    if (kind == FaceKind::Polygon)
      continue;
    Line line{.isClosed = kind == FaceKind::Loop, .face = face};
    for (const uint32_t point : geometry.cornersOf(face))
      // Two in one place have no way between them.
      if (line.points.empty() || (geometry.positions()[point] -
                                  geometry.positions()[line.points.back()])
                                         .length() > 1e-7f)
        line.points.push_back(point);
    if (line.isClosed && line.points.size() > 1 &&
        (geometry.positions()[line.points.front()] -
         geometry.positions()[line.points.back()])
                .length() <= 1e-7f)
      line.points.pop_back();
    if (line.points.size() < 3)
      line.isClosed = false;
    if (line.points.size() > 1)
      lines.push_back(std::move(line));
  }
  return lines;
}

// How far along each point is; for a closed line, and all of it.
std::vector<float> distancesOf(const PhGeometry &geometry, const Line &line) {
  std::vector<float> distances{0.0f};
  for (size_t i = 0; i < line.segments(); ++i)
    distances.push_back(distances.back() +
                        (geometry.positions()[line.end(i)] -
                         geometry.positions()[line.points[i]])
                            .length());
  return distances;
}

// New points, each somewhere on the old ones, and what goes through them.
struct Made {
  Mix points;
  std::vector<float> along;
  std::vector<uint32_t> corners, starts{0}, from; // from: which face
  std::vector<FaceKind> kinds;

  uint32_t add(uint32_t a, uint32_t b, float share, float place) {
    if (share <= 0.0f || a == b)
      points.same(a);
    else if (share >= 1.0f)
      points.same(b);
    else {
      points.add(a, 1.0f - share);
      points.add(b, share);
      points.end();
    }
    along.push_back(place);
    return static_cast<uint32_t>(along.size() - 1);
  }
  void face(std::span<const uint32_t> of, FaceKind kind, uint32_t like) {
    corners.insert(corners.end(), of.begin(), of.end());
    starts.push_back(static_cast<uint32_t>(corners.size()));
    kinds.push_back(kind);
    from.push_back(like);
  }
  std::shared_ptr<PhGeometry> build(const PhGeometry &geometry) {
    auto made = std::make_shared<PhGeometry>();
    made->setPositions(mixed(geometry.positions(), points));
    made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
    mixColumns(*made, geometry, Part::Points, points);
    pickColumns(*made, geometry, Part::Faces, from);
    made->setColumn(Part::Points, "along", std::move(along));
    return made;
  }
};

// `made` of the lines, and with it what was no line.
Geometry withFaces(Geometry made, const Geometry &geometry) {
  std::vector<char> isMeant(geometry->faceCount(), 0);
  bool any = false;
  for (size_t face = 0; face < isMeant.size(); ++face) {
    isMeant[face] = geometry->faceKind(face) == FaceKind::Polygon;
    any = any || isMeant[face];
  }
  if (!any)
    return made;
  return PhGeometryModify::merge(std::array<Geometry, 2>{
      PhGeometryModify::keep(geometry, Part::Faces, isMeant), std::move(made)});
}

} // namespace

namespace PhGeometryLines {

// ── A curve ──────────────────────────────────────────────────────────────────

Geometry curve(const PhSplineShape3d &shape, float step) {
  const PhSplinePath3d path(shape);
  if (!path.isValid())
    return std::make_shared<PhGeometry>();
  const float length = path.length();
  // From corner to corner, each stretch evenly by itself.
  std::vector<float> breaks{0.0f};
  for (const float corner : path.corners())
    if (corner > 0.0f && corner < length)
      breaks.push_back(corner);
  breaks.push_back(length);
  step = std::max({step, length / float(kMostPoints), 1e-5f});
  std::vector<float> places;
  for (size_t i = 0; i + 1 < breaks.size(); ++i) {
    const float a = breaks[i], b = breaks[i + 1];
    const int parts = std::max(static_cast<int>(std::ceil((b - a) / step)), 1);
    for (int k = 0; k < parts; ++k)
      places.push_back(std::lerp(a, b, float(k) / float(parts)));
  }
  if (!path.isClosed())
    places.push_back(length);

  std::vector<PhVector3f> positions, ups;
  std::vector<float> sizes, along;
  bool isEven = true;
  for (const float at : places) {
    const PhSplinePlace3d place = path.at(at);
    positions.push_back(place.position);
    ups.push_back(place.up);
    sizes.push_back(place.size);
    along.push_back(at / length);
    isEven = isEven && std::abs(place.size - 1.0f) < 1e-6f;
  }
  std::vector<uint32_t> corners(positions.size());
  std::iota(corners.begin(), corners.end(), 0u);
  auto made = std::make_shared<PhGeometry>();
  const auto count = static_cast<uint32_t>(corners.size());
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), {0, count},
                 {path.isClosed() ? FaceKind::Loop : FaceKind::Line});
  made->setColumn(Part::Points, "normal", std::move(ups));
  if (!isEven)
    made->setColumn(Part::Points, "size", std::move(sizes));
  made->setColumn(Part::Points, "along", std::move(along));
  return made;
}

// ── Other points on them ─────────────────────────────────────────────────────

Geometry resample(const Geometry &geometry, const Resample &how) {
  const std::vector<Line> lines = linesOf(*geometry);
  if (lines.empty())
    return geometry;
  Made made;
  std::vector<std::pair<uint32_t, PhVector3f>> bent;
  for (const Line &line : lines) {
    const std::vector<float> distances = distancesOf(*geometry, line);
    // Bent, it is longer than from point to point; the shares of each way
    // between two are its own.
    std::optional<PhSplinePath3d> path;
    std::vector<float> at = distances;
    if (how.round) {
      PhSplineShape3d shape{.closed = line.isClosed};
      for (const uint32_t point : line.points)
        shape.points.push_back({.position = geometry->positions()[point]});
      path.emplace(std::move(shape));
      if (!path->isValid())
        path.reset();
    }
    const float length = path ? path->length() : distances.back();
    if (path)
      for (float &each : at)
        each *= length / distances.back();
    const auto most = float(kMostPoints / lines.size() + 2);
    const float wanted =
        how.count > 0 ? float(how.count)
                      : std::round(length / std::max(how.spacing, 1e-6f)) +
                            (line.isClosed ? 0.0f : 1.0f);
    const auto count = static_cast<size_t>(
        std::clamp(wanted, line.isClosed ? 3.0f : 2.0f, most));
    std::vector<uint32_t> through;
    size_t segment = 0;
    for (size_t i = 0; i < count; ++i) {
      const float share = float(i) / float(line.isClosed ? count : count - 1);
      const float place = share * length;
      while (segment + 1 < line.segments() && at[segment + 1] < place)
        ++segment;
      const float way = at[segment + 1] - at[segment];
      through.push_back(made.add(
          line.points[segment], line.end(segment),
          way > 0.0f ? std::clamp((place - at[segment]) / way, 0.0f, 1.0f)
                     : 0.0f,
          share));
      if (path)
        bent.emplace_back(through.back(), path->at(place).position);
    }
    made.face(through, line.isClosed ? FaceKind::Loop : FaceKind::Line,
              line.face);
  }
  auto result = made.build(*geometry);
  if (!bent.empty()) {
    std::vector<PhVector3f> positions(result->positions().begin(),
                                      result->positions().end());
    for (const auto &[point, at] : bent)
      positions[point] = at;
    result->setPositions(std::move(positions));
  }
  return withFaces(std::move(result), geometry);
}

Geometry carve(const Geometry &geometry, float from, float to) {
  if (from > to)
    std::swap(from, to);
  from = std::clamp(from, 0.0f, 1.0f);
  to = std::clamp(to, 0.0f, 1.0f);
  const std::vector<Line> lines = linesOf(*geometry);
  if (lines.empty() || (from <= 0.0f && to >= 1.0f))
    return geometry;
  Made made;
  if (to > from)
    for (const Line &line : lines) {
      const std::vector<float> at = distancesOf(*geometry, line);
      const float length = at.back(), begin = from * length, end = to * length;
      std::vector<uint32_t> through;
      const auto put = [&](size_t segment, float place) {
        const float way = at[segment + 1] - at[segment];
        const float share = way > 0.0f ? (place - at[segment]) / way : 0.0f;
        through.push_back(made.add(line.points[segment], line.end(segment),
                                   share, place / length));
      };
      for (size_t i = 0; i < line.segments(); ++i) {
        if (at[i + 1] <= begin || at[i] >= end)
          continue;
        if (through.empty())
          put(i, std::max(begin, at[i]));
        put(i, std::min(end, at[i + 1]));
      }
      if (through.size() > 1)
        made.face(through, FaceKind::Line, line.face);
    }
  return withFaces(made.build(*geometry), geometry);
}

// ── Surfaces of them ─────────────────────────────────────────────────────────

namespace {

// An outline across a line: x to the right of it, y up, z on along it.
struct Outline {
  std::vector<Vector3f> at;
  bool isClosed = true;
  bool isFace = false; // there is something within it
};

std::vector<Outline> outlinesOf(const Geometry &given, const Sweep &how) {
  std::vector<Outline> outlines;
  const Geometry profile = given ? PhGeometryModify::written(given) : nullptr;
  if (!profile || profile->isEmpty()) {
    Outline round{.isFace = true};
    const int sides = std::clamp(how.sides, 3, 512);
    for (int i = 0; i < sides; ++i) {
      const float turn =
          2.0f * std::numbers::pi_v<float> * float(i) / float(sides);
      round.at.emplace_back(how.radius * std::cos(turn),
                            how.radius * std::sin(turn), 0.0f);
    }
    outlines.push_back(std::move(round));
    return outlines;
  }
  const auto add = [&](std::span<const uint32_t> points, bool closed,
                       bool face) {
    Outline outline{.isClosed = closed, .isFace = face};
    // What it faces, up, is the way the line goes.
    for (const uint32_t point : points) {
      const PhVector3f &at = profile->positions()[point];
      outline.at.emplace_back(at.x(), -at.z(), at.y());
    }
    if (outline.at.size() > 1)
      outlines.push_back(std::move(outline));
  };
  for (const Line &line : linesOf(*profile))
    add(line.points, line.isClosed, false);
  for (uint32_t face = 0; face < profile->faceCount(); ++face)
    if (profile->faceKind(face) == FaceKind::Polygon &&
        profile->cornersOf(face).size() > 2)
      add(profile->cornersOf(face), true, true);
  return outlines;
}

// Whether its points go round so that it faces on along the line.
bool facesOn(const Outline &outline) {
  float sum = 0.0f;
  for (size_t i = 0; i < outline.at.size(); ++i) {
    const Vector3f &a = outline.at[i],
                   &b = outline.at[(i + 1) % outline.at.size()];
    sum += a.x() * b.y() - a.y() * b.x();
  }
  return sum >= 0.0f;
}

struct Frame {
  Vector3f right, up, front;
};

Frame frameOf(const Vector3f &front, const Vector3f &like) {
  Vector3f up = like - front * like.dot(front);
  if (up.norm() < 1e-4f) {
    const Vector3f other =
        std::abs(front.y()) < 0.9f ? Vector3f::UnitY() : Vector3f::UnitZ();
    up = other - front * other.dot(front);
  }
  up.normalize();
  return {up.cross(front), up, front};
}

} // namespace

Geometry sweep(const Geometry &given, const Geometry &profile,
               const Sweep &how) {
  const Geometry geometry = PhGeometryModify::written(given);
  const std::vector<Line> lines = linesOf(*geometry);
  const std::vector<Outline> outlines = outlinesOf(profile, how);
  const PhGeometryColumn *sizes = geometry->column(Part::Points, "size");
  const auto *ups = geometry->find<PhVector3f>(Part::Points, "normal");
  Made made;
  std::vector<PhVector3f> positions;
  std::vector<PhVector2f> uvs;
  for (const Line &line : lines) {
    const size_t count = line.points.size(), segments = line.segments();
    if (positions.size() > kMostPoints)
      break;
    const std::vector<float> distances = distancesOf(*geometry, line);
    const auto at = [&](size_t i) {
      return geometry->positions()[line.points[i % count]].toEigen();
    };
    std::vector<Frame> frames; // of each segment
    for (size_t i = 0; i < segments; ++i) {
      const Vector3f front = (at(i + 1) - at(i)).normalized();
      if (ups)
        frames.push_back(frameOf(front, (*ups)[line.points[i]].toEigen()));
      else if (i == 0)
        frames.push_back(frameOf(front, Vector3f::UnitY()));
      else
        // Turned only as the line does.
        frames.push_back(frameOf(front, Eigen::Quaternionf::FromTwoVectors(
                                            frames.back().front, front) *
                                            frames.back().up));
    }
    // Round once, a line does not come back as it left: it is wrung by the
    // difference, evenly.
    float wring = how.turns * kRadians;
    if (line.isClosed && !ups) {
      const Vector3f back = Eigen::Quaternionf::FromTwoVectors(
                                frames.back().front, frames.front().front) *
                            frames.back().up;
      wring += std::atan2(back.cross(frames[0].up).dot(frames[0].front),
                          back.dot(frames[0].up));
    }
    for (const Outline &outline : outlines) {
      const size_t across = outline.at.size();
      const size_t sides = across - (outline.isClosed ? 0 : 1);
      std::vector<float> round{0.0f};
      for (size_t j = 0; j < sides; ++j)
        round.push_back(round.back() +
                        (outline.at[(j + 1) % across] - outline.at[j]).norm());
      const float around = std::max(round.back(), 1e-9f);
      const auto first = static_cast<uint32_t>(positions.size());
      for (size_t i = 0; i < count; ++i) {
        const Frame &in = frames[i > 0           ? i - 1
                                 : line.isClosed ? segments - 1
                                                 : 0];
        const Frame &on = frames[std::min(i, segments - 1)];
        // Along the plane half way between how it comes and how it goes on.
        const Vector3f sum = in.front + on.front;
        const Vector3f cut =
            sum.norm() > 1e-3f ? Vector3f(sum.normalized()) : on.front;
        const float straight = std::max(cut.dot(on.front), 1e-3f);
        float size[4] = {1.0f};
        if (sizes)
          sizes->read(line.points[i], size);
        const float turn = wring * distances[i] / distances.back();
        const float c = std::cos(turn), s = std::sin(turn);
        const Vector3f right = on.right * c + on.up * s,
                       up = on.up * c - on.right * s;
        for (const Vector3f &place : outline.at) {
          const Vector3f out = (right * place.x() + up * place.y()) * size[0];
          const float reach = out.norm() * kMostMitre;
          const float along =
              std::clamp(-out.dot(cut) / straight, -reach, reach) +
              place.z() * size[0];
          positions.emplace_back(Vector3f(at(i) + out + on.front * along));
          made.points.same(line.points[i]);
          made.along.push_back(distances[i] / distances.back());
        }
      }
      const bool isOn = facesOn(outline);
      const auto point = [&](size_t i, size_t j) {
        return first + static_cast<uint32_t>((i % count) * across + j % across);
      };
      const auto uv = [&](size_t i, size_t j) {
        uvs.emplace_back(round[j] / around, distances[i]);
      };
      for (size_t i = 0; i < segments; ++i)
        for (size_t j = 0; j < sides; ++j) {
          if (isOn || !outline.isClosed) {
            made.face(std::array{point(i, j), point(i, j + 1),
                                 point(i + 1, j + 1), point(i + 1, j)},
                      FaceKind::Polygon, line.face);
            uv(i, j), uv(i, j + 1), uv(i + 1, j + 1), uv(i + 1, j);
          } else {
            made.face(std::array{point(i, j), point(i + 1, j),
                                 point(i + 1, j + 1), point(i, j + 1)},
                      FaceKind::Polygon, line.face);
            uv(i, j), uv(i + 1, j), uv(i + 1, j + 1), uv(i, j + 1);
          }
        }
      if (!how.caps || line.isClosed || !outline.isFace)
        continue;
      for (const bool atEnd : {false, true}) {
        std::vector<uint32_t> ring;
        for (size_t j = 0; j < across; ++j)
          ring.push_back(point(atEnd ? count - 1 : 0, j));
        // One faces on, the other back.
        const bool turns = isOn != atEnd;
        if (turns)
          std::ranges::reverse(ring);
        made.face(ring, FaceKind::Polygon, line.face);
        for (size_t j = 0; j < across; ++j) {
          const Vector3f &place = outline.at[turns ? across - 1 - j : j];
          uvs.emplace_back(
              place.x() / around * std::numbers::pi_v<float> + 0.5f,
              0.5f - place.y() / around * std::numbers::pi_v<float>);
        }
      }
    }
  }
  if (positions.empty())
    return std::make_shared<PhGeometry>();
  auto result = made.build(*geometry);
  result->setPositions(std::move(positions));
  // What says how large it is and which way it goes is used up.
  for (const char *name : {"size", "normal", "rotation", "uv"})
    result->removeColumn(Part::Points, name);
  result->setColumn(Part::Corners, "uv", std::move(uvs));
  return PhGeometryRebuild::shade(result, how.crease,
                                  PhGeometryRebuild::Facing::Keep);
}

Geometry spin(const Geometry &given, const Spin &how) {
  const Geometry geometry = PhGeometryModify::written(given);
  const std::vector<Line> lines = linesOf(*geometry);
  const int axis = std::clamp(how.axis, 0, 2),
            steps = std::clamp(how.steps, 1, 4096);
  const float angle = how.angle * kRadians;
  if (lines.empty() || (angle == 0.0f && how.rise == 0.0f))
    return std::make_shared<PhGeometry>();
  const bool isRound = std::abs(std::abs(how.angle) - 360.0f) < 1e-3f &&
                       how.rise == 0.0f && steps > 2;
  const auto rows = static_cast<size_t>(isRound ? steps : steps + 1);
  const Vector3f along = Vector3f::Unit(axis);
  const auto radialOf = [&](const Vector3f &at) {
    return Vector3f(at - along * at[axis]);
  };
  Made made;
  std::vector<PhVector3f> positions;
  std::vector<PhVector2f> uvs;
  double out = 0.0;
  for (const Line &line : lines) {
    if (positions.size() > kMostPoints)
      break;
    const std::vector<float> distances = distancesOf(*geometry, line);
    const size_t count = line.points.size();
    // On the axis there is one point for all of the turn.
    std::vector<uint32_t> points(count * rows);
    for (size_t i = 0; i < count; ++i) {
      const Vector3f at = geometry->positions()[line.points[i]].toEigen();
      const bool isOnIt = how.rise == 0.0f && radialOf(at).norm() < 1e-6f;
      for (size_t k = 0; k < rows; ++k) {
        if (isOnIt && k > 0) {
          points[k * count + i] = points[i];
          continue;
        }
        const float share = float(k) / float(steps);
        points[k * count + i] = static_cast<uint32_t>(positions.size());
        positions.emplace_back(
            Vector3f(Eigen::AngleAxisf(angle * share, along) * at +
                     along * (how.rise * share)));
        made.points.same(line.points[i]);
        made.along.push_back(distances[i] / distances.back());
      }
    }
    for (size_t k = 0; k < static_cast<size_t>(steps); ++k)
      for (size_t i = 0; i < line.segments(); ++i) {
        const size_t j = (i + 1) % count, next = (k + 1) % rows;
        const std::array all{points[k * count + i], points[k * count + j],
                             points[next * count + j],
                             points[next * count + i]};
        const std::array places{
            PhVector2f(float(k) / float(steps), distances[i]),
            PhVector2f(float(k) / float(steps), distances[i + 1]),
            PhVector2f(float(k + 1) / float(steps), distances[i + 1]),
            PhVector2f(float(k + 1) / float(steps), distances[i])};
        std::vector<uint32_t> ring;
        for (size_t c = 0; c < 4; ++c)
          if (ring.empty() ||
              (all[c] != ring.back() && (c < 3 || all[c] != ring.front()))) {
            ring.push_back(all[c]);
            uvs.push_back(places[c]);
          }
        if (ring.size() < 3) {
          uvs.resize(uvs.size() - ring.size());
          continue;
        }
        const Vector3f a = positions[ring[0]].toEigen(),
                       b = positions[ring[1]].toEigen(),
                       c = positions[ring[2]].toEigen();
        out += double((b - a).cross(c - a).dot(radialOf((a + b + c) / 3.0f)));
        made.face(ring, FaceKind::Polygon, line.face);
      }
  }
  if (positions.empty())
    return std::make_shared<PhGeometry>();
  auto result = made.build(*geometry);
  result->setPositions(std::move(positions));
  for (const char *name : {"normal", "uv"})
    result->removeColumn(Part::Points, name);
  result->setColumn(Part::Corners, "uv", std::move(uvs));
  if (out < 0.0)
    turnFaces(*result, std::vector<char>(result->faceCount(), 1), false);
  return PhGeometryRebuild::shade(result, how.crease,
                                  PhGeometryRebuild::Facing::Keep);
}

Geometry fill(const Geometry &given) {
  const Geometry geometry = PhGeometryModify::written(given);
  if (!geometry->hasLines())
    return given;
  std::vector<FaceKind> kinds;
  for (uint32_t face = 0; face < geometry->faceCount(); ++face)
    kinds.push_back(geometry->cornersOf(face).size() > 2
                        ? FaceKind::Polygon
                        : geometry->faceKind(face));
  auto made = std::make_shared<PhGeometry>(*geometry);
  made->setFaces({geometry->corners().begin(), geometry->corners().end()},
                 {geometry->starts().begin(), geometry->starts().end()},
                 std::move(kinds));
  pickColumns(*made, *geometry, Part::Corners, [&] {
    std::vector<uint32_t> all(geometry->cornerCount());
    std::iota(all.begin(), all.end(), 0u);
    return all;
  }());
  // The way up on a line is not the way its face faces.
  made->removeColumn(Part::Points, "normal");
  return made;
}

Geometry edges(const Geometry &given, EdgeKind kind, float over) {
  const Geometry geometry = PhGeometryModify::written(given);
  const Edges all(*geometry);
  const float least = std::cos(std::max(over, 0.05f) * kRadians);
  std::vector<std::vector<uint32_t>> at(geometry->pointCount()); // by point
  std::vector<char> isLeft(all.all.size(), 0);
  for (uint32_t i = 0; i < isLeft.size(); ++i) {
    const Edges::Edge &edge = all.all[i];
    bool isIt = edge.a != edge.b;
    if (kind == EdgeKind::Border)
      isIt = isIt && edge.faces == 1;
    else if (kind == EdgeKind::Sharp && edge.faces == 2)
      isIt = isIt &&
             normalized(facingSum(*geometry, edge.face[0]), Vector3f::Zero())
                     .dot(normalized(facingSum(*geometry, edge.face[1]),
                                     Vector3f::Zero())) < least;
    if (!isIt)
      continue;
    isLeft[i] = 1;
    at[edge.a].push_back(i);
    at[edge.b].push_back(i);
  }
  Made made;
  const auto follow = [&](uint32_t from, uint32_t edge) {
    std::vector<uint32_t> through{from};
    for (uint32_t point = from; edge != kNone;) {
      isLeft[edge] = 0;
      point = all.all[edge].a == point ? all.all[edge].b : all.all[edge].a;
      through.push_back(point);
      const uint32_t before = edge;
      edge = kNone;
      if (at[point].size() == 2)
        for (const uint32_t next : at[point])
          if (next != before && isLeft[next])
            edge = next;
    }
    const bool isLoop = through.size() > 3 && through.front() == through.back();
    if (isLoop)
      through.pop_back();
    std::vector<uint32_t> points;
    float length = 0.0f;
    std::vector<float> places;
    for (size_t i = 0; i < through.size(); ++i) {
      if (i > 0)
        length += (geometry->positions()[through[i]] -
                   geometry->positions()[through[i - 1]])
                      .length();
      places.push_back(length);
    }
    if (isLoop)
      length += (geometry->positions()[through.front()] -
                 geometry->positions()[through.back()])
                    .length();
    for (size_t i = 0; i < through.size(); ++i)
      points.push_back(made.add(through[i], through[i], 0.0f,
                                length > 0.0f ? places[i] / length : 0.0f));
    made.face(points, isLoop ? FaceKind::Loop : FaceKind::Line, 0);
  };
  // From where they end or branch, then what goes round.
  for (const bool isRound : {false, true})
    for (uint32_t point = 0; point < at.size(); ++point)
      if (isRound || (at[point].size() != 2 && !at[point].empty()))
        for (const uint32_t edge : at[point])
          if (isLeft[edge])
            follow(point, edge);
  if (made.along.empty())
    return std::make_shared<PhGeometry>();
  made.from.clear(); // an edge is of no one face
  auto result = made.build(*geometry);
  result->removeColumn(Part::Points, "uv");
  return result;
}

// ── The shortest way ─────────────────────────────────────────────────────────

Geometry paths(const Geometry &given, std::span<const char> from,
               std::span<const char> to, int *lost) {
  if (lost)
    *lost = 0;
  const PhGeometry &geometry = *given;
  const size_t count = geometry.pointCount();
  if (from.size() != count || to.size() != count)
    return std::make_shared<PhGeometry>();
  std::vector<std::vector<uint32_t>> next(count);
  for (uint32_t face = 0; face < geometry.faceCount(); ++face) {
    const auto ring = geometry.cornersOf(face);
    const size_t ways =
        ring.size() - (geometry.faceKind(face) == FaceKind::Line ? 1 : 0);
    for (size_t i = 0; i < ways && ring.size() > 1; ++i) {
      const uint32_t a = ring[i], b = ring[(i + 1) % ring.size()];
      next[a].push_back(b);
      next[b].push_back(a);
    }
  }
  // Back from where they go: one walk is enough for all of them.
  std::vector<double> far(count, std::numeric_limits<double>::infinity());
  std::vector<uint32_t> on(count, kNone);
  using Step = std::pair<double, uint32_t>;
  std::priority_queue<Step, std::vector<Step>, std::greater<>> open;
  for (uint32_t point = 0; point < count; ++point)
    if (to[point]) {
      far[point] = 0.0;
      open.emplace(0.0, point);
    }
  while (!open.empty()) {
    const auto [distance, point] = open.top();
    open.pop();
    if (distance > far[point])
      continue;
    for (const uint32_t other : next[point]) {
      const double way =
          distance +
          double((geometry.positions()[other] - geometry.positions()[point])
                     .length());
      if (way < far[other]) {
        far[other] = way;
        on[other] = point;
        open.emplace(way, other);
      }
    }
  }
  Made made;
  for (uint32_t point = 0; point < count; ++point) {
    if (!from[point] || to[point])
      continue;
    if (on[point] == kNone) {
      if (lost)
        ++*lost;
      continue;
    }
    std::vector<uint32_t> through;
    for (uint32_t at = point; at != kNone; at = on[at])
      through.push_back(made.add(
          at, at, 0.0f,
          far[point] > 0.0 ? float(1.0 - far[at] / far[point]) : 0.0f));
    made.face(through, FaceKind::Line, 0);
    if (made.along.size() > kMostPoints)
      break;
  }
  if (made.along.empty())
    return std::make_shared<PhGeometry>();
  made.from.clear();
  return made.build(geometry);
}

// ── What grows ───────────────────────────────────────────────────────────────

Grown grow(const Growth &how) {
  constexpr size_t kMostLetters = 2'000'000;
  Grown grown;
  std::map<char, std::vector<std::string>> rules;
  std::istringstream lines(how.rules);
  int number = 0;
  const auto isSpace = [](char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  for (std::string line; std::getline(lines, line);) {
    ++number;
    std::erase_if(line, isSpace);
    if (line.empty())
      continue;
    if (line.size() < 2 || line[1] != '=') {
      grown.error =
          std::format("Rule {} is none: one letter, =, and what it becomes, "
                      "as in \"F = F[+F]F\".",
                      number);
      return grown;
    }
    rules[line[0]].push_back(line.substr(2));
  }
  std::string text = how.start;
  std::erase_if(text, isSpace);
  uint64_t chosen = 0;
  for (int i = 0; i < how.times; ++i) {
    std::string after;
    for (const char letter : text) {
      const auto found = rules.find(letter);
      if (found == rules.end()) {
        after += letter;
        continue;
      }
      const auto &choices = found->second;
      const size_t which =
          choices.size() == 1
              ? 0
              : std::min(static_cast<size_t>(randomOf(how.seed, chosen++, 11) *
                                             float(choices.size())),
                         choices.size() - 1);
      after += choices[which];
      if (after.size() > kMostLetters)
        break;
    }
    // Half of a text has branches with no end: the last whole one it is.
    if (after.size() > kMostLetters) {
      grown.isCutShort = true;
      break;
    }
    text = std::move(after);
  }

  struct Pen {
    Vector3f at = Vector3f::Zero();
    Eigen::Quaternionf way = Eigen::Quaternionf::Identity(); // Y is on
    float size = 1.0f, length = 1.0f;
    int32_t branch = 0;
  };
  std::vector<PhVector3f> positions, normals;
  std::vector<float> sizes, along, leaves;
  std::vector<int32_t> branches;
  std::vector<uint32_t> corners, starts{0}, line;
  std::vector<FaceKind> kinds;
  const auto put = [&](const Pen &pen, bool isLeaf) {
    positions.emplace_back(pen.at);
    normals.emplace_back(
        Vector3f(pen.way * (isLeaf ? Vector3f::UnitY() : Vector3f::UnitZ())));
    sizes.push_back(pen.size);
    along.push_back(0.0f);
    leaves.push_back(isLeaf ? 1.0f : 0.0f);
    branches.push_back(pen.branch);
    return static_cast<uint32_t>(positions.size() - 1);
  };
  const auto finish = [&] {
    if (line.size() > 1) {
      std::vector<float> places{0.0f};
      for (size_t i = 1; i < line.size(); ++i)
        places.push_back(
            places.back() +
            (positions[line[i]] - positions[line[i - 1]]).length());
      for (size_t i = 0; i < line.size(); ++i)
        along[line[i]] =
            places.back() > 0.0f ? places[i] / places.back() : 0.0f;
      corners.insert(corners.end(), line.begin(), line.end());
      starts.push_back(static_cast<uint32_t>(corners.size()));
      kinds.push_back(FaceKind::Line);
    }
    line.clear();
  };
  uint64_t moves = 0;
  const auto varied = [&](float value) {
    return how.spread == 0.0f
               ? value
               : value * (1.0f + how.spread * 2.0f *
                                     (randomOf(how.seed, moves++, 12) - 0.5f));
  };
  Pen pen;
  std::vector<std::pair<Pen, std::vector<uint32_t>>> held;
  const auto turn = [&](const Vector3f &axis, float times) {
    pen.way = (pen.way *
               Eigen::AngleAxisf(varied(how.angle) * times * kRadians, axis))
                  .normalized();
  };
  for (const char letter : text) {
    if (positions.size() > kMostPoints) {
      grown.isCutShort = true;
      break;
    }
    switch (letter) {
    case 'F':
    case 'f': {
      if (letter == 'F' && line.empty())
        line.push_back(put(pen, false));
      pen.at += pen.way * Vector3f::UnitY() * (varied(how.length) * pen.length);
      if (letter == 'F')
        line.push_back(put(pen, false));
      else
        finish();
      break;
    }
    case '+':
      turn(Vector3f::UnitZ(), 1.0f);
      break;
    case '-':
      turn(Vector3f::UnitZ(), -1.0f);
      break;
    case '&':
      turn(Vector3f::UnitX(), 1.0f);
      break;
    case '^':
      turn(Vector3f::UnitX(), -1.0f);
      break;
    case '\\':
      turn(Vector3f::UnitY(), 1.0f);
      break;
    case '/':
      turn(Vector3f::UnitY(), -1.0f);
      break;
    case '|':
      pen.way = pen.way *
                Eigen::AngleAxisf(std::numbers::pi_v<float>, Vector3f::UnitZ());
      break;
    case '!':
      pen.size *= how.thinner;
      break;
    case '"':
      pen.length *= how.shorter;
      break;
    case 'L':
      put(pen, true);
      break;
    case '[':
      held.emplace_back(pen, std::move(line));
      line.clear();
      ++pen.branch;
      break;
    case ']':
      if (held.empty())
        break;
      finish();
      pen = held.back().first;
      line = std::move(held.back().second);
      held.pop_back();
      break;
    default:
      break;
    }
  }
  finish();
  for (auto &[at, open] : held) {
    line = std::move(open);
    finish();
  }
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(std::move(positions));
  made->setFaces(std::move(corners), std::move(starts), std::move(kinds));
  made->setColumn(Part::Points, "normal", std::move(normals));
  made->setColumn(Part::Points, "size", std::move(sizes));
  made->setColumn(Part::Points, "along", std::move(along));
  made->setColumn(Part::Points, "leaf", std::move(leaves));
  made->setColumn(Part::Points, "branch", std::move(branches));
  grown.geometry = std::move(made);
  return grown;
}

} // namespace PhGeometryLines
