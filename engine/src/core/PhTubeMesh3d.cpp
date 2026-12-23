#include "core/PhTubeMesh3d.hpp"

#include "core/PhByteArray.hpp"
#include "math/PhSplinePath3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <vector>

namespace {

using Eigen::Vector3f;
constexpr float kMostTriangles = 2'000'000.0f;
// A sharp corner reaches no further out than this many radii.
constexpr float kMostMitre = 4.0f;

// An end of a stretch: the way the plane it is cut along faces.
struct End {
  PhSplinePlace3d place;
  Vector3f cut;
  // How far the slant takes it along, in radii.
  float slant() const {
    const float straight = std::max(cut.dot(place.front.toEigen()), 1e-3f);
    const float across =
        std::sqrt(std::max(1.0f - straight * straight, 0.0f));
    return std::min(across / straight, kMostMitre);
  }
};

struct Tube {
  const PhTubeShape3d &shape;
  int sides;
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  std::optional<PhSplinePlace3d> before; // where the last ring is

  Vector3f outwards(const PhSplinePlace3d &place, int side) const {
    // The last is the first again, to the bit.
    const float angle = 2.0f * std::numbers::pi_v<float> *
                        static_cast<float>(side % sides) /
                        static_cast<float>(sides);
    return place.right.toEigen() * std::cos(angle) +
           place.up.toEigen() * std::sin(angle);
  }
  Vector3f onCut(const End &end, const Vector3f &out) const {
    const float radius = shape.radius * end.place.size;
    const Vector3f front = end.place.front.toEigen();
    const float straight = std::max(end.cut.dot(front), 1e-3f);
    const float along = std::clamp(-out.dot(end.cut) / straight, -kMostMitre,
                                   kMostMitre);
    return end.place.position.toEigen() + (out + front * along) * radius;
  }
  void add(const Vector3f &at, const Vector3f &normal, float u, float v) {
    vertices.push_back({PhVector3f(at), PhVector3f(normal),
                        PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhVector2f(u, v)});
  }
  // An upright path has its up on the other side at once where it goes past
  // straight up or down, and a tube that went after it would be wrung to a
  // neck. Turned by a side it is the same tube: by as many as leave it nearest
  // to the ring before.
  void turnToLast(PhSplinePlace3d &place) const {
    if (!before)
      return;
    const Vector3f front = place.front.toEigen(), up = place.up.toEigen();
    const Vector3f was =
        Eigen::Quaternionf::FromTwoVectors(before->front.toEigen(), front) *
        before->up.toEigen();
    const float side = 2.0f * std::numbers::pi_v<float> / float(sides);
    const float turn =
        side *
        std::round(std::atan2(up.cross(was).dot(front), up.dot(was)) / side);
    if (turn == 0.0f)
      return;
    const Vector3f turned = Eigen::AngleAxisf(turn, front) * up;
    place.up = PhVector3f(turned);
    place.right = PhVector3f(Vector3f(turned.cross(front)));
  }
  void ring(End &end, float distance) {
    turnToLast(end.place);
    before = end.place;
    const Vector3f front = end.place.front.toEigen();
    for (int side = 0; side <= sides; ++side) {
      const Vector3f out = outwards(end.place, side);
      add(onCut(end, out),
          (out - front * (end.place.growth * shape.radius)).normalized(),
          static_cast<float>(side) / static_cast<float>(sides), distance);
    }
  }
  // The ring just added to the one before it.
  void join() {
    const uint32_t round = static_cast<uint32_t>(sides) + 1;
    const uint32_t on = static_cast<uint32_t>(vertices.size()) - round;
    for (uint32_t i = 0; i + 1 < round; ++i) {
      const uint32_t a = on - round + i, b = on + i;
      indices.insert(indices.end(), {a, a + 1, b, a + 1, b + 1, b});
    }
  }
  void cap(const End &end, bool atEnd) {
    if (shape.radius * end.place.size <= 0.0f)
      return;
    const Vector3f normal = end.place.front.toEigen() * (atEnd ? 1.0f : -1.0f);
    const uint32_t middle = static_cast<uint32_t>(vertices.size());
    add(end.place.position.toEigen(), normal, 0.5f, 0.5f);
    for (int side = 0; side < sides; ++side) {
      const Vector3f out = outwards(end.place, side);
      const float angle = 2.0f * std::numbers::pi_v<float> *
                          static_cast<float>(side) / static_cast<float>(sides);
      add(onCut(end, out), normal,
          0.5f + 0.5f * std::cos(angle) * (atEnd ? 1.0f : -1.0f),
          0.5f - 0.5f * std::sin(angle));
    }
    for (int side = 0; side < sides; ++side) {
      const uint32_t a = middle + 1 + static_cast<uint32_t>(side);
      const uint32_t b =
          middle + 1 + static_cast<uint32_t>((side + 1) % sides);
      if (atEnd)
        indices.insert(indices.end(), {middle, a, b});
      else
        indices.insert(indices.end(), {middle, b, a});
    }
  }
};

} // namespace

std::shared_ptr<PhMesh3d> phTubeMesh(const PhSplinePath3d &path,
                                     const PhTubeShape3d &shape, float *used) {
  auto mesh = std::make_shared<PhMesh3d>();
  const float length = path.length();
  const float from = std::clamp(std::min(shape.from, shape.to), 0.0f, 1.0f);
  const float to = std::clamp(std::max(shape.from, shape.to), 0.0f, 1.0f);
  Tube tube{shape, std::clamp(shape.sides, 3, 256), {}, {}, {}};
  const float begin = from * length, finish = to * length;
  const float step =
      std::max({shape.step, 1e-5f,
                (finish - begin) * 2.0f * float(tube.sides) / kMostTriangles});
  if (used)
    *used = step;
  if (!path.isValid() || !(shape.radius > 0.0f) || !(to - from > 1e-6f))
    return mesh;
  const bool whole = path.isClosed() && from <= 0.0f && to >= 1.0f;

  // From corner to corner, each stretch with rings of its own: the light
  // breaks there.
  std::vector<float> breaks{begin};
  bool cornerAtSeam = false;
  for (const float corner : path.corners()) {
    if (corner > begin && corner < finish)
      breaks.push_back(corner);
    cornerAtSeam = cornerAtSeam || (whole && corner == 0.0f);
  }
  breaks.push_back(finish);

  const auto square = [](const PhSplinePlace3d &place) {
    return End{place, place.front.toEigen()};
  };
  // The two sides of a corner share the plane half way between them.
  const auto cornerEnd = [](const PhSplinePlace3d &mine,
                            const PhSplinePlace3d &other) {
    const Vector3f sum = mine.front.toEigen() + other.front.toEigen();
    return End{mine, sum.norm() > 1e-3f ? Vector3f(sum.normalized())
                                        : mine.front.toEigen()};
  };
  End first, last;
  for (size_t i = 0; i + 1 < breaks.size(); ++i) {
    const float a = breaks[i], b = breaks[i + 1];
    const bool atFirst = i == 0, atLast = i + 2 == breaks.size();
    const auto on = path.at(a), in = path.at(b, true);
    End head = !atFirst       ? cornerEnd(on, path.at(a, true))
               : cornerAtSeam ? cornerEnd(on, path.at(length, true))
                              : square(on);
    End tail = !atLast        ? cornerEnd(in, path.at(b))
               : cornerAtSeam ? cornerEnd(in, path.at(0.0f))
                              : square(in);
    // None where the slant of an end already is.
    const float after = a + head.slant() * shape.radius * on.size;
    const float until = b - tail.slant() * shape.radius * in.size;
    const int rings = std::max(static_cast<int>(std::ceil((b - a) / step)), 1);
    tube.ring(head, a);
    for (int ring = 1; ring < rings; ++ring) {
      const float at = std::lerp(a, b, float(ring) / float(rings));
      if (at <= after || at >= until)
        continue;
      End between = square(path.at(at));
      tube.ring(between, at);
      tube.join();
    }
    tube.ring(tail, b);
    tube.join();
    if (atFirst)
      first = head;
    if (atLast)
      last = tail;
  }
  if (shape.capped && !whole) {
    tube.cap(first, false);
    tube.cap(last, true);
  }

  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(tube.vertices.data()),
                  tube.vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(tube.vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(tube.indices.data()),
                  tube.indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(tube.indices.size()));
  mesh->addSubMesh({0, static_cast<uint32_t>(tube.indices.size()), 0, 0});
  return mesh;
}
