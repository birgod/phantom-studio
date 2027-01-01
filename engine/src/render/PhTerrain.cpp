#include "render/PhTerrain.hpp"

#include "core/PhGeometryModify.hpp"
#include "math/PhNoise.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

#include <Eigen/Geometry>

namespace PhTerrain {
namespace {

using Part = PhGeometryPart;
constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

// `work(first, last)` over so many things that each take their time.
template <typename Work> void shared(int count, Work work) {
  if (count <= 0)
    return;
  phParallelRows(1 << 20, std::min(count, 2000), [&](int first, int last) {
    const int all = std::min(count, 2000);
    work(int(int64_t(count) * first / all), int(int64_t(count) * last / all));
  });
}

float partOf(std::span<const float> much, size_t i) {
  return much.empty() ? 1.0f : much[i];
}

// Half as many points each way, each the mean of what is around it.
Ground coarser(const Ground &ground) {
  Ground half;
  half.columns = (ground.columns + 1) / 2;
  half.rows = (ground.rows + 1) / 2;
  half.first = ground.first;
  half.step = {ground.step.x() * 2.0f, ground.step.y() * 2.0f};
  half.heights.resize(size_t(half.columns) * size_t(half.rows));
  for (int z = 0; z < half.rows; ++z)
    for (int x = 0; x < half.columns; ++x) {
      float sum = 0.0f, whole = 0.0f;
      for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
          const int u = 2 * x + i, v = 2 * z + j;
          if (u < 0 || v < 0 || u >= ground.columns || v >= ground.rows)
            continue;
          const float share = float((2 - std::abs(i)) * (2 - std::abs(j)));
          sum += share * ground.heights[ground.index(u, v)];
          whole += share;
        }
      half.heights[half.index(x, z)] = sum / whole;
    }
  return half;
}

// Between the points of a grid of so many, in a soft curve.
float between(const std::vector<float> &values, int columns, int rows, float x,
              float z) {
  const auto weights = [](float t) {
    return std::array{(1 - t) * (1 - t) * (1 - t) / 6.0f,
                      (4.0f + t * t * (3.0f * t - 6.0f)) / 6.0f,
                      (1.0f + t * (3.0f + t * (3.0f - 3.0f * t))) / 6.0f,
                      t * t * t / 6.0f};
  };
  const int u = int(std::floor(x)), v = int(std::floor(z));
  const auto across = weights(x - float(u)), down = weights(z - float(v));
  float sum = 0.0f;
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i)
      sum +=
          across[size_t(i)] * down[size_t(j)] *
          values[size_t(std::clamp(v + j - 1, 0, rows - 1)) * size_t(columns) +
                 size_t(std::clamp(u + i - 1, 0, columns - 1))];
  return sum;
}

} // namespace

// ── Ground and geometry ──────────────────────────────────────────────────────

std::optional<Ground> read(const PhGeometry &geometry) {
  const auto places = geometry.positions();
  if (places.size() < 4 || geometry.copyCount() > 0)
    return std::nullopt;
  // The first row goes on for as long as z stays.
  Ground ground;
  const float side = places[1].x() - places[0].x();
  if (!(side > 0.0f))
    return std::nullopt;
  const auto isOff = [&](float a, float b, float step) {
    return !(std::abs(a - b) <= 0.01f * step);
  };
  size_t columns = 1;
  while (columns < places.size() &&
         places[columns].x() > places[columns - 1].x())
    ++columns;
  if (columns < 2 || places.size() % columns != 0 ||
      places.size() / columns < 2)
    return std::nullopt;
  ground.columns = int(columns);
  ground.rows = int(places.size() / columns);
  ground.first = {places[0].x(), places[0].z()};
  const PhVector3f &last = places.back();
  ground.step = {(last.x() - places[0].x()) / float(ground.columns - 1),
                 (last.z() - places[0].z()) / float(ground.rows - 1)};
  if (!(ground.step.x() > 0.0f) || !(ground.step.y() > 0.0f))
    return std::nullopt;
  ground.heights.resize(places.size());
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x < ground.columns; ++x) {
      const size_t i = ground.index(x, z);
      const PhVector3f &at = places[i];
      if (isOff(at.x(), ground.first.x() + ground.step.x() * float(x),
                ground.step.x()) ||
          isOff(at.z(), ground.first.y() + ground.step.y() * float(z),
                ground.step.y()) ||
          !std::isfinite(at.y()))
        return std::nullopt;
      ground.heights[i] = at.y();
    }
  return ground;
}

PhGeometry::Ref write(const PhGeometry::Ref &of, const Ground &ground) {
  auto made = std::make_shared<PhGeometry>(*of);
  std::vector<PhVector3f> places(of->positions().begin(),
                                 of->positions().end());
  std::vector<PhVector3f> normals(places.size());
  shared(ground.rows, [&](int first, int last) {
    for (int z = first; z < last; ++z)
      for (int x = 0; x < ground.columns; ++x) {
        const size_t i = ground.index(x, z);
        places[i].y() = ground.heights[i];
        const int left = std::max(x - 1, 0),
                  right = std::min(x + 1, ground.columns - 1);
        const int back = std::max(z - 1, 0),
                  front = std::min(z + 1, ground.rows - 1);
        const float alongX = (ground.heights[ground.index(right, z)] -
                              ground.heights[ground.index(left, z)]) /
                             (float(right - left) * ground.step.x());
        const float alongZ = (ground.heights[ground.index(x, front)] -
                              ground.heights[ground.index(x, back)]) /
                             (float(front - back) * ground.step.y());
        normals[i] =
            PhVector3f(Eigen::Vector3f(-alongX, 1.0f, -alongZ).normalized());
      }
  });
  made->setPositions(std::move(places));
  made->removeColumn(Part::Corners, "normal");
  made->setColumn(Part::Points, "normal", std::move(normals));
  return made;
}

// ── What it is like ──────────────────────────────────────────────────────────

namespace {

// How much water comes by each point when it rains on all alike: from the
// highest on, each passes on what it has to the lower ones about it, more to
// where it is steeper.
std::vector<float> flowOver(const Ground &ground) {
  const size_t count = ground.count();
  std::vector<uint32_t> order(count);
  std::iota(order.begin(), order.end(), 0u);
  std::ranges::sort(order, [&](uint32_t a, uint32_t b) {
    return ground.heights[a] != ground.heights[b]
               ? ground.heights[a] > ground.heights[b]
               : a < b;
  });
  std::vector<float> water(count, 1.0f);
  const float across = std::hypot(ground.step.x(), ground.step.y());
  for (const uint32_t i : order) {
    const int x = int(i % uint32_t(ground.columns)),
              z = int(i / uint32_t(ground.columns));
    std::array<float, 8> falls{};
    std::array<size_t, 8> to{};
    int n = 0;
    float whole = 0.0f;
    for (int v = std::max(z - 1, 0); v <= std::min(z + 1, ground.rows - 1); ++v)
      for (int u = std::max(x - 1, 0); u <= std::min(x + 1, ground.columns - 1);
           ++u) {
        const size_t other = ground.index(u, v);
        const float fall = ground.heights[i] - ground.heights[other];
        if (!(fall > 0.0f))
          continue;
        const float way = u == x   ? ground.step.y()
                          : v == z ? ground.step.x()
                                   : across;
        const float steep = fall / way;
        falls[size_t(n)] = steep * steep * steep;
        to[size_t(n)] = other;
        whole += falls[size_t(n++)];
      }
    if (whole > 0.0f)
      for (int k = 0; k < n; ++k)
        water[to[size_t(k)]] += water[i] * falls[size_t(k)] / whole;
  }
  const float most = std::log(float(count));
  for (float &value : water)
    value = std::clamp(std::log(value) / most, 0.0f, 1.0f);
  return water;
}

// The mean of all within so many points to each side.
std::vector<float> blurred(const std::vector<float> &values, int columns,
                           int rows, int reachX, int reachZ) {
  std::vector<float> half(values.size()), made(values.size());
  const auto along = [](const float *from, float *to, int count, int stride,
                        int reach) {
    double sum = 0.0;
    int in = 0;
    for (int i = 0; i < std::min(reach, count); ++i, ++in)
      sum += from[ptrdiff_t(i) * stride];
    for (int i = 0; i < count; ++i) {
      if (i + reach < count) {
        sum += from[ptrdiff_t(i + reach) * stride];
        ++in;
      }
      if (i - reach - 1 >= 0) {
        sum -= from[ptrdiff_t(i - reach - 1) * stride];
        --in;
      }
      to[ptrdiff_t(i) * stride] = float(sum / in);
    }
  };
  shared(rows, [&](int first, int last) {
    for (int z = first; z < last; ++z)
      along(&values[size_t(z) * size_t(columns)],
            &half[size_t(z) * size_t(columns)], columns, 1, reachX);
  });
  shared(columns, [&](int first, int last) {
    for (int x = first; x < last; ++x)
      along(&half[size_t(x)], &made[size_t(x)], rows, columns, reachZ);
  });
  return made;
}

} // namespace

Look look(const Ground &ground, float reach) {
  Look look;
  look.slope.resize(ground.count());
  look.hollow.resize(ground.count());
  const int reachX =
      std::clamp(int(std::lround(reach / ground.step.x())), 1, ground.columns);
  const int reachZ =
      std::clamp(int(std::lround(reach / ground.step.y())), 1, ground.rows);
  // Twice, which is rounder than a box.
  const std::vector<float> around = blurred(
      blurred(ground.heights, ground.columns, ground.rows, reachX, reachZ),
      ground.columns, ground.rows, reachX, reachZ);
  const float wide =
      std::max(reach, std::max(ground.step.x(), ground.step.y()));
  shared(ground.rows, [&](int first, int last) {
    for (int z = first; z < last; ++z)
      for (int x = 0; x < ground.columns; ++x) {
        const size_t i = ground.index(x, z);
        const int left = std::max(x - 1, 0),
                  right = std::min(x + 1, ground.columns - 1);
        const int back = std::max(z - 1, 0),
                  front = std::min(z + 1, ground.rows - 1);
        const float alongX = (ground.heights[ground.index(right, z)] -
                              ground.heights[ground.index(left, z)]) /
                             (float(right - left) * ground.step.x());
        const float alongZ = (ground.heights[ground.index(x, front)] -
                              ground.heights[ground.index(x, back)]) /
                             (float(front - back) * ground.step.y());
        look.slope[i] = std::atan(std::hypot(alongX, alongZ)) * kDegrees;
        // Ground as much lower as a third of that way is a gully.
        look.hollow[i] =
            std::tanh(3.0f * (around[i] - ground.heights[i]) / wide);
      }
  });
  look.flow = flowOver(ground);
  return look;
}

// ── Noise ────────────────────────────────────────────────────────────────────

void addNoise(Ground &ground, const Noise &noise, std::span<const float> much) {
  const double size = std::max(double(noise.size), 1e-6);
  const auto seed = uint64_t(noise.seed) * 1009;
  const auto at = [&](double x, double z) {
    // Each layer somewhere else: all of them are 0 at the whole numbers.
    double sum = 0.0, whole = 0.0, share = 1.0, before = 1.0;
    for (int i = 0; i < noise.detail; ++i) {
      const double off = 0.37 * (i + 1);
      double value =
          PhNoise::smooth(x + off, 0.5, z + 1.7 * off, 0.0, seed + uint64_t(i));
      if (noise.kind == Rough::Ridges) {
        // Rough on the ridges and smooth in the valleys between.
        value = 1.0 - std::min(2.0 * std::abs(value), 1.0);
        value *= value * before;
        before = std::clamp(value * 2.0, 0.0, 1.0);
      } else if (noise.kind == Rough::Billows) {
        value = 2.0 * std::abs(value);
      }
      sum += value * share;
      whole += share;
      share *= noise.roughness;
      x *= 2.0;
      z *= 2.0;
    }
    return sum / whole;
  };
  shared(ground.rows, [&](int first, int last) {
    for (int z = first; z < last; ++z)
      for (int x = 0; x < ground.columns; ++x) {
        const size_t i = ground.index(x, z);
        const float part = partOf(much, i);
        if (part == 0.0f)
          continue;
        double u = (double(ground.first.x()) + double(ground.step.x()) * x +
                    noise.offset.x()) /
                   size;
        double v = (double(ground.first.y()) + double(ground.step.y()) * z +
                    noise.offset.y()) /
                   size;
        if (noise.warp != 0.0f) {
          const auto pull = [&](double offX, double offZ, uint64_t which) {
            return noise.warp *
                   (PhNoise::smooth(u + offX, 0.5, v + offZ, 0.0, which) +
                    0.5 * PhNoise::smooth(2.0 * u + offZ, 0.5, 2.0 * v + offX,
                                          0.0, which));
          };
          const double byX = pull(0.31, 0.77, seed + 501);
          const double byZ = pull(0.59, 0.13, seed + 502);
          u += byX;
          v += byZ;
        }
        ground.heights[i] += float(at(u, v)) * noise.height * part;
      }
  });
}

// ── Terraces ─────────────────────────────────────────────────────────────────

void terrace(Ground &ground, const Terraces &terraces,
             std::span<const float> much) {
  const float step = std::max(terraces.step, 1e-4f);
  const float ramp = std::max(1.0f - terraces.sharpness, 1e-3f);
  for (size_t i = 0; i < ground.count(); ++i) {
    const float whole = (ground.heights[i] - terraces.offset) / step;
    const float low = std::floor(whole);
    // Flat round the middle of each, and up within the ramp between two.
    const float up = std::clamp((whole - low - 0.5f) / ramp + 0.5f, 0.0f, 1.0f);
    const float smooth =
        std::lerp(up * up * (3.0f - 2.0f * up), up, std::min(ramp, 1.0f));
    const float level = (low + smooth) * step + terraces.offset;
    ground.heights[i] = std::lerp(ground.heights[i], level, partOf(much, i));
  }
}

// ── To a shape ───────────────────────────────────────────────────────────────

void fit(Ground &ground, const PhGeometry &shape, const Fitting &how,
         std::span<const float> much) {
  constexpr float kFar = std::numeric_limits<float>::max();
  std::vector<float> away(ground.count(), kFar), level(ground.count(), 0.0f);
  const auto places = shape.positions();
  const float wide = 0.5f * std::max(how.width, 0.0f);
  const float blend = std::max(how.blend, 0.0f);

  // Each point there is in a box of x and z.
  const auto within = [&](const Eigen::Vector2f &low,
                          const Eigen::Vector2f &high, auto &&each) {
    const PhVector2f a = ground.placeOf(low.x(), low.y()),
                     b = ground.placeOf(high.x(), high.y());
    if (!(b.x() >= 0.0f) || !(b.y() >= 0.0f) ||
        !(a.x() <= float(ground.columns)) || !(a.y() <= float(ground.rows)))
      return;
    const int left = std::max(int(std::ceil(std::max(a.x(), 0.0f))), 0),
              back = std::max(int(std::ceil(std::max(a.y(), 0.0f))), 0);
    const int right =
                  int(std::min(std::floor(b.x()), float(ground.columns - 1))),
              front = int(std::min(std::floor(b.y()), float(ground.rows - 1)));
    for (int z = back; z <= front; ++z)
      for (int x = left; x <= right; ++x)
        each(ground.index(x, z),
             Eigen::Vector2f(ground.first.x() + ground.step.x() * float(x),
                             ground.first.y() + ground.step.y() * float(z)));
  };
  const auto flat = [](const PhVector3f &at) {
    return Eigen::Vector2f(at.x(), at.z());
  };
  const auto along = [&](const PhVector3f &from, const PhVector3f &to) {
    const Eigen::Vector2f a = flat(from), b = flat(to), way = b - a;
    const Eigen::Vector2f out = Eigen::Vector2f::Constant(wide + blend);
    within(a.cwiseMin(b) - out, a.cwiseMax(b) + out,
           [&](size_t i, const Eigen::Vector2f &at) {
             const float length = way.squaredNorm();
             const float t =
                 length > 0.0f
                     ? std::clamp((at - a).dot(way) / length, 0.0f, 1.0f)
                     : 0.0f;
             const float off = (at - a - way * t).norm();
             if (off < away[i]) {
               away[i] = off;
               level[i] = std::lerp(from.y(), to.y(), t);
             }
           });
  };
  std::vector<char> isInFace(places.size(), 0);
  std::vector<uint32_t> triangles;
  std::vector<char> isUnder; // a face, that is
  for (size_t face = 0; face < shape.faceCount(); ++face) {
    const auto corners = shape.cornersOf(face);
    for (const uint32_t corner : corners)
      isInFace[corner] = 1;
    if (shape.faceKind(face) != PhGeometry::FaceKind::Polygon) {
      const bool isLoop = shape.faceKind(face) == PhGeometry::FaceKind::Loop;
      for (size_t i = 0; i + (isLoop ? 0 : 1) < corners.size(); ++i)
        along(places[corners[i]], places[corners[(i + 1) % corners.size()]]);
      continue;
    }
    triangles.clear();
    PhGeometryModify::triangulate(shape, face, triangles);
    for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
      const PhVector3f &p = places[corners[triangles[t]]],
                       &q = places[corners[triangles[t + 1]]],
                       &r = places[corners[triangles[t + 2]]];
      const Eigen::Vector2f a = flat(p), b = flat(q), c = flat(r);
      const auto cross = [](const Eigen::Vector2f &u,
                            const Eigen::Vector2f &v) {
        return u.x() * v.y() - u.y() * v.x();
      };
      const float area = cross(b - a, c - a);
      if (std::abs(area) < 1e-12f)
        continue;
      within(a.cwiseMin(b).cwiseMin(c), a.cwiseMax(b).cwiseMax(c),
             [&](size_t i, const Eigen::Vector2f &at) {
               const float v = cross(at - a, c - a) / area,
                           w = cross(b - a, at - a) / area;
               if (v < -1e-5f || w < -1e-5f || v + w > 1.00001f)
                 return;
               const float here =
                   p.y() + v * (q.y() - p.y()) + w * (r.y() - p.y());
               if (isUnder.empty())
                 isUnder.assign(ground.count(), 0);
               // Of several over each other the top, or from below the bottom.
               if (isUnder[i])
                 level[i] = how.way == Fit::Lower ? std::min(level[i], here)
                                                  : std::max(level[i], here);
               else
                 level[i] = here;
               isUnder[i] = 1;
               away[i] = 0.0f;
             });
    }
  }
  for (size_t i = 0; i < places.size(); ++i)
    if (!isInFace[i])
      along(places[i], places[i]);
  for (float &off : away)
    if (off != kFar)
      off = std::max(off - wide, 0.0f);

  // Round the faces each point goes by the nearest under one: passed on from
  // one to the next, there and back.
  if (!isUnder.empty()) {
    constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();
    std::vector<uint32_t> nearest(ground.count(), kNone);
    for (size_t i = 0; i < isUnder.size(); ++i)
      if (isUnder[i])
        nearest[i] = uint32_t(i);
    const auto offTo = [&](int x, int z, uint32_t to) {
      const int u = int(to % uint32_t(ground.columns)),
                v = int(to / uint32_t(ground.columns));
      return std::hypot(float(u - x) * ground.step.x(),
                        float(v - z) * ground.step.y());
    };
    const auto ask = [&](int x, int z, int u, int v) {
      if (u < 0 || v < 0 || u >= ground.columns || v >= ground.rows)
        return;
      const uint32_t other = nearest[ground.index(u, v)];
      uint32_t &own = nearest[ground.index(x, z)];
      if (other != kNone &&
          (own == kNone || offTo(x, z, other) < offTo(x, z, own)))
        own = other;
    };
    for (int turn = 0; turn < 2; ++turn) {
      const int way = turn == 0 ? 1 : -1;
      for (int k = 0; k < ground.rows; ++k) {
        const int z = way > 0 ? k : ground.rows - 1 - k;
        for (int x = 0; x < ground.columns; ++x) {
          ask(x, z, x - 1, z);
          ask(x, z, x - 1, z - way);
          ask(x, z, x, z - way);
          ask(x, z, x + 1, z - way);
        }
        for (int x = ground.columns - 1; x >= 0; --x)
          ask(x, z, x + 1, z);
      }
    }
    for (int z = 0; z < ground.rows; ++z)
      for (int x = 0; x < ground.columns; ++x) {
        const size_t i = ground.index(x, z);
        if (nearest[i] == kNone || isUnder[i])
          continue;
        if (const float off = offTo(x, z, nearest[i]); off < away[i]) {
          away[i] = off;
          level[i] = level[nearest[i]];
        }
      }
  }

  for (size_t i = 0; i < ground.count(); ++i) {
    if (away[i] > blend || away[i] == kFar)
      continue;
    const float t = blend > 0.0f ? 1.0f - away[i] / blend : 1.0f;
    const float part = t * t * (3.0f - 2.0f * t) * partOf(much, i);
    float to = level[i] + how.offset;
    if (how.way == Fit::Raise)
      to = std::max(to, ground.heights[i]);
    else if (how.way == Fit::Lower)
      to = std::min(to, ground.heights[i]);
    ground.heights[i] = std::lerp(ground.heights[i], to, part);
  }
}

// ── Slumping ─────────────────────────────────────────────────────────────────

void slump(Ground &ground, const Slump &slump, std::span<const float> much) {
  const float steepest =
      std::tan(std::clamp(slump.angle, 0.0f, 89.0f) / kDegrees);
  struct Side {
    int x, z;
    float most; // it may be lower there
  };
  const float across = std::hypot(ground.step.x(), ground.step.y());
  const std::array<Side, 4> sides = {{
      {1, 0, steepest * ground.step.x()},
      {0, 1, steepest * ground.step.y()},
      {1, 1, steepest * across},
      {-1, 1, steepest * across},
  }};
  std::vector<float> next = ground.heights;
  for (int pass = 0; pass < slump.passes; ++pass) {
    std::vector<char> moved(size_t(ground.rows), 0);
    // Between each two as much goes from the one as comes to the other, as both
    // work it out alike.
    shared(ground.rows, [&](int first, int last) {
      for (int z = first; z < last; ++z)
        for (int x = 0; x < ground.columns; ++x) {
          const size_t i = ground.index(x, z);
          const float here = ground.heights[i], part = partOf(much, i);
          float change = 0.0f;
          for (const Side &side : sides)
            for (const int way : {1, -1}) {
              const int u = x + side.x * way, v = z + side.z * way;
              if (u < 0 || v < 0 || u >= ground.columns || v >= ground.rows)
                continue;
              const size_t other = ground.index(u, v);
              const float fall = here - ground.heights[other];
              const float over = std::abs(fall) - side.most;
              if (over > 0.0f)
                change -= std::copysign(over, fall) *
                          std::min(part, partOf(much, other));
            }
          next[i] = here + 0.1f * change;
          if (std::abs(change) > 1e-4f * ground.step.x())
            moved[size_t(z)] = 1;
        }
    });
    ground.heights.swap(next);
    if (std::ranges::find(moved, 1) == moved.end())
      break;
  }
}

// ── Rain ─────────────────────────────────────────────────────────────────────

namespace {

// Numbers in a row, the same on every machine.
struct Dice {
  uint64_t state;
  float roll() {
    state += 0x9e3779b97f4a7c15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return float((z ^ (z >> 31)) >> 40) * 0x1p-24f;
  }
};

constexpr int kSteps = 48; // of a drop, each as long as a cell
constexpr int kBrush = 2;  // cells around it that it wears
// So large that drops of one, and of the next but one, never meet.
constexpr int kTile = 2 * (kSteps + kBrush) + 4;

// Heights here are cells high, so that ground of any size is worn alike.
void rainOn(std::vector<float> &heights, int columns, int rows,
            const std::vector<float> &much, const Rain &rain, float amount,
            uint64_t seed) {
  std::array<std::array<float, 2 * kBrush + 1>, 2 * kBrush + 1> brush;
  float whole = 0.0f;
  for (int j = -kBrush; j <= kBrush; ++j)
    for (int i = -kBrush; i <= kBrush; ++i)
      whole += brush[size_t(j + kBrush)][size_t(i + kBrush)] =
          std::max(float(kBrush) + 0.5f - std::hypot(float(i), float(j)), 0.0f);
  for (auto &row : brush)
    for (float &value : row)
      value /= whole;

  const float holds = 0.4f + 3.6f * std::clamp(rain.carries, 0.0f, 1.0f);
  const float wears = 0.6f * std::clamp(rain.strength, 0.0f, 1.0f);
  const float leaves = std::clamp(rain.settles, 0.01f, 1.0f);
  const auto spread = [&](float *here, float amountThere) {
    for (int j = -kBrush; j <= kBrush; ++j)
      for (int i = -kBrush; i <= kBrush; ++i)
        here[ptrdiff_t(j) * columns + i] +=
            amountThere * brush[size_t(j + kBrush)][size_t(i + kBrush)];
  };
  const auto drop = [&](Dice &dice, float x, float z) {
    float alongX = 0.0f, alongZ = 0.0f, speed = 1.0f, water = 1.0f,
          carried = 0.0f;
    for (int step = 0; step < kSteps; ++step) {
      const int u = int(x), v = int(z);
      const float right = x - float(u), front = z - float(v);
      float *const here = &heights[size_t(v) * size_t(columns) + size_t(u)];
      const float a = here[0], b = here[1], c = here[columns],
                  d = here[columns + 1];
      const float steepX = std::lerp(b - a, d - c, front),
                  steepZ = std::lerp(c - a, d - b, right);
      const float level =
          std::lerp(std::lerp(a, b, right), std::lerp(c, d, right), front);
      constexpr float kKeeps = 0.1f; // of the way it had
      alongX = alongX * kKeeps - steepX * (1.0f - kKeeps);
      alongZ = alongZ * kKeeps - steepZ * (1.0f - kKeeps);
      const float length = std::hypot(alongX, alongZ);
      if (length < 1e-6f) {
        const float turn = 2.0f * std::numbers::pi_v<float> * dice.roll();
        alongX = std::cos(turn);
        alongZ = std::sin(turn);
      } else {
        alongX /= length;
        alongZ /= length;
      }
      x += alongX;
      z += alongZ;
      if (!(x >= float(kBrush)) || !(z >= float(kBrush)) ||
          !(x < float(columns - 1 - kBrush)) || !(z < float(rows - 1 - kBrush)))
        return; // off the ground, with what it holds
      const int s = int(x), t = int(z);
      const float *const there =
          &heights[size_t(t) * size_t(columns) + size_t(s)];
      const float fall =
          level -
          std::lerp(std::lerp(there[0], there[1], x - float(s)),
                    std::lerp(there[columns], there[columns + 1], x - float(s)),
                    z - float(t));
      const float most =
          std::max(std::min(fall, 2.0f) * speed * water * holds, 0.0f);
      const float part = much[size_t(v) * size_t(columns) + size_t(u)];
      if (carried > most || fall <= 0.0f || step + 1 == kSteps) {
        // Uphill it fills the hole behind it, no more; at last it lets go.
        const float left = (fall <= 0.0f         ? std::min(-fall, carried)
                            : step + 1 == kSteps ? carried
                                                 : (carried - most) * leaves) *
                           part;
        carried -= left;
        if (fall <= 0.0f) {
          here[0] += left * (1.0f - right) * (1.0f - front);
          here[1] += left * right * (1.0f - front);
          here[columns] += left * (1.0f - right) * front;
          here[columns + 1] += left * right * front;
        } else {
          spread(here, left);
        }
      } else {
        const float taken =
            std::min((most - carried) * wears, fall * 0.5f) * part;
        carried += taken;
        spread(here, -taken);
      }
      speed = std::sqrt(std::clamp(speed * speed + fall * 2.0f, 0.05f, 16.0f));
      water *= 0.98f;
    }
  };

  const int across = (columns + kTile - 1) / kTile,
            down = (rows + kTile - 1) / kTile;
  // In turns, so that what later drops run over is worn by earlier ones.
  constexpr int kRounds = 4;
  for (int round = 0; round < kRounds; ++round)
    for (int kind = 0; kind < 4; ++kind) {
      std::vector<std::pair<int, int>> tiles;
      for (int j = kind / 2; j < down; j += 2)
        for (int i = kind % 2; i < across; i += 2)
          tiles.emplace_back(i, j);
      shared(int(tiles.size()), [&](int first, int last) {
        for (int k = first; k < last; ++k) {
          const auto [i, j] = tiles[size_t(k)];
          const float left = float(std::max(i * kTile, kBrush)),
                      back = float(std::max(j * kTile, kBrush));
          const float wide =
              float(std::min((i + 1) * kTile, columns - 1 - kBrush)) - left;
          const float deep =
              float(std::min((j + 1) * kTile, rows - 1 - kBrush)) - back;
          if (!(wide > 0.0f) || !(deep > 0.0f))
            continue;
          Dice dice{seed ^ (uint64_t(j * across + i) * 4u + uint64_t(round)) *
                               0x2545f4914f6cdd1dull};
          const int count = int(std::lround(wide * deep * amount / kRounds));
          for (int n = 0; n < count; ++n) {
            const float x = left + dice.roll() * wide * 0.99999f,
                        z = back + dice.roll() * deep * 0.99999f;
            drop(dice, x, z);
          }
        }
      });
    }
}

} // namespace

void erode(Ground &ground, const Rain &rain, std::span<const float> much) {
  if (!(rain.amount > 0.0f) || std::min(ground.columns, ground.rows) < 8)
    return;
  // From coarse to fine: what is worn on each goes over to the next.
  std::vector<Ground> levels{ground};
  // At its sides it stays as it is: else all that runs off would take them down
  // without end, and the ground beside it would no longer fit.
  std::vector<std::vector<float>> parts(1);
  parts[0].resize(ground.count());
  const float wide = 0.06f * float(std::min(ground.columns, ground.rows));
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x < ground.columns; ++x) {
      const int in = std::min(std::min(x, ground.columns - 1 - x),
                              std::min(z, ground.rows - 1 - z));
      const float t = std::min(float(in) / wide, 1.0f);
      const size_t i = ground.index(x, z);
      parts[0][i] = t * t * (3.0f - 2.0f * t) * partOf(much, i);
    }
  while (levels.size() < 5 &&
         std::min(levels.back().columns, levels.back().rows) >= 128) {
    levels.push_back(coarser(levels.back()));
    Ground mask = levels[levels.size() - 2];
    mask.heights = parts.back();
    parts.push_back(coarser(mask).heights);
  }
  std::vector<float> change; // of the coarser one
  for (size_t k = levels.size(); k-- > 0;) {
    Ground &level = levels[k];
    const std::vector<float> before = level.heights;
    if (!change.empty()) {
      const Ground &last = levels[k + 1];
      shared(level.rows, [&](int first, int end) {
        for (int z = first; z < end; ++z)
          for (int x = 0; x < level.columns; ++x)
            level.heights[level.index(x, z)] +=
                between(change, last.columns, last.rows, 0.5f * float(x),
                        0.5f * float(z));
      });
    }
    const float cell = std::sqrt(level.step.x() * level.step.y());
    for (float &height : level.heights)
      height /= cell;
    rainOn(level.heights, level.columns, level.rows, parts[k], rain,
           rain.amount, uint64_t(rain.seed) * 7919u + k + 1);
    for (float &height : level.heights)
      height *= cell;
    slump(level, {.angle = rain.angle, .passes = 6}, parts[k]);
    change.resize(level.count());
    for (size_t i = 0; i < change.size(); ++i)
      change[i] = level.heights[i] - before[i];
  }
  ground.heights = std::move(levels.front().heights);
}

} // namespace PhTerrain
