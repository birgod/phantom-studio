#include "kinematics/PhCrowdWalk.hpp"

#include "core/PhSideBySide.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

using V = Eigen::Vector2f;

constexpr float kTiny = 1e-5f;
constexpr int kNeighbours = 10; // that each goes round at once
constexpr size_t kTogether = 256;

float across(const V &a, const V &b) { return a.x() * b.y() - a.y() * b.x(); }

// Velocities to the left of it are allowed.
struct Line {
  V point;
  V direction;
};

// The velocity nearest to `wanted` on the `number`th line, within all before
// it; false where there is none. With `towards` the one furthest that way.
bool onLine(const std::vector<Line> &lines, size_t number, float most,
            const V &wanted, bool towards, V &result) {
  const Line &line = lines[number];
  const float along = line.point.dot(line.direction);
  const float room = along * along + most * most - line.point.squaredNorm();
  if (room < 0.0f)
    return false;
  float left = -along - std::sqrt(room), right = -along + std::sqrt(room);
  for (size_t i = 0; i < number; ++i) {
    const float slant = across(line.direction, lines[i].direction);
    const float off = across(lines[i].direction, line.point - lines[i].point);
    if (std::abs(slant) <= kTiny) {
      if (off < 0.0f)
        return false;
      continue;
    }
    const float t = off / slant;
    if (slant >= 0.0f)
      right = std::min(right, t);
    else
      left = std::max(left, t);
    if (left > right)
      return false;
  }
  float t = 0.0f;
  if (towards)
    t = wanted.dot(line.direction) > 0.0f ? right : left;
  else
    t = std::clamp(line.direction.dot(wanted - line.point), left, right);
  result = line.point + t * line.direction;
  return true;
}

// Within all lines, or up to which it could be.
size_t within(const std::vector<Line> &lines, float most, const V &wanted,
              bool towards, V &result) {
  if (towards)
    result = wanted * most;
  else if (wanted.squaredNorm() > most * most)
    result = wanted.normalized() * most;
  else
    result = wanted;
  for (size_t i = 0; i < lines.size(); ++i)
    if (across(lines[i].direction, lines[i].point - result) > 0.0f) {
      const V before = result;
      if (!onLine(lines, i, most, wanted, towards, result)) {
        result = before;
        return i;
      }
    }
  return lines.size();
}

// Where they cannot all be kept: as little into those of the others as there
// is, and the first `hard` kept still.
void leastWrong(const std::vector<Line> &lines, size_t hard, size_t begin,
                float most, V &result) {
  float distance = 0.0f;
  std::vector<Line> between;
  for (size_t i = begin; i < lines.size(); ++i) {
    if (across(lines[i].direction, lines[i].point - result) <= distance)
      continue;
    between.assign(lines.begin(), lines.begin() + ptrdiff_t(hard));
    for (size_t j = hard; j < i; ++j) {
      Line line;
      const float slant = across(lines[i].direction, lines[j].direction);
      if (std::abs(slant) <= kTiny) {
        if (lines[i].direction.dot(lines[j].direction) > 0.0f)
          continue;
        line.point = 0.5f * (lines[i].point + lines[j].point);
      } else {
        line.point = lines[i].point + across(lines[j].direction,
                                             lines[i].point - lines[j].point) /
                                          slant * lines[i].direction;
      }
      const V way = lines[j].direction - lines[i].direction;
      if (!(way.squaredNorm() > kTiny * kTiny))
        continue;
      line.direction = way.normalized();
      between.push_back(line);
    }
    const V before = result;
    if (within(between, most,
               V(-lines[i].direction.y(), lines[i].direction.x()), true,
               result) < between.size())
      result = before;
    distance = across(lines[i].direction, lines[i].point - result);
  }
}

// What two that come towards each other make of each other's velocity: the one
// at `self` keeps to the left of it, doing `share` of what it takes.
Line around(const V &at, const V &velocity, float radius, const V &otherAt,
            const V &otherVelocity, float otherRadius, float foresight,
            float seconds, float share) {
  const V way = otherAt - at;
  const V relative = velocity - otherVelocity;
  const float far2 = way.squaredNorm();
  const float sum = radius + otherRadius;
  Line line;
  V change;
  if (far2 > sum * sum) {
    const V w = relative - way / foresight;
    const float length2 = w.squaredNorm();
    const float dot = w.dot(way);
    if (dot < 0.0f && dot * dot > sum * sum * length2) {
      const float length = std::sqrt(length2);
      const V unit = w / length;
      line.direction = V(unit.y(), -unit.x());
      change = (sum / foresight - length) * unit;
    } else {
      const float leg = std::sqrt(far2 - sum * sum);
      if (across(way, w) > 0.0f)
        line.direction =
            V(way.x() * leg - way.y() * sum, way.x() * sum + way.y() * leg) /
            far2;
      else
        line.direction =
            -V(way.x() * leg + way.y() * sum, -way.x() * sum + way.y() * leg) /
            far2;
      change = relative.dot(line.direction) * line.direction - relative;
    }
  } else {
    // In each other already: apart within this step.
    const V w = relative - way / seconds;
    const float length = w.norm();
    const V unit = length > kTiny ? V(w / length) : V(1.0f, 0.0f);
    line.direction = V(unit.y(), -unit.x());
    change = (sum / seconds - length) * unit;
  }
  line.point = velocity + share * change;
  return line;
}

// Who is near: cells as wide as they look, sorted by them.
class Near {
public:
  Near(std::span<const PhWalker> walkers, float reach) : _reach(reach) {
    _entries.reserve(walkers.size());
    for (size_t i = 0; i < walkers.size(); ++i)
      _entries.emplace_back(
          key(cell(walkers[i].at.x()), cell(walkers[i].at.y())),
          static_cast<uint32_t>(i));
    std::ranges::sort(_entries);
  }
  template <typename F> void each(const PhVector2f &at, const F &use) const {
    const int64_t x = cell(at.x()), z = cell(at.y());
    for (int64_t k = z - 1; k <= z + 1; ++k) {
      auto entry =
          std::ranges::lower_bound(_entries, key(x - 1, k), {}, &Entry::first);
      for (const uint64_t last = key(x + 1, k);
           entry != _entries.end() && entry->first <= last; ++entry)
        use(entry->second);
    }
  }

private:
  using Entry = std::pair<uint64_t, uint32_t>;
  int64_t cell(float at) const {
    return std::isfinite(at)
               ? int64_t(std::clamp(std::floor(at / _reach), -1e9f, 1e9f))
               : 0;
  }
  static uint64_t key(int64_t x, int64_t z) {
    return uint64_t(z + (int64_t(1) << 31)) << 32 |
           uint64_t(x + (int64_t(1) << 31));
  }
  float _reach;
  std::vector<Entry> _entries;
};

float turned(float angle) {
  return std::remainder(angle, 2.0f * std::numbers::pi_v<float>);
}

} // namespace

void phWalkCrowd(std::span<PhWalker> walkers,
                 std::span<const PhCrowdStranger> strangers,
                 const PhWalkGround &ground, const PhCrowdSettings &settings,
                 float seconds) {
  if (walkers.empty() || !(seconds > 0.0f))
    return;
  const float foresight = std::max(settings.foresight, 0.1f);
  float fastest = 0.1f, widest = 0.0f;
  for (const PhWalker &each : walkers) {
    fastest = std::max(fastest, each.speed);
    widest = std::max(widest, each.radius);
  }
  // Further than that they would only meet after longer than they see ahead.
  const float reach = std::min(2.0f * widest + 2.0f * fastest * foresight,
                               2.0f * widest + 6.0f);
  const Near near(walkers, reach);

  std::vector<V> next(walkers.size());
  const auto think = [&](size_t i, std::vector<Line> &lines) {
    const PhWalker &self = walkers[i];
    const V at = self.at.toEigen(), velocity = self.velocity.toEigen();
    V wanted = V::Zero();
    if (self.way && !self.isThere) {
      const float left = self.way->distance(self.at);
      if (std::isfinite(left))
        wanted = self.way->from(self.at).toEigen() *
                 std::min(self.speed, std::max(left / 0.5f, 0.2f));
    }
    lines.clear();
    // The wall first: that is kept whatever else is not.
    if (const V away = ground.away(self.at).toEigen();
        away.squaredNorm() > 0.0f) {
      const float room = ground.clearance(self.at) - self.radius;
      const float into =
          room > 0.0f ? room / std::min(foresight, 0.5f) : room / 0.25f;
      lines.push_back({-into * away, V(away.y(), -away.x())});
    }
    const size_t hard = lines.size();

    struct Other {
      float far2;
      uint32_t who;
    };
    std::array<Other, kNeighbours> nearest;
    size_t count = 0;
    near.each(self.at, [&](uint32_t who) {
      if (who == i)
        return;
      const float far2 = (walkers[who].at.toEigen() - at).squaredNorm();
      if (far2 > reach * reach)
        return;
      const Other other{far2, who};
      const auto isNearer = [](const Other &a, const Other &b) {
        return std::pair(a.far2, a.who) < std::pair(b.far2, b.who);
      };
      if (count == nearest.size() && !isNearer(other, nearest.back()))
        return;
      size_t place = count < nearest.size() ? count++ : count - 1;
      for (; place > 0 && isNearer(other, nearest[place - 1]); --place)
        nearest[place] = nearest[place - 1];
      nearest[place] = other;
    });
    for (const PhCrowdStranger &each : strangers)
      if ((each.at.toEigen() - at).norm() <
          each.radius + reach + each.velocity.norm() * foresight)
        lines.push_back(around(at, velocity, self.radius, each.at.toEigen(),
                               each.velocity.toEigen(), each.radius, foresight,
                               seconds * 4.0f, 1.0f));
    for (size_t n = 0; n < count; ++n) {
      const PhWalker &other = walkers[nearest[n].who];
      V there = other.at.toEigen();
      // In the very same place they would not know which way to go.
      if (nearest[n].far2 < 1e-8f)
        there += V(i < nearest[n].who ? 1e-3f : -1e-3f, 0.0f);
      // One that stands is not to be pushed about by all who pass.
      const float share = self.isThere == other.isThere ? 0.5f
                          : self.isThere                ? 0.15f
                                                        : 0.85f;
      lines.push_back(around(at, velocity, self.radius, there,
                             other.velocity.toEigen(), other.radius, foresight,
                             seconds * 4.0f, share));
    }
    // A little faster than they like, to get by.
    const float most = std::max(self.speed * 1.2f, 0.3f);
    V chosen;
    if (const size_t failed = within(lines, most, wanted, false, chosen);
        failed < lines.size())
      leastWrong(lines, hard, failed, most, chosen);
    V change = chosen - velocity;
    const float step = settings.acceleration * seconds;
    if (change.norm() > step)
      change *= step / change.norm();
    next[i] = velocity + change;
  };
  phSideBySide((walkers.size() + kTogether - 1) / kTogether, [&](size_t part) {
    std::vector<Line> lines;
    for (size_t i = part * kTogether;
         i < std::min((part + 1) * kTogether, walkers.size()); ++i)
      think(i, lines);
  });

  const float turning = settings.turning * std::numbers::pi_v<float> / 180.0f;
  for (size_t i = 0; i < walkers.size(); ++i) {
    PhWalker &self = walkers[i];
    if (!next[i].allFinite())
      next[i].setZero();
    V at = self.at.toEigen() + next[i] * seconds;
    // Never into what is in the way: along it, or not at all.
    if (!ground.isFree(PhVector2f(at)) && ground.isFree(self.at)) {
      const V before = self.at.toEigen();
      const V alongX(at.x(), before.y()), alongZ(before.x(), at.y());
      at = ground.isFree(PhVector2f(alongX))   ? alongX
           : ground.isFree(PhVector2f(alongZ)) ? alongZ
                                               : before;
      next[i] = (at - before) / seconds;
    }
    self.at = PhVector2f(at);
    self.velocity = PhVector2f(next[i]);
    // They look where they go, and not where a step aside takes them.
    const float pace = next[i].norm();
    if (pace > 0.1f) {
      const float off =
          turned(std::atan2(next[i].x(), next[i].y()) - self.heading);
      const float most =
          turning * seconds *
          std::min(pace / std::max(self.speed, 0.1f) * 2.0f, 1.0f);
      self.heading = turned(self.heading + std::clamp(off, -most, most));
    }
    if (self.way && !self.isThere && self.way->distance(self.at) < self.arrive)
      self.isThere = true;
  }
}
