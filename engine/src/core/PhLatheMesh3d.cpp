#include "core/PhLatheMesh3d.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhOutlines.hpp"
#include "math/PhSplinePath3d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace {

constexpr float kMostTriangles = 2'000'000.0f;

// Beside the axis: X is how far from it, Y how high. Goes round to the left
// about what is inside.
struct Place {
  PhVector2f at{0.0f, 0.0f};
  PhVector2f out{1.0f, 0.0f}; // the way the surface faces
  float along = 0.0f;         // the path, as a share of it
};
using Stretch = std::vector<Place>; // no edge within

class Profile {
public:
  Profile(const PhSplinePath3d &path, float step) : _path(path) {
    const float length = path.length();
    std::vector<float> breaks{0.0f};
    for (const float corner : path.corners()) {
      if (corner > 0.0f && corner < length)
        breaks.push_back(corner);
      _cornerAtSeam = _cornerAtSeam || corner == 0.0f;
    }
    breaks.push_back(length);
    for (size_t i = 0; i + 1 < breaks.size(); ++i)
      add(breaks[i], breaks[i + 1], step);

    // Round what is between it and the axis, or within it.
    double area = 0.0;
    for (const Stretch &stretch : stretches)
      for (size_t i = 0; i + 1 < stretch.size(); ++i) {
        const PhVector2f &a = stretch[i].at, &b = stretch[i + 1].at;
        area += (double(a.x()) + b.x()) * 0.5 * (double(b.y()) - a.y());
      }
    if (area >= 0.0)
      return;
    std::ranges::reverse(stretches);
    for (Stretch &stretch : stretches) {
      std::ranges::reverse(stretch);
      for (Place &place : stretch)
        place.out = place.out * -1.0f;
    }
  }

  // Straight to the axis from where it begins and ends.
  void close() {
    const Place first = stretches.front().front(),
                last = stretches.back().back();
    const auto flat = [](const Place &end, bool atEnd) {
      Place outer = end, middle = end;
      middle.at = {0.0f, end.at.y()};
      // It goes in at its end, and came out at its beginning.
      outer.out = middle.out = {0.0f, atEnd ? 1.0f : -1.0f};
      return atEnd ? Stretch{outer, middle} : Stretch{middle, outer};
    };
    if (first.at.x() > kOnAxis)
      stretches.insert(stretches.begin(), flat(first, false));
    if (last.at.x() > kOnAxis)
      stretches.push_back(flat(last, true));
  }

  static constexpr float kOnAxis = 1e-5f;
  std::vector<Stretch> stretches;

private:
  PhVector2f place(float distance, bool before) const {
    const PhVector3f p = _path.at(distance, before).position;
    return {std::hypot(p.x(), p.z()), p.y()};
  }
  void add(float from, float to, float step) {
    const float length = _path.length();
    const int count =
        std::max(static_cast<int>(std::ceil((to - from) / step)), 1);
    const float near = std::min(step, to - from) * 0.01f;
    Stretch stretch;
    for (int i = 0; i <= count; ++i) {
      const float at =
          i == count ? to : std::lerp(from, to, float(i) / float(count));
      Place made;
      made.at = place(at, i == count);
      made.along = at / length;
      // From a little before to a little after, but not over an edge. By the
      // way the path goes it is not to be had: on the axis, that turns.
      const bool round = _path.isClosed() && !_cornerAtSeam;
      const float low = at - near, high = at + near;
      const PhVector2f before = low >= from ? place(low, false)
                                : round && from == 0.0f
                                    ? place(length + low, false)
                                    : place(from, false);
      const PhVector2f after = high <= to ? place(high, true)
                               : round && to == length
                                   ? place(high - length, true)
                                   : place(to, true);
      const PhVector2f way(after - before);
      if (const float size = way.norm(); size > 0.0f)
        made.out = {way.y() / size, -way.x() / size};
      else if (!stretch.empty())
        made.out = stretch.back().out;
      stretch.push_back(made);
    }
    stretches.push_back(std::move(stretch));
  }

  const PhSplinePath3d &_path;
  bool _cornerAtSeam = false;
};

} // namespace

std::shared_ptr<PhMesh3d> phLatheMesh(const PhSplinePath3d &path,
                                      const PhLatheShape3d &shape,
                                      uint32_t cutSlot, float *used) {
  auto mesh = std::make_shared<PhMesh3d>();
  const float turn = std::clamp(shape.turn, 0.0f, 360.0f);
  const int sides =
      std::clamp(static_cast<int>(std::ceil(std::clamp(shape.sides, 3, 1024) *
                                            turn / 360.0f)),
                 1, 1024);
  const float step =
      std::max({shape.step, 1e-5f,
                path.length() * 2.0f * float(sides) / kMostTriangles});
  if (used)
    *used = step;
  if (!path.isValid() || turn <= 0.0f)
    return mesh;
  const bool whole = turn >= 360.0f;

  Profile profile(path, step);
  const bool body = path.isClosed() || shape.solid;
  if (!path.isClosed() && shape.solid)
    profile.close();

  // The last of a whole turn is the first again, to the bit.
  std::vector<PhVector2f> ways;
  for (int side = 0; side <= sides; ++side) {
    const float degrees =
        shape.start +
        (whole && side == sides ? 0.0f : turn * float(side) / float(sides));
    const float angle = degrees * std::numbers::pi_v<float> / 180.0f;
    ways.push_back({std::cos(angle), std::sin(angle)});
  }

  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const auto round = static_cast<uint32_t>(sides) + 1;
  for (const Stretch &stretch : profile.stretches)
    for (size_t i = 0; i < stretch.size(); ++i) {
      const Place &place = stretch[i];
      const float radius =
          place.at.x() > Profile::kOnAxis ? place.at.x() : 0.0f;
      for (uint32_t side = 0; side < round; ++side) {
        const PhVector2f &way = ways[side];
        vertices.push_back(
            {PhVector3f(radius * way.x(), place.at.y(), radius * way.y()),
             PhVector3f(place.out.x() * way.x(), place.out.y(),
                        place.out.x() * way.y()),
             white,
             PhVector2f(turn / 360.0f * float(side) / float(sides),
                        1.0f - place.along)});
      }
      if (i == 0)
        continue;
      const bool fromAxis = stretch[i - 1].at.x() <= Profile::kOnAxis;
      const bool toAxis = radius == 0.0f;
      const auto on = static_cast<uint32_t>(vertices.size()) - round;
      for (uint32_t side = 0; side + 1 < round; ++side) {
        const uint32_t a = on - round + side, b = on + side;
        // On the axis all of a ring is one point.
        if (!toAxis)
          indices.insert(indices.end(), {a, b, b + 1});
        if (!fromAxis)
          indices.insert(indices.end(), {a, b + 1, a + 1});
      }
    }
  const auto turned = static_cast<uint32_t>(indices.size());

  if (body && !whole) {
    // The rings end in the points of this: there is no crack.
    PhOutlines::Outline outline;
    const auto put = [&](PhVector2f at) {
      if (at.x() <= Profile::kOnAxis)
        at.x() = 0.0f;
      if (outline.empty() || at != outline.back())
        outline.push_back(at);
    };
    for (const Stretch &stretch : profile.stretches)
      for (const Place &place : stretch)
        put(place.at);
    while (outline.size() > 1 && outline.front() == outline.back())
      outline.pop_back();
    const PhOutlines::Triangles face =
        PhOutlines::triangles(std::span(&outline, 1), true);
    for (const bool atEnd : {false, true}) {
      const PhVector2f &way = atEnd ? ways.back() : ways.front();
      const float facing = atEnd ? 1.0f : -1.0f;
      const auto first = static_cast<uint32_t>(vertices.size());
      for (const PhVector2f &at : face.points)
        vertices.push_back(
            {PhVector3f(at.x() * way.x(), at.y(), at.x() * way.y()),
             PhVector3f(-way.y() * facing, 0.0f, way.x() * facing), white,
             PhVector2f(at.x() * -facing, -at.y())});
      for (size_t i = 0; i < face.indices.size(); i += 3)
        for (const size_t k : {0, 1, 2})
          indices.push_back(first + face.indices[i + (atEnd ? k : 2 - k)]);
    }
  }

  if (indices.empty())
    return mesh; // all of it on the axis
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  const auto cut = static_cast<uint32_t>(indices.size()) - turned;
  if (cut == 0 || cutSlot == 0) {
    mesh->addSubMesh({0, turned + cut, 0, 0});
  } else {
    mesh->addSubMesh({0, turned, 0, 0});
    mesh->addSubMesh({turned, cut, 0, cutSlot});
  }
  return mesh;
}
