#include "cv/PhLineCounting.hpp"

#include "core/PhString.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhObjectDetection.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

std::vector<std::vector<std::string>>
phClassGroups(const std::string &classes) {
  std::vector<std::vector<std::string>> groups;
  for (const auto part : PhString::split(classes, ',')) {
    std::vector<std::string> group;
    for (const auto member : PhString::split(part, '/'))
      if (const auto name = PhString::trim(member); !name.empty())
        group.push_back(PhString::toLower(name));
    if (!group.empty())
      groups.push_back(std::move(group));
  }
  return groups;
}

namespace {

struct Side {
  int side = 0; // -1 left of the line, 1 right, 0 not yet either
  PhVector2f at = PhVector2f(0.0f, 0.0f); // where it last was on that side
  std::map<int, float> foundAs;           // class -> scores summed
};

} // namespace

struct PhLineCounter::Impl {
  PhLineCounterOptions options;
  std::vector<std::vector<std::string>> groups;

  std::unordered_map<int, Side> sides;
  std::map<int, std::pair<int, int>> tally;
  int forward = 0, backward = 0;
  std::vector<PhLineCrossing> crossings;

  // What it was found as decides whether it counts, and as what.
  void crossed(int id, const Side &s, bool isForward) {
    float total = 0.0f;
    std::vector<float> groupWeight(groups.size(), 0.0f);
    // Of each group, and of no group: the class found as most.
    std::vector<std::pair<int, float>> groupMost(groups.size(), {-1, 0.0f});
    std::pair<int, float> otherMost{-1, 0.0f}, anyMost{-1, 0.0f};
    for (const auto &[label, weight] : s.foundAs) {
      total += weight;
      if (weight > anyMost.second)
        anyMost = {label, weight};
      const std::string name =
          PhString::toLower(phClassName(options.names, label));
      bool inGroup = false;
      for (size_t g = 0; g < groups.size(); ++g)
        if (std::ranges::find(groups[g], name) != groups[g].end()) {
          inGroup = true;
          groupWeight[g] += weight;
          if (weight > groupMost[g].second)
            groupMost[g] = {label, weight};
        }
      if (!inGroup && weight > otherMost.second)
        otherMost = {label, weight};
    }
    if (total <= 0.0f)
      return;
    bool counts = groups.empty();
    int label = anyMost.first;
    if (!groups.empty()) {
      const auto best = std::ranges::max_element(groupWeight);
      const size_t g = static_cast<size_t>(best - groupWeight.begin());
      counts = *best > 0.0f && *best >= options.minShare * total;
      // One that does not count is tallied as what it was found as most of
      // what is in no group, when there is any.
      label =
          counts || otherMost.first < 0 ? groupMost[g].first : otherMost.first;
    }
    auto &[f, b] = tally[label];
    ++(isForward ? f : b);
    if (counts)
      ++(isForward ? forward : backward);
    crossings.push_back({id, label, isForward, counts});
  }
};

PhLineCounter::PhLineCounter(const PhLineCounterOptions &options)
    : _impl(std::make_unique<Impl>()) {
  setOptions(options);
}

PhLineCounter::~PhLineCounter() = default;

const PhLineCounterOptions &PhLineCounter::options() const {
  return _impl->options;
}

void PhLineCounter::setOptions(const PhLineCounterOptions &options) {
  if (options.classes != _impl->options.classes || _impl->groups.empty())
    _impl->groups = phClassGroups(options.classes);
  _impl->options = options;
}

std::pair<float, float> PhLineCounter::place(const PhVector2f &start,
                                             const PhVector2f &end,
                                             const PhVector2f &p) {
  const PhVector2f d = end - start;
  const float length = std::hypot(d.x(), d.y());
  if (length <= 0.0f)
    return {0.0f, -1.0f};
  const PhVector2f v = p - start;
  // y grows downwards: right of the way along is d turned clockwise.
  const float right = (d.x() * v.y() - d.y() * v.x()) / length;
  const float along = (d.x() * v.x() + d.y() * v.y()) / (length * length);
  return {right, along};
}

const std::vector<PhLineCrossing> &
PhLineCounter::update(std::span<const PhTrackedDetection> tracks) {
  Impl &impl = *_impl;
  const PhLineCounterOptions &o = impl.options;
  impl.crossings.clear();
  std::set<int> present;
  for (const PhTrackedDetection &t : tracks) {
    present.insert(t.id);
    // Where it was found, not where it is expected to be.
    if (!t.seen)
      continue;
    Side &s = impl.sides[t.id];
    s.foundAs[t.foundAs >= 0 ? t.foundAs : t.label] +=
        std::max(t.score, 1e-3f);

    const PhVector2f p(t.x + 0.5f * t.width, t.y + o.anchor * t.height);
    const auto [right, along] = place(o.start, o.end, p);
    const int now = right > o.margin ? 1 : right < -o.margin ? -1 : 0;
    if (now == 0)
      continue;
    if (s.side != 0 && now != s.side) {
      // Between the line's ends: where the way from one side to the other
      // meets it.
      const auto [before, beforeAlong] = place(o.start, o.end, s.at);
      const float f = before / (before - right);
      const float meets = beforeAlong + f * (along - beforeAlong);
      if (meets >= 0.0f && meets <= 1.0f && t.hits >= o.minHits)
        impl.crossed(t.id, s, now > 0);
    }
    s.side = now;
    s.at = p;
  }
  std::erase_if(impl.sides, [&](const auto &entry) {
    return !present.contains(entry.first);
  });
  return impl.crossings;
}

int PhLineCounter::forwardCount() const { return _impl->forward; }
int PhLineCounter::backwardCount() const { return _impl->backward; }
const std::map<int, std::pair<int, int>> &PhLineCounter::tally() const {
  return _impl->tally;
}

void PhLineCounter::resetCounts() {
  _impl->tally.clear();
  _impl->forward = 0;
  _impl->backward = 0;
  _impl->crossings.clear();
}

void PhLineCounter::reset() {
  resetCounts();
  _impl->sides.clear();
}
