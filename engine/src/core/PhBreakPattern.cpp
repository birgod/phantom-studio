#include "core/PhBreakPattern.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshRebuild.hpp"
#include "math/PhNoise.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

#include <Eigen/Geometry>

using Eigen::Vector2f;
using Eigen::Vector3f;

namespace {

using Plane = PhBreakCells::Plane;

struct Box {
  Vector3f low, sizes;
  int axis(bool isLargest) const { // of its sides
    int at = 0;
    isLargest ? sizes.maxCoeff(&at) : sizes.minCoeff(&at);
    return at;
  }
};

// Of many places all over it, those near where it was hit are the likelier to
// be taken.
std::vector<PhVector3f> gathered(const PhMeshRebuild::Mesh &mesh,
                                 const Box &box, const PhBreakPattern &how) {
  constexpr int kChoice = 12; // places for each that is taken
  const auto places = PhMeshRebuild::scatter(mesh, how.count * kChoice,
                                             static_cast<uint32_t>(how.seed));
  const float size = std::max(box.sizes.norm(), 1e-6f);
  std::vector<std::pair<double, size_t>> order;
  order.reserve(places.size());
  for (size_t i = 0; i < places.size(); ++i) {
    const double away =
        (places[i].toEigen() - how.center.toEigen()).norm() / size;
    const double weight = std::pow(away + 0.02, -6.0 * how.focus);
    const double drawn = std::max(
        PhNoise::random(double(i), static_cast<uint64_t>(how.seed) + 1), 1e-12);
    order.emplace_back(-std::log(drawn) / weight, i);
  }
  std::ranges::sort(order);
  std::vector<PhVector3f> taken;
  for (size_t i = 0; i < std::min(order.size(), size_t(how.count)); ++i)
    taken.push_back(places[order[i].second]);
  return taken;
}

// Rays from where it was hit, with a ring's corners on each: what is between
// two rays and two rings has straight sides and is convex, however far from
// round the rings are.
std::vector<std::vector<Plane>> pane(const Box &box,
                                     const PhBreakPattern &how) {
  const int through = box.axis(false);
  const Vector3f u = Vector3f::Unit((through + 1) % 3),
                 v = Vector3f::Unit((through + 2) % 3);
  const Vector3f center = how.center.toEigen();
  float reach = 0.0f;
  for (int corner = 0; corner < 4; ++corner) {
    const Vector3f to =
        box.low +
        box.sizes.cwiseProduct((corner & 1 ? u : Vector3f(Vector3f::Zero())) +
                               (corner & 2 ? v : Vector3f(Vector3f::Zero()))) -
        center;
    reach = std::max(reach, Vector2f(to.dot(u), to.dot(v)).norm());
  }
  if (!(reach > 0.0f))
    return {};
  const int rings =
      std::max(1, static_cast<int>(std::lround(std::sqrt(how.count / 4.0))));
  const int rays = std::max(
      5, static_cast<int>(std::lround(double(how.count) / double(rings))));
  const auto draw = [&](int ray, int ring) { // -1 to 1
    return static_cast<float>(
        PhNoise::random(ray * 1031.0 + ring, static_cast<uint64_t>(how.seed)) *
            2.0 -
        1.0);
  };
  std::vector<Vector2f> way(rays);
  for (int ray = 0; ray < rays; ++ray) {
    const float angle = (static_cast<float>(ray) + 0.35f * draw(ray, -1)) *
                        2.0f * std::numbers::pi_v<float> /
                        static_cast<float>(rays);
    way[ray] = {std::cos(angle), std::sin(angle)};
  }
  // Rings are the closer together the nearer they are to the middle.
  const float power = 1.0f + 1.5f * how.focus;
  const auto cornerAt = [&](int ray, int ring) -> Vector2f {
    ray %= rays;
    const float share = (static_cast<float>(ring) + 0.3f * draw(ray, ring)) /
                        static_cast<float>(rings);
    return way[ray] * (reach * std::pow(share, power));
  };
  // The side that `inside` is on stays.
  const auto through2 = [&](const Vector2f &a, const Vector2f &b,
                            const Vector2f &inside) {
    Vector2f normal(-(b - a).y(), (b - a).x());
    normal.normalize();
    float offset = normal.dot(a);
    if (normal.dot(inside) < offset) {
      normal = -normal;
      offset = -offset;
    }
    const Vector3f whole = u * normal.x() + v * normal.y();
    return Plane{PhVector3f(whole), offset + whole.dot(center)};
  };
  std::vector<std::vector<Plane>> cells;
  for (int ray = 0; ray < rays; ++ray) {
    const Vector2f one = way[ray], two = way[(ray + 1) % rays];
    const Vector2f between = (one + two) * 0.5f;
    for (int ring = 0; ring < rings; ++ring) {
      std::vector<Plane> &cell = cells.emplace_back();
      cell.push_back(through2(Vector2f::Zero(), one, between));
      cell.push_back(through2(Vector2f::Zero(), two, between));
      if (ring > 0)
        cell.push_back(through2(cornerAt(ray, ring), cornerAt(ray + 1, ring),
                                between * (reach * 1e3f)));
      if (ring + 1 < rings)
        cell.push_back(through2(cornerAt(ray, ring + 1),
                                cornerAt(ray + 1, ring + 1), Vector2f::Zero()));
    }
  }
  return cells;
}

std::vector<std::vector<Plane>> wall(const Box &box, const PhBreakPattern &how,
                                     int most) {
  const int up = 1, along = box.sizes.x() >= box.sizes.z() ? 0 : 2,
            through = 2 - along;
  Vector3f brick;
  brick[along] = how.brick.x();
  brick[up] = how.brick.y();
  brick[through] = how.brick.z();
  brick = brick.cwiseMax(box.sizes * 1e-4f).cwiseMax(1e-6f);
  std::array<int, 3> count{};
  const auto countThem = [&] {
    for (int axis = 0; axis < 3; ++axis)
      count[axis] = std::max(
          1, static_cast<int>(std::lround(box.sizes[axis] / brick[axis])));
    // Every other row has one more.
    return double(count[along] + 1) * count[up] * count[through];
  };
  while (countThem() > std::max(most, 2))
    brick *= 1.1f;
  Vector3f size;
  for (int axis = 0; axis < 3; ++axis)
    size[axis] = box.sizes[axis] / static_cast<float>(count[axis]);

  std::vector<std::vector<Plane>> cells;
  for (int layer = 0; layer < count[through]; ++layer)
    for (int row = 0; row < count[up]; ++row) {
      const bool isMoved = count[along] > 1 && (row + layer) % 2 == 1;
      const int many = count[along] + (isMoved ? 1 : 0);
      for (int i = 0; i < many; ++i) {
        std::vector<Plane> &cell = cells.emplace_back();
        // At an end of the wall there is nothing to cut.
        const auto between = [&](int axis, float from, float to, bool isFirst,
                                 bool isLast) {
          if (!isFirst)
            cell.push_back({PhVector3f(Vector3f(Vector3f::Unit(axis))),
                            box.low[axis] + from * size[axis]});
          if (!isLast)
            cell.push_back({PhVector3f(Vector3f(-Vector3f::Unit(axis))),
                            -(box.low[axis] + to * size[axis])});
        };
        const float from = static_cast<float>(i) - (isMoved ? 0.5f : 0.0f);
        between(along, from, from + 1.0f, i == 0, i == many - 1);
        between(up, static_cast<float>(row), static_cast<float>(row + 1),
                row == 0, row == count[up] - 1);
        between(through, static_cast<float>(layer),
                static_cast<float>(layer + 1), layer == 0,
                layer == count[through] - 1);
      }
    }
  return cells;
}

} // namespace

PhBreakCells PhBreakPattern::cellsOn(const std::shared_ptr<PhMesh3d> &mesh,
                                     int most) const {
  PhBreakCells made;
  const PhAABB bounds = mesh ? mesh->localBounds() : PhAABB();
  if (!bounds.isValid())
    return made;
  const Box box{bounds.min.toEigen(),
                bounds.max.toEigen() - bounds.min.toEigen()};
  PhBreakPattern how = *this;
  how.count = std::clamp(count, 1, most);
  how.focus = std::clamp(focus, 0.0f, 1.0f);
  switch (kind) {
  case PhBreakKind::Even:
    made.seeds =
        PhMeshRebuild::scatter(mesh, how.count, static_cast<uint32_t>(seed));
    break;
  case PhBreakKind::Impact:
    made.seeds = gathered(mesh, box, how);
    break;
  case PhBreakKind::Glass:
    made.cells = pane(box, how);
    break;
  case PhBreakKind::Wood:
    made.seeds =
        PhMeshRebuild::scatter(mesh, how.count, static_cast<uint32_t>(seed));
    if (grain.squaredNorm() > 1e-12f)
      made.grain = grain.normalized();
    made.longer = std::max(longer, 1.0f);
    break;
  case PhBreakKind::Bricks:
    made.cells = wall(box, how, most);
    break;
  }
  return made;
}

PH_REGISTRATION {
  PhEnum<PhBreakKind>("BreakKind")
      .module("Core")
      .value("Even", PhBreakKind::Even)
      .value("Impact", PhBreakKind::Impact)
      .value("Glass", PhBreakKind::Glass)
      .value("Wood", PhBreakKind::Wood)
      .value("Bricks", PhBreakKind::Bricks);
}
