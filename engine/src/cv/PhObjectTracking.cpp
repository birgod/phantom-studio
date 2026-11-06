#include "PhObjectTracking.hpp"
#include "PhCalibrationSolve.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <unordered_map>

namespace {

// Metres a second by which what has not been seen may be off from where it was
// expected, which grows the further it has gone unseen: it may have slowed, and
// what it was doing when it went behind something was half hidden already.
constexpr float kUnseenDrift = 1.0f;

// For each row the column that gives the smallest total, with at least as many
// columns as rows (the Hungarian algorithm, with potentials).
std::vector<int>
cheapestAssignment(const std::vector<std::vector<float>> &cost) {
  const int rows = static_cast<int>(cost.size());
  const int columns = rows ? static_cast<int>(cost[0].size()) : 0;
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  std::vector<float> u(static_cast<size_t>(rows) + 1, 0.0f);
  std::vector<float> v(static_cast<size_t>(columns) + 1, 0.0f);
  std::vector<int> rowOf(static_cast<size_t>(columns) + 1, 0);
  std::vector<int> way(static_cast<size_t>(columns) + 1, 0);
  for (int row = 1; row <= rows; ++row) {
    rowOf[0] = row;
    int column = 0;
    std::vector<float> least(static_cast<size_t>(columns) + 1, kInfinity);
    std::vector<char> used(static_cast<size_t>(columns) + 1, 0);
    do {
      used[column] = 1;
      const int current = rowOf[column];
      float delta = kInfinity;
      int next = 0;
      for (int j = 1; j <= columns; ++j) {
        if (used[j])
          continue;
        const float reduced = cost[current - 1][j - 1] - u[current] - v[j];
        if (reduced < least[j]) {
          least[j] = reduced;
          way[j] = column;
        }
        if (least[j] < delta) {
          delta = least[j];
          next = j;
        }
      }
      for (int j = 0; j <= columns; ++j) {
        if (used[j]) {
          u[rowOf[j]] += delta;
          v[j] -= delta;
        } else {
          least[j] -= delta;
        }
      }
      column = next;
    } while (rowOf[column] != 0);
    do {
      const int previous = way[column];
      rowOf[column] = rowOf[previous];
      column = previous;
    } while (column != 0);
  }
  std::vector<int> columnOf(static_cast<size_t>(rows), -1);
  for (int j = 1; j <= columns; ++j)
    if (rowOf[j] > 0)
      columnOf[rowOf[j] - 1] = j - 1;
  return columnOf;
}

int64_t cellKey(int x, int y) {
  return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(y);
}

} // namespace

void phPlaceScan(const PhLaserScanFrame &scan, const PhScanPlacement &placement,
                 std::span<const float> background, float margin,
                 std::vector<PhVector2f> &into,
                 std::vector<PhVector2f> *droppedInto) {
  const float yaw = placement.yaw * std::numbers::pi_v<float> / 180.0f;
  const float c = std::cos(yaw);
  const float s = std::sin(yaw);
  const float furthest = scan.maxRange > 0.0f
                             ? scan.maxRange
                             : std::numeric_limits<float>::infinity();
  for (size_t i = 0; i < scan.ranges.size(); ++i) {
    const float range = scan.ranges[i];
    if (!(range > 0.0f) || range < scan.minRange || range > furthest)
      continue;
    const float angle =
        scan.angleMin + scan.angleIncrement * static_cast<float>(i);
    const float forward = range * std::cos(angle);
    const float left =
        (placement.flipped ? -1.0f : 1.0f) * range * std::sin(angle);
    // Scene axes: x right, z forward, then the turn a node has about y.
    const PhVector2f point(placement.x + (-left) * c + forward * s,
                           placement.z + left * s + forward * c);
    if (i < background.size() && background[i] > 0.0f &&
        range >= background[i] - margin) {
      if (droppedInto)
        droppedInto->push_back(point);
      continue;
    }
    into.push_back(point);
  }
}

std::vector<float>
phLearnScanBackground(std::span<const std::vector<float>> scans) {
  if (scans.empty())
    return {};
  const size_t beams = scans.front().size();
  std::vector<float> nearest(beams, 0.0f);
  for (const std::vector<float> &scan : scans) {
    if (scan.size() != beams)
      continue;
    for (size_t i = 0; i < beams; ++i)
      if (scan[i] > 0.0f && (nearest[i] == 0.0f || scan[i] < nearest[i]))
        nearest[i] = scan[i];
  }
  std::vector<float> widened = nearest;
  for (size_t i = 0; i < beams; ++i)
    for (const size_t j : {i > 0 ? i - 1 : i, i + 1 < beams ? i + 1 : i})
      if (nearest[j] > 0.0f && (widened[i] == 0.0f || nearest[j] < widened[i]))
        widened[i] = nearest[j];
  return widened;
}

std::vector<PhPointGroup> phGroupPoints(std::span<const PhVector2f> points,
                                        float distance, int fewest) {
  std::vector<PhPointGroup> groups;
  if (points.empty() || !(distance > 0.0f))
    return groups;
  const float reach = distance * distance;
  std::unordered_map<int64_t, std::vector<int>> cells;
  cells.reserve(points.size());
  const auto cellOf = [&](float value) {
    return static_cast<int>(std::floor(value / distance));
  };
  for (size_t i = 0; i < points.size(); ++i)
    cells[cellKey(cellOf(points[i].x()), cellOf(points[i].y()))].push_back(
        static_cast<int>(i));

  std::vector<int> around;
  const auto within = [&](int index) {
    around.clear();
    const PhVector2f &p = points[static_cast<size_t>(index)];
    const int cx = cellOf(p.x());
    const int cy = cellOf(p.y());
    for (int x = cx - 1; x <= cx + 1; ++x)
      for (int y = cy - 1; y <= cy + 1; ++y) {
        const auto found = cells.find(cellKey(x, y));
        if (found == cells.end())
          continue;
        for (const int other : found->second) {
          const PhVector2f &q = points[static_cast<size_t>(other)];
          const float dx = q.x() - p.x();
          const float dy = q.y() - p.y();
          if (dx * dx + dy * dy <= reach)
            around.push_back(other);
        }
      }
  };

  constexpr int kUnvisited = -1;
  constexpr int kNoise = -2;
  std::vector<int> label(points.size(), kUnvisited);
  std::vector<int> frontier;
  int count = 0;
  for (size_t seed = 0; seed < points.size(); ++seed) {
    if (label[seed] != kUnvisited)
      continue;
    within(static_cast<int>(seed));
    if (static_cast<int>(around.size()) < fewest) {
      label[seed] = kNoise;
      continue;
    }
    const int group = count++;
    label[seed] = group;
    frontier = around;
    while (!frontier.empty()) {
      const int index = frontier.back();
      frontier.pop_back();
      int &mark = label[static_cast<size_t>(index)];
      if (mark == kNoise)
        mark = group; // on the edge of the group, and going no further
      if (mark != kUnvisited)
        continue;
      mark = group;
      within(index);
      if (static_cast<int>(around.size()) >= fewest)
        frontier.insert(frontier.end(), around.begin(), around.end());
    }
  }

  groups.resize(static_cast<size_t>(count));
  std::vector<PhVector2f> sums(static_cast<size_t>(count),
                               PhVector2f(0.0f, 0.0f));
  for (size_t i = 0; i < points.size(); ++i) {
    if (label[i] < 0)
      continue;
    PhPointGroup &group = groups[static_cast<size_t>(label[i])];
    const PhVector2f &p = points[i];
    if (group.points == 0) {
      group.min = p;
      group.max = p;
    } else {
      group.min = PhVector2f(std::min(group.min.x(), p.x()),
                             std::min(group.min.y(), p.y()));
      group.max = PhVector2f(std::max(group.max.x(), p.x()),
                             std::max(group.max.y(), p.y()));
    }
    PhVector2f &sum = sums[static_cast<size_t>(label[i])];
    sum = PhVector2f(sum.x() + p.x(), sum.y() + p.y());
    ++group.points;
  }
  for (size_t g = 0; g < groups.size(); ++g)
    groups[g].centre = PhVector2f(sums[g].x() / groups[g].points,
                                  sums[g].y() / groups[g].points);
  return groups;
}

void PhObjectTracker::predict(Track &track, float dt) const {
  const float q = options.manoeuvre * options.manoeuvre;
  const float dt2 = dt * dt;
  for (Axis *axis : {&track.x, &track.z}) {
    axis->position += axis->velocity * dt;
    const float p00 = axis->p00 + dt * (2.0f * axis->p01 + dt * axis->p11) +
                      q * dt2 * dt2 / 4.0f;
    const float p01 = axis->p01 + dt * axis->p11 + q * dt2 * dt / 2.0f;
    axis->p00 = p00;
    axis->p01 = p01;
    axis->p11 += q * dt2;
  }
}

void PhObjectTracker::correct(Track &track, const PhPointGroup &group) const {
  const float r = options.measurementNoise * options.measurementNoise;
  const auto update = [r](Axis &axis, float measured) {
    const float innovation = measured - axis.position;
    const float s = axis.p00 + r;
    const float k0 = axis.p00 / s;
    const float k1 = axis.p01 / s;
    axis.position += k0 * innovation;
    axis.velocity += k1 * innovation;
    const float p00 = (1.0f - k0) * axis.p00;
    const float p01 = (1.0f - k0) * axis.p01;
    axis.p11 -= k1 * axis.p01;
    axis.p00 = p00;
    axis.p01 = p01;
  };
  update(track.x, group.centre.x());
  update(track.z, group.centre.y());
  track.width = group.max.x() - group.min.x();
  track.depth = group.max.y() - group.min.y();
  track.height = group.height;
}

void PhObjectTracker::match(std::vector<Track *> &tracks,
                            std::span<const PhPointGroup> groups,
                            std::vector<char> &taken,
                            std::vector<char> &matched) {
  std::vector<int> free;
  for (size_t g = 0; g < groups.size(); ++g)
    if (!taken[g])
      free.push_back(static_cast<int>(g));
  if (tracks.empty() || free.empty())
    return;

  // The whole assignment at once: taking each in turn gives the first one the
  // nearest, and leaves the next with what is left, which is how two people
  // passing come out having swapped. Too far is dear rather than forbidden, so
  // that nothing is left out for the sake of something that could not have it.
  const float tooFar = 100000.0f;
  const bool byTrack = tracks.size() <= free.size();
  const size_t rows = byTrack ? tracks.size() : free.size();
  const size_t columns = byTrack ? free.size() : tracks.size();
  std::vector<std::vector<float>> cost(rows, std::vector<float>(columns));
  const auto distance = [&](const Track &track, const PhPointGroup &group) {
    return std::hypot(track.x.position - group.centre.x(),
                      track.z.position - group.centre.y());
  };
  for (size_t r = 0; r < rows; ++r)
    for (size_t c = 0; c < columns; ++c) {
      const Track &track = *tracks[byTrack ? r : c];
      const PhPointGroup &group =
          groups[static_cast<size_t>(free[byTrack ? c : r])];
      const float d = distance(track, group);
      const float reach = options.trackDistance + kUnseenDrift * track.missing;
      cost[r][c] = d <= reach ? d : tooFar;
    }
  const std::vector<int> assigned = cheapestAssignment(cost);
  for (size_t r = 0; r < rows; ++r) {
    const int c = assigned[r];
    if (c < 0 || cost[r][static_cast<size_t>(c)] >= tooFar)
      continue;
    Track &track = *tracks[byTrack ? r : static_cast<size_t>(c)];
    const int g = free[byTrack ? static_cast<size_t>(c) : r];
    correct(track, groups[static_cast<size_t>(g)]);
    track.missing = 0.0f;
    ++track.sightings;
    taken[static_cast<size_t>(g)] = 1;
    _groupIds[static_cast<size_t>(g)] = track.id;
    matched[static_cast<size_t>(&track - _tracks.data())] = 1;
  }
}

const std::vector<PhTrackedObject> &
PhObjectTracker::update(std::span<const PhPointGroup> groups, float dt) {
  dt = std::clamp(dt, 0.0f, 1.0f);
  for (Track &track : _tracks) {
    predict(track, dt);
    track.age += dt;
    track.missing += dt;
  }

  // Those already believed in first: something new should not take the group
  // that is someone coming back into view.
  std::vector<char> taken(groups.size(), 0);
  std::vector<char> matched(_tracks.size(), 0);
  _groupIds.assign(groups.size(), 0);
  std::vector<Track *> confirmed, tentative;
  for (Track &track : _tracks)
    (track.confirmed ? confirmed : tentative).push_back(&track);
  match(confirmed, groups, taken, matched);
  match(tentative, groups, taken, matched);

  for (size_t t = 0; t < _tracks.size(); ++t) {
    Track &track = _tracks[t];
    // Hidden, it carries on as it was going: people passing behind something
    // do.
    if (matched[t] && !track.confirmed && track.age >= options.appearTime)
      track.confirmed = true;
    const float speed = std::hypot(track.x.velocity, track.z.velocity);
    track.stillFor = speed < options.stopSpeed ? track.stillFor + dt : 0.0f;
  }
  std::erase_if(_tracks, [&](const Track &track) {
    return track.missing >
           (track.confirmed ? options.lostTime : options.appearTime);
  });

  const float r = options.measurementNoise * options.measurementNoise;
  for (size_t g = 0; g < groups.size(); ++g) {
    if (taken[g])
      continue;
    Track track;
    track.id = _nextId++;
    const auto start = [r](Axis &axis, float position) {
      axis.position = position;
      axis.p00 = r;
      axis.p11 = 4.0f;
    };
    start(track.x, groups[g].centre.x());
    start(track.z, groups[g].centre.y());
    track.width = groups[g].max.x() - groups[g].min.x();
    track.depth = groups[g].max.y() - groups[g].min.y();
    track.height = groups[g].height;
    track.sightings = 1;
    _groupIds[g] = track.id;
    _tracks.push_back(track);
  }

  _published.clear();
  for (const Track &track : _tracks) {
    if (!track.confirmed)
      continue;
    PhTrackedObject object;
    object.id = track.id;
    object.position = PhVector3f(track.x.position, 0.0f, track.z.position);
    object.velocity = PhVector3f(track.x.velocity, 0.0f, track.z.velocity);
    object.width = track.width;
    object.depth = track.depth;
    object.height = track.height;
    object.seen = track.missing <= 0.0f;
    object.age = track.age;
    object.motion = track.stillFor >= options.stopTime ? PhObjectMotion::Stopped
                    : track.stillFor >= options.settleTime
                        ? PhObjectMotion::Settling
                        : PhObjectMotion::Moving;
    _published.push_back(object);
  }
  std::ranges::sort(_published, {}, &PhTrackedObject::id);
  return _published;
}

void PhObjectTracker::reset() {
  _tracks.clear();
  _published.clear();
  _groupIds.clear();
}

// ── Point clouds over a floor ──────────────────────────────────────────────

namespace {

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;

} // namespace

PhMatrix4f phFloorFromDevice(const PhFloorPlacement &placement) {
  const float cy = std::cos(placement.yaw * kDegrees);
  const float sy = std::sin(placement.yaw * kDegrees);
  const float ct = std::cos(placement.tilt * kDegrees);
  const float st = std::sin(placement.tilt * kDegrees);
  const float cr = std::cos(placement.roll * kDegrees);
  const float sr = std::sin(placement.roll * kDegrees);
  // Optical to y up, rolled about z (its right side up), pitched down about x,
  // turned about y: x' = x cos + z sin, as a node turns.
  const Eigen::Matrix3f up = Eigen::Vector3f(1.0f, -1.0f, 1.0f).asDiagonal();
  Eigen::Matrix3f roll;
  roll << cr, -sr, 0.0f, sr, cr, 0.0f, 0.0f, 0.0f, 1.0f;
  Eigen::Matrix3f tilt;
  tilt << 1.0f, 0.0f, 0.0f, 0.0f, ct, -st, 0.0f, st, ct;
  Eigen::Matrix3f yaw;
  yaw << cy, 0.0f, sy, 0.0f, 1.0f, 0.0f, -sy, 0.0f, cy;
  const Eigen::Matrix3f turn = yaw * tilt * roll * up;
  PhMatrix4f m = PhMatrix4f::Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      m(r, c) = turn(r, c);
  m(0, 3) = placement.x;
  m(1, 3) = placement.height;
  m(2, 3) = placement.z;
  return m;
}

PhFloorFit phFindFloor(std::span<const PhVector3f> points,
                       const PhFloorPlacement &given, float tolerance) {
  PhFloorFit fit;
  fit.placement = given;
  // y up, so that "above" means what it says below.
  std::vector<PhVector3f> upright;
  upright.reserve(points.size());
  for (const PhVector3f &p : points)
    if (std::isfinite(p.x()) && std::isfinite(p.y()) && std::isfinite(p.z()))
      upright.emplace_back(p.x(), -p.y(), p.z());
  const PhPlaneFit plane = phFitPlane(upright, tolerance);
  if (!plane.found)
    return fit;
  // The side the device is on is up: the floor is below it.
  PhVector3f normal = plane.plane.normal;
  float distance = plane.plane.distance;
  if (distance > 0.0f) {
    normal = PhVector3f(-normal.x(), -normal.y(), -normal.z());
    distance = -distance;
  }
  // Rolled then tilted, the floor's normal is straight up: in the device's
  // (upright) frame it is (cos t sin r, cos t cos r, -sin t).
  const float n = std::sqrt(normal.x() * normal.x() + normal.y() * normal.y() +
                            normal.z() * normal.z());
  if (!(n > 0.0f))
    return fit;
  const float nz = std::clamp(normal.z() / n, -1.0f, 1.0f);
  fit.placement.tilt = std::asin(-nz) / kDegrees;
  fit.placement.roll = std::atan2(normal.x(), normal.y()) / kDegrees;
  fit.placement.height = -distance / n;
  fit.inliers = plane.inliers;
  fit.rms = plane.rms;
  fit.found = true;
  return fit;
}

PhFloorGrid::PhFloorGrid(float cellSize)
    : _cellSize(std::max(cellSize, 0.001f)) {}

int PhFloorGrid::cellOf(float metres) const {
  return static_cast<int>(std::floor(metres / _cellSize));
}

int64_t PhFloorGrid::key(int x, int z) { return cellKey(x, z); }

void PhFloorGrid::clear() { _cells.clear(); }

void PhFloorGrid::add(const PhVector3f &point) {
  const int x = cellOf(point.x());
  const int z = cellOf(point.z());
  Cell &cell = _cells[cellKey(x, z)];
  if (cell.points == 0) {
    cell.x = x;
    cell.z = z;
    cell.top = point.y();
    cell.min = cell.max = PhVector2f(point.x(), point.z());
  } else {
    cell.top = std::max(cell.top, point.y());
    cell.min = PhVector2f(std::min(cell.min.x(), point.x()),
                          std::min(cell.min.y(), point.z()));
    cell.max = PhVector2f(std::max(cell.max.x(), point.x()),
                          std::max(cell.max.y(), point.z()));
  }
  cell.sumX += point.x();
  cell.sumZ += point.z();
  ++cell.points;
}

const PhFloorGrid::Cell *PhFloorGrid::find(int x, int z) const {
  const auto found = _cells.find(cellKey(x, z));
  return found == _cells.end() ? nullptr : &found->second;
}

void PhFloorBackground::clear() {
  _tops.clear();
  _cellSize = 0.0f;
}

void PhFloorBackground::learn(std::span<const PhFloorGrid> grids) {
  clear();
  if (grids.empty())
    return;
  _cellSize = grids.front().cellSize();
  std::unordered_map<int64_t, float> highest;
  for (const PhFloorGrid &grid : grids) {
    if (grid.cellSize() != _cellSize)
      continue;
    for (const auto &[key, cell] : grid.cells()) {
      const auto [at, added] = highest.emplace(key, cell.top);
      if (!added)
        at->second = std::max(at->second, cell.top);
    }
  }
  for (const auto &[key, top] : highest) {
    const int x = static_cast<int>(key >> 32);
    const int z = static_cast<int>(static_cast<uint32_t>(key));
    for (int dx = -1; dx <= 1; ++dx)
      for (int dz = -1; dz <= 1; ++dz) {
        const auto [at, added] = _tops.emplace(cellKey(x + dx, z + dz), top);
        if (!added)
          at->second = std::max(at->second, top);
      }
  }
}

bool PhFloorBackground::covers(const PhVector3f &point, float margin) const {
  if (_tops.empty())
    return false;
  const int x = static_cast<int>(std::floor(point.x() / _cellSize));
  const int z = static_cast<int>(std::floor(point.z() / _cellSize));
  const auto found = _tops.find(cellKey(x, z));
  return found != _tops.end() && point.y() <= found->second + margin;
}

std::vector<float> PhFloorBackground::save() const {
  if (_tops.empty())
    return {};
  std::vector<std::pair<int64_t, float>> sorted(_tops.begin(), _tops.end());
  std::ranges::sort(sorted);
  std::vector<float> saved;
  saved.reserve(1 + sorted.size() * 3);
  saved.push_back(_cellSize);
  for (const auto &[key, top] : sorted) {
    saved.push_back(static_cast<float>(static_cast<int>(key >> 32)));
    saved.push_back(
        static_cast<float>(static_cast<int>(static_cast<uint32_t>(key))));
    saved.push_back(top);
  }
  return saved;
}

void PhFloorBackground::load(std::span<const float> saved) {
  clear();
  if (saved.empty() || !(saved[0] > 0.0f))
    return;
  _cellSize = saved[0];
  for (size_t i = 1; i + 2 < saved.size(); i += 3)
    _tops[cellKey(static_cast<int>(saved[i]), static_cast<int>(saved[i + 1]))] =
        saved[i + 2];
}

std::vector<PhPointGroup>
phGroupCells(const PhFloorGrid &grid, float distance, int fewest,
             std::unordered_map<int64_t, int> *groupOfCell) {
  std::vector<PhPointGroup> groups;
  if (groupOfCell)
    groupOfCell->clear();
  const float size = grid.cellSize();
  const int reach = std::max(1, static_cast<int>(std::ceil(distance / size)));
  const float reachSquared = (distance / size) * (distance / size);

  std::unordered_map<int64_t, int> label;
  label.reserve(grid.cells().size());
  for (const auto &[key, cell] : grid.cells())
    if (cell.points >= fewest)
      label.emplace(key, -1);

  std::vector<int64_t> frontier;
  for (const auto &[key, cell] : grid.cells()) {
    const auto start = label.find(key);
    if (start == label.end() || start->second >= 0)
      continue;
    const int group = static_cast<int>(groups.size());
    PhPointGroup summary;
    double sumX = 0.0, sumZ = 0.0;
    int covered = 0;
    start->second = group;
    frontier.assign(1, key);
    while (!frontier.empty()) {
      const int64_t at = frontier.back();
      frontier.pop_back();
      const PhFloorGrid::Cell &c = grid.cells().at(at);
      if (summary.points == 0) {
        summary.min = c.min;
        summary.max = c.max;
        summary.height = c.top;
      } else {
        summary.min = PhVector2f(std::min(summary.min.x(), c.min.x()),
                                 std::min(summary.min.y(), c.min.y()));
        summary.max = PhVector2f(std::max(summary.max.x(), c.max.x()),
                                 std::max(summary.max.y(), c.max.y()));
        summary.height = std::max(summary.height, c.top);
      }
      summary.points += c.points;
      sumX += c.sumX / c.points;
      sumZ += c.sumZ / c.points;
      ++covered;
      for (int dx = -reach; dx <= reach; ++dx)
        for (int dz = -reach; dz <= reach; ++dz) {
          if (static_cast<float>(dx * dx + dz * dz) > reachSquared &&
              (std::abs(dx) > 1 || std::abs(dz) > 1))
            continue;
          const auto next = label.find(cellKey(c.x + dx, c.z + dz));
          if (next == label.end() || next->second >= 0)
            continue;
          next->second = group;
          frontier.push_back(next->first);
        }
    }
    summary.centre = PhVector2f(static_cast<float>(sumX / covered),
                                static_cast<float>(sumZ / covered));
    groups.push_back(summary);
  }
  if (groupOfCell)
    *groupOfCell = std::move(label);
  return groups;
}
