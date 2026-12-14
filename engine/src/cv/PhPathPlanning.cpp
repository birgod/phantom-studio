#include "cv/PhPathPlanning.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <queue>
#include <utility>

namespace {

constexpr double kFar = 1e20;

// The squared distance to the nearest zero of `f` along a line, exactly
// (Felzenszwalb and Huttenlocher, 2012): the lower envelope of parabolas.
void squaredDistance1d(const std::vector<double> &f, std::vector<double> &d,
                       std::vector<int> &v, std::vector<double> &z) {
  constexpr double kInfinity = std::numeric_limits<double>::infinity();
  const int n = static_cast<int>(f.size());
  int k = 0;
  v[0] = 0;
  z[0] = -kInfinity;
  z[1] = kInfinity;
  const auto meet = [&](int q, int p) {
    return ((f[q] + double(q) * q) - (f[p] + double(p) * p)) / (2.0 * (q - p));
  };
  for (int q = 1; q < n; ++q) {
    double s = meet(q, v[k]);
    while (s <= z[k]) {
      --k;
      s = meet(q, v[k]);
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = kInfinity;
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q)
      ++k;
    const double dq = q - v[k];
    d[q] = dq * dq + f[v[k]];
  }
}

// Squared cell distances to the nearest blocked cell, over a width x height
// mask (row by row).
std::vector<double> squaredDistance(const std::vector<uint8_t> &blocked,
                                    int width, int height) {
  std::vector<double> grid(blocked.size());
  for (size_t c = 0; c < blocked.size(); ++c)
    grid[c] = blocked[c] ? 0.0 : kFar;
  const int n = std::max(width, height);
  std::vector<double> f(n), d(n), z(n + 1);
  std::vector<int> v(n);
  f.resize(height);
  d.resize(height);
  for (int i = 0; i < width; ++i) {
    for (int j = 0; j < height; ++j)
      f[j] = grid[static_cast<size_t>(j) * width + i];
    squaredDistance1d(f, d, v, z);
    for (int j = 0; j < height; ++j)
      grid[static_cast<size_t>(j) * width + i] = d[j];
  }
  f.resize(width);
  d.resize(width);
  for (int j = 0; j < height; ++j) {
    std::copy_n(grid.begin() + static_cast<ptrdiff_t>(j) * width, width,
                f.begin());
    squaredDistance1d(f, d, v, z);
    std::copy_n(d.begin(), width,
                grid.begin() + static_cast<ptrdiff_t>(j) * width);
  }
  return grid;
}

std::vector<float> metresFrom(const std::vector<double> &squared,
                              float cellSize, float cap) {
  std::vector<float> out(squared.size());
  for (size_t c = 0; c < squared.size(); ++c) {
    if (squared[c] >= kFar * 0.5) {
      out[c] = cap;
      continue;
    }
    // From this cell's centre to the other's edge.
    const float centres = static_cast<float>(std::sqrt(squared[c])) * cellSize;
    out[c] = std::clamp(centres - 0.5f * cellSize, 0.0f, cap);
  }
  return out;
}

// The grid, grown to take in the points given: what a planner works on.
struct Work {
  int width = 0, height = 0;
  float cellSize = 0.05f, originX = 0.0f, originZ = 0.0f;
  std::vector<int8_t> cells; // -1 / 0 / 100

  int index(int i, int j) const { return j * width + i; }
  bool inside(int i, int j) const {
    return i >= 0 && j >= 0 && i < width && j < height;
  }
  std::pair<int, int> cellOf(const PhVector2f &p) const {
    return {static_cast<int>(std::floor((p.x() - originX) / cellSize)),
            static_cast<int>(std::floor((p.y() - originZ) / cellSize))};
  }
  PhVector2f centre(int c) const {
    return {originX + (c % width + 0.5f) * cellSize,
            originZ + (c / width + 0.5f) * cellSize};
  }
};

Work grownGrid(const PhOccupancyGridFrame &grid,
               std::initializer_list<PhVector2f> points, float margin) {
  Work work;
  work.cellSize = grid.cellSize > 0.0f ? grid.cellSize : 0.05f;
  const float cs = work.cellSize;
  // The grid's bounds, in whole cells from its origin.
  int i0 = 0, j0 = 0, i1 = grid.width, j1 = grid.height;
  const int pad = static_cast<int>(std::ceil(margin / cs)) + 1;
  for (const PhVector2f &p : points) {
    const int i = static_cast<int>(std::floor((p.x() - grid.originX) / cs));
    const int j = static_cast<int>(std::floor((p.y() - grid.originZ) / cs));
    i0 = std::min(i0, i - pad);
    j0 = std::min(j0, j - pad);
    i1 = std::max(i1, i + pad + 1);
    j1 = std::max(j1, j + pad + 1);
  }
  work.width = i1 - i0;
  work.height = j1 - j0;
  work.originX = grid.originX + i0 * cs;
  work.originZ = grid.originZ + j0 * cs;
  work.cells.assign(static_cast<size_t>(work.width) * work.height, -1);
  for (int j = 0; j < grid.height; ++j)
    std::copy_n(grid.cells.begin() + static_cast<ptrdiff_t>(j) * grid.width,
                grid.width, work.cells.begin() + work.index(-i0, j - j0));
  return work;
}

} // namespace

std::vector<float> phObstacleDistance(const PhOccupancyGridFrame &grid,
                                      float cap, bool unknownBlocks) {
  if (grid.width <= 0 || grid.height <= 0 || grid.cells.empty())
    return {};
  std::vector<uint8_t> blocked(grid.cells.size());
  for (size_t c = 0; c < grid.cells.size(); ++c)
    blocked[c] = grid.cells[c] > 0 || (unknownBlocks && grid.cells[c] < 0);
  return metresFrom(squaredDistance(blocked, grid.width, grid.height),
                    grid.cellSize, cap);
}

PhPath phPlanPath(const PhOccupancyGridFrame &grid, const PhVector2f &from,
                  const PhVector2f &to, const PhPathOptions &options,
                  std::span<const PhVector2f> previous) {
  PhPath path;
  path.goal = to;
  const float radius = std::max(0.0f, options.radius);
  const float comfort = std::max(radius, options.comfort);
  const Work work = grownGrid(grid, {from, to}, comfort + options.goalReach);
  const float cs = work.cellSize;
  const size_t count = work.cells.size();

  std::vector<uint8_t> blocked(count);
  for (size_t c = 0; c < count; ++c)
    blocked[c] =
        work.cells[c] > 0 || (options.unknownBlocks && work.cells[c] < 0);
  const std::vector<float> distance = metresFrom(
      squaredDistance(blocked, work.width, work.height), cs, comfort);

  // Where the robot stands it may move, whatever is near: within its own
  // radius of where it is.
  const auto [si, sj] = work.cellOf(from);
  const int start = work.index(si, sj);
  const float escape = radius + cs;
  const auto passable = [&](int c) {
    if (blocked[c])
      return false;
    return distance[c] >= radius || (work.centre(c) - from).length() <= escape;
  };

  // The goal, out of the way.
  auto [gi, gj] = work.cellOf(to);
  int goal = work.index(gi, gj);
  if (!passable(goal)) {
    const int reach = static_cast<int>(std::ceil(options.goalReach / cs));
    float best = std::numeric_limits<float>::max();
    int found = -1;
    for (int dj = -reach; dj <= reach; ++dj)
      for (int di = -reach; di <= reach; ++di) {
        const int i = gi + di, j = gj + dj;
        if (!work.inside(i, j))
          continue;
        const int c = work.index(i, j);
        const float d = (work.centre(c) - to).length();
        if (d <= options.goalReach && d < best && passable(c)) {
          best = d;
          found = c;
        }
      }
    if (found < 0) {
      path.result = PhPathResult::GoalBlocked;
      return path;
    }
    goal = found;
    path.goal = work.centre(found);
  }

  // What a metre costs on each cell.
  std::vector<float> weight(count, 1.0f);
  for (size_t c = 0; c < count; ++c) {
    float w = 1.0f;
    if (distance[c] < comfort && comfort > radius) {
      const float t =
          std::clamp((comfort - distance[c]) / (comfort - radius), 0.0f, 1.0f);
      w += options.nearCost * t * t;
    }
    if (distance[c] < radius || blocked[c])
      w += 2.0f * options.nearCost; // leaving the cells under the robot
    if (work.cells[c] < 0)
      w *= std::max(1.0f, options.unknownCost);
    weight[c] = w;
  }
  // The way planned before, and the cells beside it, cheaper.
  const float keep = std::clamp(options.keepPath, 0.0f, 0.9f);
  if (keep > 0.0f && previous.size() >= 2) {
    std::vector<uint8_t> along(count, 0);
    for (size_t k = 0; k + 1 < previous.size(); ++k) {
      const PhVector2f a = previous[k], b = previous[k + 1];
      const int steps = std::max(
          1, static_cast<int>(std::ceil((b - a).length() / (0.5f * cs))));
      for (int s = 0; s <= steps; ++s) {
        const auto [i, j] =
            work.cellOf(a + (b - a) * (static_cast<float>(s) / steps));
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di)
            if (work.inside(i + di, j + dj))
              along[work.index(i + di, j + dj)] = 1;
      }
    }
    for (size_t c = 0; c < count; ++c)
      if (along[c])
        weight[c] *= 1.0f - keep;
  }
  // A metre costs at least this: the heuristic stays a lower bound.
  const float cheapest = previous.size() >= 2 ? 1.0f - keep : 1.0f;

  // A*, eight neighbours, no cutting a blocked corner.
  std::vector<float> cost(count, std::numeric_limits<float>::max());
  std::vector<int> parent(count, -1);
  std::vector<uint8_t> closed(count, 0);
  using Entry = std::pair<float, int>;
  std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
  const PhVector2f goalCentre = work.centre(goal);
  const auto heuristic = [&](int c) {
    return cheapest * (work.centre(c) - goalCentre).length();
  };
  cost[start] = 0.0f;
  open.push({heuristic(start), start});
  constexpr int kDi[8] = {1, -1, 0, 0, 1, 1, -1, -1};
  constexpr int kDj[8] = {0, 0, 1, -1, 1, -1, 1, -1};
  while (!open.empty()) {
    const int c = open.top().second;
    open.pop();
    if (closed[c])
      continue;
    closed[c] = 1;
    if (c == goal)
      break;
    const int i = c % work.width, j = c / work.width;
    for (int k = 0; k < 8; ++k) {
      const int ni = i + kDi[k], nj = j + kDj[k];
      if (!work.inside(ni, nj))
        continue;
      const int n = work.index(ni, nj);
      if (closed[n] || !passable(n))
        continue;
      const bool diagonal = k >= 4;
      if (diagonal &&
          (!passable(work.index(ni, j)) || !passable(work.index(i, nj))))
        continue;
      const float step = (diagonal ? std::numbers::sqrt2_v<float> : 1.0f) * cs *
                         0.5f * (weight[c] + weight[n]);
      if (cost[c] + step < cost[n]) {
        cost[n] = cost[c] + step;
        parent[n] = c;
        open.push({cost[n] + heuristic(n), n});
      }
    }
  }
  if (!closed[goal]) {
    path.result = PhPathResult::NoPath;
    return path;
  }

  std::vector<int> cells;
  for (int c = goal; c >= 0; c = parent[c])
    cells.push_back(c);
  std::reverse(cells.begin(), cells.end());

  // Straightened: from each corner, as far along as a straight line keeps
  // as far from anything as the cells it replaces did, each part of it
  // against the cells it passes instead of (a straight line would otherwise
  // cut back to the wall the way swung away from), and off unknown floor
  // they did not cross.
  const auto lineHolds = [&](size_t first, const PhVector2f &a, size_t last,
                             const PhVector2f &b) {
    const float length = (b - a).length();
    const int steps =
        std::max(1, static_cast<int>(std::ceil(length / (0.5f * cs))));
    for (int s = 0; s <= steps; ++s) {
      const float t = static_cast<float>(s) / steps;
      const auto [i, j] = work.cellOf(a + (b - a) * t);
      if (!work.inside(i, j))
        return false;
      const int c = work.index(i, j);
      if (!passable(c))
        return false;
      const size_t m =
          first + static_cast<size_t>(std::lround(t * float(last - first)));
      float least = comfort;
      bool known = true;
      for (size_t n = m > first ? m - 1 : m; n <= std::min(m + 1, last); ++n) {
        least = std::min(least, distance[cells[n]]);
        known = known && work.cells[cells[n]] >= 0;
      }
      if (distance[c] < least - cs)
        return false;
      if (known && work.cells[c] < 0)
        return false;
    }
    return true;
  };
  path.points.push_back(from);
  size_t anchor = 0;
  PhVector2f anchorPoint = from;
  const auto pointOf = [&](size_t k) {
    return k + 1 == cells.size() ? path.goal : work.centre(cells[k]);
  };
  while (anchor + 1 < cells.size()) {
    size_t next = anchor + 1;
    for (size_t k = anchor + 2; k < cells.size(); ++k) {
      if (!lineHolds(anchor, anchorPoint, k, pointOf(k)))
        break;
      next = k;
    }
    anchor = next;
    anchorPoint = pointOf(anchor);
    path.points.push_back(anchorPoint);
  }
  if (path.points.size() == 1)
    path.points.push_back(path.goal);
  for (size_t k = 1; k < path.points.size(); ++k)
    path.length += (path.points[k] - path.points[k - 1]).length();
  path.result = PhPathResult::Found;
  return path;
}

PhWalkCommand phFollowPath(const std::vector<PhVector2f> &path,
                           const PhVector2f &at, const PhVector2f &forward,
                           const PhFollowOptions &options) {
  PhWalkCommand command;
  if (path.empty())
    return command;
  const PhVector2f goal = path.back();

  // Where the robot is on the way: the nearest point of its segments.
  size_t segment = 0;
  float along = 0.0f; // on that segment, metres
  float nearest = std::numeric_limits<float>::max();
  for (size_t k = 0; k + 1 < path.size(); ++k) {
    const PhVector2f a = path[k], b = path[k + 1];
    const float length = (b - a).length();
    float t = 0.0f;
    if (length > 1e-6f)
      t = std::clamp((at - a).dot(b - a) / length, 0.0f, length);
    const PhVector2f p =
        length > 1e-6f ? PhVector2f(a + (b - a) * (t / length)) : a;
    const float d = (at - p).length();
    if (d < nearest) {
      nearest = d;
      segment = k;
      along = t;
    }
  }
  if (path.size() == 1)
    nearest = (at - goal).length();

  // What is left, and the point `lookahead` on.
  float remaining = 0.0f;
  PhVector2f aim = goal;
  float toGo = options.lookahead;
  bool aimed = false;
  for (size_t k = segment; k + 1 < path.size(); ++k) {
    const PhVector2f a = path[k], b = path[k + 1];
    const float length = (b - a).length();
    const float start = k == segment ? along : 0.0f;
    const float left = length - start;
    remaining += left;
    if (!aimed) {
      if (toGo <= left && length > 1e-6f) {
        aim = a + (b - a) * ((start + toGo) / length);
        aimed = true;
      } else {
        toGo -= left;
      }
    }
  }
  remaining = std::max(0.0f, remaining - std::max(0.0f, options.stopShort));
  command.remaining = remaining;

  const PhVector2f heading =
      forward.length() > 1e-6f ? forward.normalized() : PhVector2f(0.0f, 1.0f);
  // The robot's left on the floor: x right, z forward seen from above.
  const PhVector2f leftward(-heading.y(), heading.x());
  // Off the way, positive to the robot's left of it.
  command.offPath = nearest;

  const float toGoal =
      options.stopShort > 0.0f ? remaining : (goal - at).length();
  if (toGoal <= options.arrive) {
    command.arrived = true;
    command.remaining = toGoal;
    return command;
  }

  const PhVector2f d = aim - at;
  const float bearing = std::atan2(d.dot(leftward), d.dot(heading));
  if (options.face) {
    // Turning to the point, within faceOffset of the way it walks.
    float want = bearing;
    const PhVector2f f = options.faceAt - at;
    if (f.length() > 1e-3f) {
      const float toFace = std::atan2(f.dot(leftward), f.dot(heading));
      const float off =
          std::atan2(std::sin(toFace - bearing), std::cos(toFace - bearing));
      want = bearing + std::clamp(off, -options.faceOffset, options.faceOffset);
    }
    command.yaw =
        std::clamp(options.yawGain * want, -options.yawRate, options.yawRate);
    if (std::abs(bearing) > options.turnInPlace + options.faceOffset)
      return command;
    // The way's direction in its own frame, sideways no faster than
    // sideSpeed.
    const float left = std::max(remaining, toGoal);
    float speed = options.speed;
    if (options.slowDown > 0.0f)
      speed = std::min(speed, options.speed * left / options.slowDown);
    speed = std::max(speed, std::min(options.minSpeed, options.speed));
    const float across = std::abs(std::sin(bearing));
    if (across > 1e-3f)
      speed = std::min(speed, options.sideSpeed / across);
    command.forward = speed * std::cos(bearing);
    command.left = speed * std::sin(bearing);
    return command;
  }
  command.yaw =
      std::clamp(options.yawGain * bearing, -options.yawRate, options.yawRate);
  if (std::abs(bearing) > options.turnInPlace)
    return command;

  // Faster the straighter it faces the aim, slower near the end.
  const float left = std::max(remaining, toGoal);
  float speed = options.speed * std::max(0.0f, std::cos(bearing));
  if (options.slowDown > 0.0f)
    speed = std::min(speed, options.speed * left / options.slowDown);
  command.forward = std::max(speed, std::min(options.minSpeed, options.speed));

  if (options.sideGain > 0.0f && path.size() >= 2) {
    // Towards the way, sideways.
    const PhVector2f a = path[segment], b = path[segment + 1];
    const float length = (b - a).length();
    const PhVector2f onPath =
        length > 1e-6f ? PhVector2f(a + (b - a) * (along / length)) : a;
    command.left = options.sideGain * (onPath - at).dot(leftward);
  }
  return command;
}
