#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhVector.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <Eigen/Dense>

// What the ones that make one geometry of another share (PhGeometryModify):
// its columns by the places they come from, and what is around a point.
namespace PhGeometryParts {

using Eigen::Vector3f;
using Part = PhGeometryPart;
using FaceKind = PhGeometry::FaceKind;
using Values = PhGeometry::Values;

constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

// 0 to 1, the same for the same numbers everywhere.
float randomOf(uint32_t seed, uint64_t index, uint32_t which);

// ── Columns ──────────────────────────────────────────────────────────────────

// The values of the places in `from`, in that order.
PhGeometryColumn picked(const PhGeometryColumn &column,
                        std::span<const uint32_t> from);
void pickColumns(PhGeometry &to, const PhGeometry &geometry, Part part,
                 std::span<const uint32_t> from);

// What a value nobody gave is.
void fallbackOf(std::string_view name, float (&numbers)[4]);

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

const std::string &textAt(const PhGeometryColumn &column, size_t index);

// New places, each of some old ones by shares that come to 1.
struct Mix {
  std::vector<uint32_t> starts{0};
  std::vector<uint32_t> from;
  std::vector<float> shares;

  size_t count() const { return starts.size() - 1; }
  void add(uint32_t place, float share) {
    from.push_back(place);
    shares.push_back(share);
  }
  void end() { starts.push_back(static_cast<uint32_t>(from.size())); }
  // One that is an old one.
  void same(uint32_t place) {
    add(place, 1.0f);
    end();
  }
};
// Numbers in between. Whole ones and text are those of whichever has the
// largest share: there is no half way between two pieces.
PhGeometryColumn mixed(const PhGeometryColumn &column, const Mix &mix);
// All columns of the part, normals of length 1.
void mixColumns(PhGeometry &to, const PhGeometry &geometry, Part part,
                const Mix &mix);
std::vector<PhVector3f> mixed(std::span<const PhVector3f> positions,
                              const Mix &mix);

// ── Faces ────────────────────────────────────────────────────────────────────

// Twice the area long, the way the face faces: Newell's sum, which any polygon
// has.
Vector3f facingSum(const PhGeometry &geometry, size_t face);

// The corners at each point, one after the other.
struct Around {
  std::vector<uint32_t> first; // by point, and the end
  std::vector<uint32_t> corners;
  std::vector<uint32_t> faceOf; // by corner

  explicit Around(const PhGeometry &geometry);
  std::span<const uint32_t> at(size_t point) const {
    return std::span(corners).subspan(first[point],
                                      first[point + 1] - first[point]);
  }
};

// The edges of its polygons, each once.
struct Edges {
  struct Edge {
    uint32_t a = 0, b = 0; // points
    uint32_t faces = 0;    // how many it has
    uint32_t face[2] = {kNone, kNone};
    uint32_t corner[2] = {kNone, kNone}; // where it starts in each
  };
  std::vector<Edge> all;
  std::vector<uint32_t> of; // by the corner it starts at; kNone in a line

  explicit Edges(const PhGeometry &geometry);
};

inline Vector3f normalized(const Vector3f &way, const Vector3f &otherwise) {
  const float length = way.norm();
  return length > 1e-20f ? Vector3f(way / length) : otherwise;
}

// The normal of every corner, where any of it says one.
std::optional<std::vector<PhVector3f>> cornerNormals(const PhGeometry &geometry,
                                                     bool flatOtherwise);

// Without the points that `used` leaves out: no face has them any more.
void dropPoints(PhGeometry &geometry, const std::vector<char> &used);

// The faces in `from`, with what they and their corners have, on the points
// there are.
void pickFaces(PhGeometry &to, const PhGeometry &geometry,
               std::span<const uint32_t> from);

// Those that `turns` says the other way round, with all that their corners
// have; a normal of theirs with them if `normals`.
void turnFaces(PhGeometry &geometry, std::span<const char> turns, bool normals);

} // namespace PhGeometryParts
