#include "kinematics/PhWalkGround.hpp"

#include "cv/PhPathPlanning.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <queue>
#include <utility>

namespace {

constexpr float kNowhere = -std::numeric_limits<float>::infinity();
constexpr float kFar = std::numeric_limits<float>::infinity();
// How much further than the places it is for a ground without a floor goes.
constexpr float kAround = 5.0f;

// Whether a triangle comes into a box (Akenine-Möller): by the box's own axes,
// the triangle's face, and the edges of the one across those of the other.
bool meets(const PhWalkGround::Triangle &triangle,
           const Eigen::Vector3f &center, const Eigen::Vector3f &half) {
  const std::array<Eigen::Vector3f, 3> v = {triangle.a.toEigen() - center,
                                            triangle.b.toEigen() - center,
                                            triangle.c.toEigen() - center};
  const auto isApart = [&](const Eigen::Vector3f &axis) {
    const float a = axis.dot(v[0]), b = axis.dot(v[1]), c = axis.dot(v[2]);
    const float reach = axis.cwiseAbs().dot(half);
    return std::min({a, b, c}) > reach || std::max({a, b, c}) < -reach;
  };
  for (int i = 0; i < 3; ++i)
    if (isApart(Eigen::Vector3f::Unit(i)))
      return false;
  const std::array<Eigen::Vector3f, 3> edges = {v[1] - v[0], v[2] - v[1],
                                                v[0] - v[2]};
  if (isApart(edges[0].cross(edges[1])))
    return false;
  for (const Eigen::Vector3f &edge : edges)
    for (int i = 0; i < 3; ++i)
      if (isApart(Eigen::Vector3f::Unit(i).cross(edge)))
        return false;
  return true;
}

} // namespace

PhWalkGround::PhWalkGround(std::span<const Triangle> floor,
                           std::span<const Triangle> obstacles,
                           const PhVector3f &from, const PhVector3f &to,
                           const Settings &settings)
    : _settings(settings) {
  _settings.radius = std::max(_settings.radius, 0.01f);
  Eigen::Vector2f low, high;
  if (floor.empty()) {
    low = {std::min(from.x(), to.x()) - kAround,
           std::min(from.z(), to.z()) - kAround};
    high = {std::max(from.x(), to.x()) + kAround,
            std::max(from.z(), to.z()) + kAround};
  } else {
    low.setConstant(kFar);
    high.setConstant(-kFar);
    for (const Triangle &each : floor)
      for (const PhVector3f &p : {each.a, each.b, each.c}) {
        low = low.cwiseMin(Eigen::Vector2f(p.x(), p.z()));
        high = high.cwiseMax(Eigen::Vector2f(p.x(), p.z()));
      }
  }
  // A cell more on each side, for there to be an edge to it.
  const float longer = std::max((high - low).maxCoeff(), 0.1f);
  _cell = std::max(_settings.radius, longer / float(MostCells - 2));
  _width = std::max(1, int(std::ceil((high.x() - low.x()) / _cell))) + 2;
  _depth = std::max(1, int(std::ceil((high.y() - low.y()) / _cell))) + 2;
  _origin = PhVector2f(low.x() - _cell, low.y() - _cell);
  const auto count = size_t(_width) * size_t(_depth);

  const auto columns = [&](float least, float most, int axis, int cells) {
    const float corner = axis == 0 ? _origin.x() : _origin.y();
    return std::pair(
        std::clamp(int(std::floor((least - corner) / _cell)), 0, cells - 1),
        std::clamp(int(std::floor((most - corner) / _cell)), 0, cells - 1));
  };
  const auto eachCell = [&](const Triangle &each, const auto &use) {
    const auto [x0, x1] =
        columns(std::min({each.a.x(), each.b.x(), each.c.x()}),
                std::max({each.a.x(), each.b.x(), each.c.x()}), 0, _width);
    const auto [z0, z1] =
        columns(std::min({each.a.z(), each.b.z(), each.c.z()}),
                std::max({each.a.z(), each.b.z(), each.c.z()}), 1, _depth);
    for (int z = z0; z <= z1; ++z)
      for (int x = x0; x <= x1; ++x)
        use(z * _width + x);
  };

  std::vector<uint8_t> blocked(count, 0);
  if (floor.empty()) {
    _heights.assign(count, from.y());
  } else {
    _heights.assign(count, kNowhere);
    const float flattest =
        std::cos(_settings.slope * std::numbers::pi_v<float> / 180.0f);
    for (const Triangle &each : floor) {
      const Eigen::Vector3f a = each.a.toEigen();
      const Eigen::Vector3f ab = each.b.toEigen() - a;
      const Eigen::Vector3f ac = each.c.toEigen() - a;
      const Eigen::Vector3f n = ab.cross(ac);
      // On its edge as seen from above, it has no height to stand on.
      if (!(std::abs(n.y()) > 1e-6f * n.norm()) || !(n.norm() > 0.0f))
        continue;
      const bool isSteep = std::abs(n.y()) < flattest * n.norm();
      eachCell(each, [&](int cell) {
        const PhVector2f at = centre(cell);
        const float x = at.x() - a.x(), z = at.y() - a.z();
        const float across = ab.x() * ac.z() - ab.z() * ac.x();
        const float u = (x * ac.z() - z * ac.x()) / across;
        const float v = (ab.x() * z - ab.z() * x) / across;
        constexpr float kEdge = -1e-4f;
        if (u < kEdge || v < kEdge || u + v > 1.0f - kEdge)
          return;
        const float height = a.y() + u * ab.y() + v * ac.y();
        if (height > _heights[cell]) {
          _heights[cell] = height;
          blocked[cell] = isSteep;
        }
      });
    }
    for (size_t i = 0; i < count; ++i)
      if (_heights[i] == kNowhere)
        blocked[i] = 1;
    // The upper side of a ledge: nobody goes over it, up or down.
    const float ledge = std::max(
        _settings.step, _cell * std::tan(std::min(_settings.slope, 89.0f) *
                                         std::numbers::pi_v<float> / 180.0f) +
                            1e-3f);
    const std::vector<uint8_t> steep = blocked;
    for (int z = 0; z < _depth; ++z)
      for (int x = 0; x < _width; ++x) {
        const int cell = z * _width + x;
        if (steep[cell])
          continue;
        for (const auto &[dx, dz] : {std::pair(1, 0), std::pair(-1, 0),
                                     std::pair(0, 1), std::pair(0, -1)}) {
          const int i = x + dx, k = z + dz;
          if (i < 0 || k < 0 || i >= _width || k >= _depth)
            continue;
          const float other = _heights[k * _width + i];
          if (other != kNowhere && _heights[cell] - other > ledge)
            blocked[cell] = 1;
        }
      }
    // Off the floor it goes on as high as beside it, for who leans over.
    for (int round = 0; round < 2; ++round) {
      const std::vector<float> was = _heights;
      for (int z = 0; z < _depth; ++z)
        for (int x = 0; x < _width; ++x) {
          if (was[z * _width + x] != kNowhere)
            continue;
          for (int k = std::max(z - 1, 0); k <= std::min(z + 1, _depth - 1);
               ++k)
            for (int i = std::max(x - 1, 0); i <= std::min(x + 1, _width - 1);
                 ++i)
              _heights[z * _width + x] =
                  std::max(_heights[z * _width + x], was[k * _width + i]);
        }
    }
    for (float &height : _heights)
      if (height == kNowhere)
        height = from.y();
  }

  const float above = std::max(_settings.height - _settings.step, 0.01f);
  for (const Triangle &each : obstacles)
    eachCell(each, [&](int cell) {
      if (blocked[cell])
        return;
      const PhVector2f at = centre(cell);
      if (meets(
              each,
              {at.x(), _heights[cell] + _settings.step + above * 0.5f, at.y()},
              {_cell * 0.5f, above * 0.5f, _cell * 0.5f}))
        blocked[cell] = 1;
    });

  PhOccupancyGridFrame grid;
  grid.width = _width;
  grid.height = _depth;
  grid.cellSize = _cell;
  grid.cells.resize(count);
  for (size_t i = 0; i < count; ++i)
    grid.cells[i] = blocked[i] ? 100 : 0;
  _clear = phObstacleDistance(grid, _settings.radius * 4.0f + _cell * 2.0f);
  for (size_t i = 0; i < count; ++i) {
    if (blocked[i])
      _clear[i] = 0.0f;
    if (isFree(int(i)))
      _free.push_back(int(i));
  }
}

int PhWalkGround::cellAt(const PhVector2f &at) const {
  const auto along = [&](float value, float corner, int cells) {
    const float cell = (value - corner) / _cell;
    return std::isfinite(cell)
               ? int(std::clamp(std::floor(cell), 0.0f, float(cells - 1)))
               : 0;
  };
  return along(at.y(), _origin.y(), _depth) * _width +
         along(at.x(), _origin.x(), _width);
}

PhVector2f PhWalkGround::centre(int cell) const {
  return {_origin.x() + (float(cell % _width) + 0.5f) * _cell,
          _origin.y() + (float(cell / _width) + 0.5f) * _cell};
}

bool PhWalkGround::isJoined(int from, int to) const {
  return isFree(from) && isFree(to);
}

namespace {

// Between the centres of the four cells about a place.
struct About {
  int x0, x1, z0, z1;
  float u, v;
  About(float x, float z, int width, int depth) {
    x = std::clamp(x - 0.5f, 0.0f, float(width - 1));
    z = std::clamp(z - 0.5f, 0.0f, float(depth - 1));
    x0 = int(x);
    z0 = int(z);
    x1 = std::min(x0 + 1, width - 1);
    z1 = std::min(z0 + 1, depth - 1);
    u = x - float(x0);
    v = z - float(z0);
  }
  float of(const std::vector<float> &values, int width) const {
    const auto at = [&](int x, int z) { return values[z * width + x]; };
    return std::lerp(std::lerp(at(x0, z0), at(x1, z0), u),
                     std::lerp(at(x0, z1), at(x1, z1), u), v);
  }
};

} // namespace

float PhWalkGround::heightAt(float x, float z) const {
  return About((x - _origin.x()) / _cell, (z - _origin.y()) / _cell, _width,
               _depth)
      .of(_heights, _width);
}

float PhWalkGround::clearance(const PhVector2f &at) const {
  return About((at.x() - _origin.x()) / _cell, (at.y() - _origin.y()) / _cell,
               _width, _depth)
      .of(_clear, _width);
}

PhVector2f PhWalkGround::away(const PhVector2f &at) const {
  const float d = _cell;
  const PhVector2f rise(
      clearance({at.x() + d, at.y()}) - clearance({at.x() - d, at.y()}),
      clearance({at.x(), at.y() + d}) - clearance({at.x(), at.y() - d}));
  const float steep = rise.norm();
  return steep > 1e-4f * d ? PhVector2f(rise / steep) : PhVector2f(0.0f, 0.0f);
}

std::optional<PhVector2f>
PhWalkGround::nearestFree(const PhVector2f &at) const {
  const int cell = cellAt(at);
  if (isFree(cell) && (centre(cell) - at).norm() < _cell)
    return at;
  const int x = cell % _width, z = cell / _width;
  std::optional<PhVector2f> nearest;
  float best = kFar;
  for (int ring = 0; ring < std::max(_width, _depth); ++ring) {
    // Those on the next ring are all further than this.
    if (nearest && float(ring - 1) * _cell > best)
      break;
    for (int k = z - ring; k <= z + ring; ++k) {
      if (k < 0 || k >= _depth)
        continue;
      const bool isSide = k == z - ring || k == z + ring;
      for (int i = x - ring; i <= x + ring;
           i += isSide || ring == 0 ? 1 : 2 * ring) {
        if (i < 0 || i >= _width || !isFree(k * _width + i))
          continue;
        const PhVector2f place = centre(k * _width + i);
        if (const float far = (place - at).norm(); far < best) {
          best = far;
          nearest = place;
        }
      }
    }
  }
  return nearest;
}

// Fast marching: how far each cell is as the crow flies round what is in the
// way, rather than along rows and diagonals.
std::shared_ptr<const PhWalkGround::Way>
PhWalkGround::wayTo(const PhVector2f &goal) const {
  auto way = std::make_shared<Way>();
  way->_ground = this;
  way->_goal = goal;
  way->_far.assign(_clear.size(), kFar);
  const auto start = nearestFree(goal);
  if (!start)
    return way;
  way->_goal = *start;
  // Nearer to what is in the way a metre counts for more: they do not rub along
  // the walls while there is room.
  const float roomy = _settings.radius * 2.0f;
  const auto cost = [&](int cell) {
    return 1.0f + std::clamp(1.0f - (_clear[cell] - _settings.radius) /
                                        std::max(roomy, 1e-3f),
                             0.0f, 1.0f);
  };
  auto &far = way->_far;
  using Entry = std::pair<float, int>;
  std::priority_queue<Entry, std::vector<Entry>, std::greater<>> next;
  std::vector<uint8_t> isDone(far.size(), 0);
  // The cells about it first, by how far they really are.
  const int at = cellAt(*start);
  for (int k = std::max(at / _width - 1, 0);
       k <= std::min(at / _width + 1, _depth - 1); ++k)
    for (int i = std::max(at % _width - 1, 0);
         i <= std::min(at % _width + 1, _width - 1); ++i)
      if (const int cell = k * _width + i; isJoined(at, cell)) {
        far[cell] = (centre(cell) - *start).norm();
        next.emplace(far[cell], cell);
      }
  while (!next.empty()) {
    const auto [distance, cell] = next.top();
    next.pop();
    if (isDone[cell] || distance > far[cell])
      continue;
    isDone[cell] = 1;
    const int x = cell % _width, z = cell / _width;
    for (const auto &[dx, dz] : {std::pair(1, 0), std::pair(-1, 0),
                                 std::pair(0, 1), std::pair(0, -1)}) {
      const int i = x + dx, k = z + dz;
      if (i < 0 || k < 0 || i >= _width || k >= _depth)
        continue;
      const int other = k * _width + i;
      if (isDone[other] || !isJoined(cell, other))
        continue;
      const auto least = [&](int step, bool before, bool after) {
        float found = kFar;
        if (before && isDone[other - step] && isJoined(other - step, other))
          found = far[other - step];
        if (after && isDone[other + step] && isJoined(other + step, other))
          found = std::min(found, far[other + step]);
        return found;
      };
      float a = least(1, i > 0, i + 1 < _width);
      float b = least(_width, k > 0, k + 1 < _depth);
      if (a > b)
        std::swap(a, b);
      const float step = _cell * cost(other);
      const float value =
          b - a >= step
              ? a + step
              : 0.5f *
                    (a + b + std::sqrt(2.0f * step * step - (a - b) * (a - b)));
      if (value < far[other]) {
        far[other] = value;
        next.emplace(value, other);
      }
    }
  }
  return way;
}

float PhWalkGround::Way::distance(const PhVector2f &at) const {
  const int cell = _ground->cellAt(at);
  return std::max(_far[cell], (at - _goal).norm());
}

PhVector2f PhWalkGround::Way::from(const PhVector2f &at) const {
  const PhWalkGround &ground = *_ground;
  const PhVector2f straight = _goal - at;
  const float left = straight.norm();
  if (left < ground._cell * 1.5f)
    return left > 1e-4f ? PhVector2f(straight / left) : PhVector2f(0.0f, 0.0f);
  const int width = ground._width, depth = ground._depth;
  const About about((at.x() - ground._origin.x()) / ground._cell,
                    (at.y() - ground._origin.y()) / ground._cell, width, depth);
  const float c[4] = {
      _far[about.z0 * width + about.x0], _far[about.z0 * width + about.x1],
      _far[about.z1 * width + about.x0], _far[about.z1 * width + about.x1]};
  if (std::ranges::all_of(c, [](float far) { return std::isfinite(far); })) {
    const PhVector2f down(-std::lerp(c[1] - c[0], c[3] - c[2], about.v),
                          -std::lerp(c[2] - c[0], c[3] - c[1], about.u));
    if (const float steep = down.norm(); steep > 1e-5f)
      return down / steep;
  }
  // Beside what is in the way: to the best of the cells about.
  const int cell = ground.cellAt(at);
  const int x = cell % width, z = cell / width;
  int best = -1;
  float least = _far[cell];
  for (int k = std::max(z - 1, 0); k <= std::min(z + 1, depth - 1); ++k)
    for (int i = std::max(x - 1, 0); i <= std::min(x + 1, width - 1); ++i)
      if (_far[k * width + i] < least) {
        least = _far[k * width + i];
        best = k * width + i;
      }
  if (best < 0)
    return {0.0f, 0.0f};
  const PhVector2f there = ground.centre(best) - at;
  const float far = there.norm();
  return far > 1e-5f ? PhVector2f(there / far) : PhVector2f(0.0f, 0.0f);
}
