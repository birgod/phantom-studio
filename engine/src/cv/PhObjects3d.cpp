#include "cv/PhObjects3d.hpp"

#include "core/PhImage.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhSegmentation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <unordered_map>

namespace {

// 21 bits a coordinate, offset so negative cells pack too.
uint64_t cellKey(int64_t i, int64_t j, int64_t k) {
  constexpr int64_t kOffset = 1 << 20;
  constexpr uint64_t kMask = (1u << 21) - 1;
  return (static_cast<uint64_t>(i + kOffset) & kMask) << 42 |
         (static_cast<uint64_t>(j + kOffset) & kMask) << 21 |
         (static_cast<uint64_t>(k + kOffset) & kMask);
}

// Andrew's monotone chain, counter-clockwise.
std::vector<PhVector2f> hull(std::vector<PhVector2f> flat) {
  if (flat.size() < 3)
    return flat;
  std::ranges::sort(flat, [](const PhVector2f &a, const PhVector2f &b) {
    return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y());
  });
  const auto turn = [](const PhVector2f &o, const PhVector2f &a,
                       const PhVector2f &b) {
    return (a.x() - o.x()) * (b.y() - o.y()) -
           (a.y() - o.y()) * (b.x() - o.x());
  };
  std::vector<PhVector2f> out(2 * flat.size());
  size_t k = 0;
  for (size_t i = 0; i < flat.size(); ++i) {
    while (k >= 2 && turn(out[k - 2], out[k - 1], flat[i]) <= 0)
      --k;
    out[k++] = flat[i];
  }
  for (size_t i = flat.size() - 1, t = k + 1; i > 0; --i) {
    while (k >= t && turn(out[k - 2], out[k - 1], flat[i - 1]) <= 0)
      --k;
    out[k++] = flat[i - 1];
  }
  out.resize(k > 1 ? k - 1 : k);
  return out;
}

} // namespace

std::vector<std::vector<uint32_t>>
phClusterPoints(const std::vector<PhVector3f> &points, float cell,
                uint32_t minPoints) {
  std::vector<std::vector<uint32_t>> groups;
  if (points.empty() || cell <= 0.0f)
    return groups;
  std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
  const auto indexOf = [&](const PhVector3f &p) {
    return std::array<int64_t, 3>{
        static_cast<int64_t>(std::floor(p.x() / cell)),
        static_cast<int64_t>(std::floor(p.y() / cell)),
        static_cast<int64_t>(std::floor(p.z() / cell))};
  };
  for (uint32_t i = 0; i < points.size(); ++i) {
    const auto [x, y, z] = indexOf(points[i]);
    cells[cellKey(x, y, z)].push_back(i);
  }
  std::unordered_map<uint64_t, bool> visited;
  visited.reserve(cells.size());
  std::vector<std::array<int64_t, 3>> front;
  for (const auto &[start, members] : cells) {
    if (visited[start])
      continue;
    visited[start] = true;
    std::vector<uint32_t> group;
    front.assign(1, indexOf(points[members.front()]));
    while (!front.empty()) {
      const auto [x, y, z] = front.back();
      front.pop_back();
      const auto &here = cells[cellKey(x, y, z)];
      group.insert(group.end(), here.begin(), here.end());
      for (int64_t dx = -1; dx <= 1; ++dx)
        for (int64_t dy = -1; dy <= 1; ++dy)
          for (int64_t dz = -1; dz <= 1; ++dz) {
            const uint64_t next = cellKey(x + dx, y + dy, z + dz);
            if (!cells.contains(next))
              continue;
            bool &seen = visited[next];
            if (!seen) {
              seen = true;
              front.push_back({x + dx, y + dy, z + dz});
            }
          }
    }
    if (group.size() >= minPoints)
      groups.push_back(std::move(group));
  }
  // Biggest first, and the same order every time for groups of one size.
  for (auto &group : groups)
    std::ranges::sort(group);
  std::ranges::sort(groups, [](const auto &a, const auto &b) {
    return a.size() != b.size() ? a.size() > b.size() : a.front() < b.front();
  });
  return groups;
}

void phUprightBox(PhObject3d &object) {
  const auto &points = object.points;
  if (points.empty())
    return;
  float low = points.front().y(), high = low;
  std::vector<PhVector2f> flat;
  flat.reserve(points.size());
  for (const PhVector3f &p : points) {
    low = std::min(low, p.y());
    high = std::max(high, p.y());
    flat.emplace_back(p.x(), p.z());
  }
  const std::vector<PhVector2f> outline = hull(std::move(flat));
  // Along x by default (an outline too thin to have edges).
  PhVector2f along(1.0f, 0.0f);
  float best = std::numeric_limits<float>::max();
  float lowA = 0.0f, highA = 0.0f, lowB = 0.0f, highB = 0.0f;
  const auto measure = [&](const PhVector2f &a) {
    const PhVector2f b(-a.y(), a.x());
    float la = std::numeric_limits<float>::max(), ha = -la, lb = la, hb = -la;
    for (const PhVector2f &p : outline) {
      const float u = p.dot(a), v = p.dot(b);
      la = std::min(la, u);
      ha = std::max(ha, u);
      lb = std::min(lb, v);
      hb = std::max(hb, v);
    }
    if (const float area = (ha - la) * (hb - lb); area < best) {
      best = area;
      along = a;
      lowA = la;
      highA = ha;
      lowB = lb;
      highB = hb;
    }
  };
  measure(along);
  for (size_t i = 0; i < outline.size(); ++i) {
    const PhVector2f edge = outline[(i + 1) % outline.size()] - outline[i];
    if (edge.norm() > 1e-6f)
      measure(edge.normalized());
  }
  const PhVector2f across(-along.y(), along.x());
  const PhVector2f middle =
      along * (0.5f * (lowA + highA)) + across * (0.5f * (lowB + highB));
  object.centre = PhVector3f(middle.x(), 0.5f * (low + high), middle.y());
  object.size = PhVector3f(highA - lowA, high - low, highB - lowB);
  // The box's x is (cos, -sin) of its yaw on (x, z); either way along it is
  // the same box, so the yaw is kept within a half turn.
  float yaw = std::atan2(-along.y(), along.x());
  constexpr float kHalf = std::numbers::pi_v<float> / 2.0f;
  if (yaw > kHalf)
    yaw -= 2.0f * kHalf;
  else if (yaw <= -kHalf)
    yaw += 2.0f * kHalf;
  object.yaw = yaw;
}

std::optional<PhPlane> phFloorPlane(const std::vector<PhVector3f> &points,
                                    float tolerance, float share) {
  if (points.empty() || tolerance <= 0.0f)
    return std::nullopt;
  std::unordered_map<int64_t, size_t> bins;
  int64_t lowest = std::numeric_limits<int64_t>::max();
  int64_t highest = std::numeric_limits<int64_t>::min();
  for (const PhVector3f &p : points) {
    const auto bin = static_cast<int64_t>(std::floor(p.y() / tolerance));
    ++bins[bin];
    lowest = std::min(lowest, bin);
    highest = std::max(highest, bin);
  }
  // A surface may straddle two steps: each step counted with the one above.
  const auto needed = std::max<size_t>(
      static_cast<size_t>(share * static_cast<float>(points.size())), 3);
  std::optional<float> height;
  for (int64_t bin = lowest; bin <= highest && !height; ++bin) {
    const auto here = bins.find(bin);
    const auto above = bins.find(bin + 1);
    const size_t count = (here != bins.end() ? here->second : 0) +
                         (above != bins.end() ? above->second : 0);
    if (count >= needed && here != bins.end())
      height = (static_cast<float>(bin) + 1.0f) * tolerance;
  }
  if (!height)
    return std::nullopt;
  // The plane through what is near that height, as far as a lean of 15
  // degrees takes it across the points.
  std::vector<PhVector3f> near;
  for (const PhVector3f &p : points)
    if (std::abs(p.y() - *height) < 0.25f)
      near.push_back(p);
  const PhPlaneFit fit = phFitPlane(near, tolerance);
  if (!fit.found || fit.inliers < needed)
    return std::nullopt;
  PhPlane plane = fit.plane;
  if (plane.normal.y() < 0.0f) {
    plane.normal =
        PhVector3f(-plane.normal.x(), -plane.normal.y(), -plane.normal.z());
    plane.distance = -plane.distance;
  }
  if (plane.normal.y() < std::cos(15.0f * std::numbers::pi_v<float> / 180.0f))
    return std::nullopt;
  return plane;
}

PhDepthPoints phDepthPoints(const PhImage &depth,
                            const PhCameraIntrinsics &intrinsics,
                            const PhMatrix4f &cameraToLevel, int stride,
                            float farthest,
                            const PhSegmentation *segmentation) {
  PhDepthPoints out;
  if (depth.format() != PhPixelFormat::R32F || !intrinsics.isValid())
    return out;
  stride = std::max(stride, 1);
  const int w = depth.width(), h = depth.height();
  out.columns = (w + stride - 1) / stride;
  out.rows = (h + stride - 1) / stride;
  out.pointAt.assign(static_cast<size_t>(out.columns) * out.rows, -1);
  const auto *values = reinterpret_cast<const float *>(depth.data());
  const Eigen::Matrix4f m = cameraToLevel.toEigen();
  out.origin = PhVector3f(m(0, 3), m(1, 3), m(2, 3));
  // The intrinsics may be of another size than the depth picture.
  const float scaleX = static_cast<float>(intrinsics.width) / w;
  const float scaleY = static_cast<float>(intrinsics.height) / h;
  const bool masked =
      segmentation && segmentation->width > 0 && segmentation->height > 0 &&
      segmentation->at.size() ==
          static_cast<size_t>(segmentation->width) * segmentation->height;
  const auto segmentAt = [&](int x, int y) {
    const int sx = x * segmentation->width / w;
    const int sy = y * segmentation->height / h;
    const int here = segmentation->segmentAt(sx, sy);
    // On its edge (a neighbour in another): the mask may have bled there.
    if (here < 0 || segmentation->segmentAt(sx - 1, sy) != here ||
        segmentation->segmentAt(sx + 1, sy) != here ||
        segmentation->segmentAt(sx, sy - 1) != here ||
        segmentation->segmentAt(sx, sy + 1) != here)
      return -1;
    return here;
  };
  for (int row = 0; row < out.rows; ++row)
    for (int column = 0; column < out.columns; ++column) {
      const int x = column * stride, y = row * stride;
      const float z = values[static_cast<size_t>(y) * w + x];
      if (!(z > 0.0f) || (farthest > 0.0f && z > farthest))
        continue;
      const PhVector3f optical = intrinsics.deproject(
          (x + 0.5f) * scaleX - 0.5f, (y + 0.5f) * scaleY - 0.5f, z);
      const Eigen::Vector4f p =
          m * Eigen::Vector4f(optical.x(), -optical.y(), optical.z(), 1.0f);
      out.pointAt[static_cast<size_t>(row) * out.columns + column] =
          static_cast<int32_t>(out.points.size());
      out.points.emplace_back(p.x(), p.y(), p.z());
      out.segments.push_back(masked ? segmentAt(x, y) : -1);
    }
  return out;
}

namespace {

int32_t rootOf(std::vector<int32_t> &parent, int32_t i) {
  while (parent[i] != i) {
    parent[i] = parent[parent[i]];
    i = parent[i];
  }
  return i;
}

// The pieces of the points `group` gives the same number (-2: none), joined
// where they are neighbours on the grid and one surface: not a jump in depth.
std::vector<std::vector<uint32_t>> piecesOf(const PhDepthPoints &seen,
                                            const std::vector<int32_t> &group,
                                            float jumpAngle,
                                            float joinDistance) {
  const size_t n = seen.points.size();
  std::vector<int32_t> parent(n);
  for (size_t i = 0; i < n; ++i)
    parent[i] = static_cast<int32_t>(i);
  const Eigen::Vector3f origin = seen.origin.toEigen();
  const float least = std::sin(jumpAngle * std::numbers::pi_v<float> / 180.0f);
  const auto oneSurface = [&](int32_t i, int32_t j) {
    const Eigen::Vector3f a = seen.points[i].toEigen() - origin;
    const Eigen::Vector3f b = seen.points[j].toEigen() - origin;
    const Eigen::Vector3f &far = a.squaredNorm() >= b.squaredNorm() ? a : b;
    const Eigen::Vector3f &near = &far == &a ? b : a;
    // The angle at the far point between its ray back to the camera and the
    // line to the near one: small is a jump, along the ray.
    const Eigen::Vector3f back = -far.normalized();
    const Eigen::Vector3f across = near - far;
    const float length = across.norm();
    if (length < joinDistance)
      return true;
    return back.cross(across).norm() / length > least;
  };
  for (int row = 0; row < seen.rows; ++row)
    for (int column = 0; column < seen.columns; ++column) {
      const int32_t i =
          seen.pointAt[static_cast<size_t>(row) * seen.columns + column];
      if (i < 0 || group[i] == -2)
        continue;
      // Right, down, and both down diagonals: each pair once.
      for (const auto [dc, dr] : {std::pair{1, 0}, {0, 1}, {1, 1}, {-1, 1}}) {
        const int c = column + dc, r = row + dr;
        if (c < 0 || c >= seen.columns || r >= seen.rows)
          continue;
        const int32_t j =
            seen.pointAt[static_cast<size_t>(r) * seen.columns + c];
        if (j < 0 || group[j] != group[i] || !oneSurface(i, j))
          continue;
        parent[rootOf(parent, i)] = rootOf(parent, j);
      }
    }
  std::unordered_map<int32_t, std::vector<uint32_t>> pieces;
  for (size_t i = 0; i < n; ++i)
    if (group[i] != -2)
      pieces[rootOf(parent, static_cast<int32_t>(i))].push_back(
          static_cast<uint32_t>(i));
  std::vector<std::vector<uint32_t>> out;
  out.reserve(pieces.size());
  for (auto &[root, members] : pieces)
    out.push_back(std::move(members));
  // Biggest first, the same order every time.
  std::ranges::sort(out, [](const auto &a, const auto &b) {
    return a.size() != b.size() ? a.size() > b.size() : a.front() < b.front();
  });
  return out;
}

} // namespace

std::vector<PhObject3d> phFindObjects3d(const PhDepthPoints &seen,
                                        const PhSegmentation *segmentation,
                                        bool apart,
                                        const std::optional<PhPlane> &floor,
                                        const PhObjects3dOptions &options) {
  std::vector<PhObject3d> objects;
  const size_t n = std::min(seen.points.size(), seen.segments.size());
  // Above the floor's plane by more than the margin.
  const auto standing = [&](const PhVector3f &p) {
    return !floor ||
           floor->normal.dot(p) - floor->distance > options.floorMargin;
  };
  const auto segmentCount =
      static_cast<int32_t>(segmentation ? segmentation->segments.size() : 0);
  // -2 is left out (the floor), -1 no segment, else the segment.
  std::vector<int32_t> group(seen.points.size(), -2);
  for (size_t i = 0; i < n; ++i)
    if (standing(seen.points[i]))
      group[i] = seen.segments[i] < segmentCount ? seen.segments[i] : -1;
  const auto tooSmall = [&](const PhObject3d &object) {
    return std::max({object.size.x(), object.size.y(), object.size.z()}) <
           options.smallest;
  };
  const auto make = [&](const std::vector<uint32_t> &piece, int label,
                        float score) {
    PhObject3d object;
    object.label = label;
    object.score = score;
    object.points.reserve(piece.size());
    for (const uint32_t i : piece)
      object.points.push_back(seen.points[i]);
    phUprightBox(object);
    return object;
  };

  // The named first: what a segment's pieces leave over (its mask's bleed)
  // is the unnamed things' again.
  std::vector<char> taken(segmentCount, 0);
  for (const auto &piece :
       piecesOf(seen, group, options.jumpAngle, options.joinDistance)) {
    const int32_t s = group[piece.front()];
    if (s < 0)
      continue;
    PhObject3d object;
    if (piece.size() >= options.minPoints && (apart || !taken[s])) {
      const PhSegment &segment = segmentation->segments[s];
      object = make(piece, segment.label, segment.score);
    }
    if (!object.points.empty() && !tooSmall(object)) {
      taken[s] = 1;
      objects.push_back(std::move(object));
      for (const uint32_t i : piece)
        group[i] = -2;
    } else {
      for (const uint32_t i : piece)
        group[i] = -1;
    }
  }
  if (options.unnamed) {
    for (size_t i = 0; i < group.size(); ++i)
      if (group[i] >= 0)
        group[i] = -2;
    for (const auto &piece :
         piecesOf(seen, group, options.jumpAngle, options.joinDistance)) {
      if (piece.size() < options.minPoints)
        break;
      PhObject3d object = make(piece, -1, 0.0f);
      if (tooSmall(object))
        continue;
      if (options.largest > 0.0f &&
          std::max({object.size.x(), object.size.y(), object.size.z()}) >
              options.largest)
        continue;
      objects.push_back(std::move(object));
    }
  }
  std::ranges::stable_sort(objects, std::greater{},
                           [](const PhObject3d &o) { return o.points.size(); });
  return objects;
}

std::vector<PhTrackedObject>
PhStandingObjects::update(const std::vector<PhObject3d> &things,
                          const std::vector<std::string> &names) {
  std::vector<PhTrackedObject> before = std::move(_last);
  _last.clear();
  for (const PhObject3d &thing : things) {
    PhTrackedObject object;
    object.label = phClassName(names, thing.label);
    object.score = thing.score;
    object.yaw = thing.yaw;
    object.width = thing.size.x();
    object.height = thing.size.y();
    object.depth = thing.size.z();
    object.position =
        PhVector3f(thing.centre.x(), thing.centre.y() - 0.5f * thing.size.y(),
                   thing.centre.z());
    const float reach =
        std::max(0.5f, 0.5f * std::max(object.width, object.depth));
    const auto distance = [&](const PhTrackedObject &old) {
      return old.label != object.label || old.id == 0
                 ? std::numeric_limits<float>::max()
                 : (old.position.toEigen() - object.position.toEigen()).norm();
    };
    const auto same = std::ranges::min_element(before, {}, distance);
    if (same != before.end() && distance(*same) < reach) {
      object.id = same->id;
      object.age = same->age;
      same->id = 0; // taken
    } else {
      object.id = _next++;
    }
    _last.push_back(object);
  }
  return _last;
}

void PhStandingObjects::clear() {
  _last.clear();
  _next = 1;
}
