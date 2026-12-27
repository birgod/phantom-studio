#include "timeline/PhReplaced.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace PhReplaced {

namespace {

// Two key times this close are one key.
constexpr double kKeyEpsilon = 1e-6;

// All that a key is.
std::vector<double> numbersOf(const PhKeyframe &key) {
  std::vector<double> all{key.time,
                          key.value,
                          key.inTangent,
                          key.outTangent,
                          static_cast<double>(key.interp),
                          static_cast<double>(key.ease.easing),
                          key.ease.leave.x(),
                          key.ease.leave.y(),
                          key.ease.arrive.x(),
                          key.ease.arrive.y()};
  const std::vector<float> &whole = key.numbers.values();
  all.insert(all.end(), whole.begin(), whole.end());
  return all;
}

bool isWithin(const PhKeyframe &key, double from, double to) {
  return key.time > from - kKeyEpsilon && key.time < to + kKeyEpsilon;
}

// Of the keys within, every channel's: FNV-1a.
uint64_t signOf(const std::vector<PhAnimationChannel> &channels, double from,
                double to) {
  uint64_t sign = 14695981039346656037ull;
  const auto add = [&](uint64_t bits) {
    for (int i = 0; i < 8; ++i, bits >>= 8)
      sign = (sign ^ (bits & 0xff)) * 1099511628211ull;
  };
  for (const PhAnimationChannel &channel : channels) {
    for (const PhKeyframe &key : channel.keys())
      if (isWithin(key, from, to))
        for (const double number : numbersOf(key))
          add(std::bit_cast<uint64_t>(number + 0.0)); // none is -0
    add(std::numeric_limits<uint64_t>::max());
  }
  // A file has numbers with a sign.
  return sign >> 1;
}

// Where the keys of two are not the same ones, from the first of either to the
// last; nothing when all are.
std::optional<std::pair<double, double>>
apart(const std::vector<PhAnimationChannel> &a,
      const std::vector<PhAnimationChannel> &b) {
  static const std::vector<PhKeyframe> none;
  std::optional<std::pair<double, double>> all;
  const auto include = [&](const std::vector<PhKeyframe> &keys, size_t first,
                           size_t last) {
    if (first >= last)
      return;
    const double from = keys[first].time, to = keys[last - 1].time;
    all = all ? std::pair(std::min(all->first, from), std::max(all->second, to))
              : std::pair(from, to);
  };
  for (size_t c = 0; c < std::max(a.size(), b.size()); ++c) {
    const auto &one = c < a.size() ? a[c].keys() : none;
    const auto &other = c < b.size() ? b[c].keys() : none;
    const auto same = [&](const PhKeyframe &x, const PhKeyframe &y) {
      return numbersOf(x) == numbersOf(y);
    };
    const size_t least = std::min(one.size(), other.size());
    size_t first = 0, last = 0;
    while (first < least && same(one[first], other[first]))
      ++first;
    while (last < least - first &&
           same(one[one.size() - 1 - last], other[other.size() - 1 - last]))
      ++last;
    include(one, first, one.size() - last);
    include(other, first, other.size() - last);
  }
  return all;
}

} // namespace

void keep(PhAnimationTrack &property,
          const std::vector<PhAnimationChannel> &before, std::string by,
          double begin, double end, std::vector<double> way) {
  const auto where = apart(before, property.channels());
  if (!where)
    return;
  PhReplacedKeys what{std::move(by), begin, end, where->first, where->second};
  for (const PhAnimationChannel &channel : before) {
    std::vector<PhKeyframe> keys = channel.keys();
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return !isWithin(key, what.from, what.to);
    });
    what.channels.emplace_back().setKeys(std::move(keys));
  }
  what.way = std::move(way);
  what.made = signOf(property.channels(), what.from, what.to);
  auto all = property.replaced();
  all.push_back(std::move(what));
  property.setReplaced(std::move(all));
}

void note(PhAnimationTrack &property, std::string by, double begin, double end,
          std::vector<double> way, std::vector<double> rest) {
  PhReplacedKeys what{std::move(by), begin, end};
  what.way = std::move(way);
  what.rest = std::move(rest);
  renew(property, what);
  auto all = property.replaced();
  // The keys there are of one only.
  std::erase_if(all, [&](const PhReplacedKeys &other) {
    return !isKept(other) && other.begin < end - kKeyEpsilon &&
           other.end > begin + kKeyEpsilon;
  });
  all.push_back(std::move(what));
  property.setReplaced(std::move(all));
}

void renew(const PhAnimationTrack &property, PhReplacedKeys &what) {
  what.from = what.begin;
  what.to = what.end;
  what.made = signOf(property.channels(), what.from, what.to);
}

bool isKept(const PhReplacedKeys &what) { return !what.channels.empty(); }

bool isAsPut(const PhAnimationTrack &property, const PhReplacedKeys &what) {
  return signOf(property.channels(), what.from, what.to) == what.made;
}

void takeOff(PhAnimationTrack &property, size_t index) {
  auto all = property.replaced();
  const PhReplacedKeys what = std::move(all[index]);
  all.erase(all.begin() + static_cast<std::ptrdiff_t>(index));
  property.setReplaced(std::move(all));
  if (!isKept(what))
    return;
  for (size_t c = 0; c < property.channels().size(); ++c) {
    std::vector<PhKeyframe> keys = property.channels()[c].keys();
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return isWithin(key, what.from, what.to);
    });
    if (c < what.channels.size())
      keys.insert(keys.end(), what.channels[c].keys().begin(),
                  what.channels[c].keys().end());
    property.channel(c).setKeys(std::move(keys));
  }
}

std::vector<PhReplacedKeys>
carried(const PhAnimationTrack &property, const PhAnimationTrack &moved,
        double from, double to, double rate,
        const std::function<double(double)> &where) {
  // To the very time of a key that is there.
  const auto place = [&](double time) {
    const double at = where(time);
    for (const PhAnimationChannel &channel : moved.channels())
      for (const PhKeyframe &key : channel.keys())
        if (std::abs(key.time - at) < kKeyEpsilon)
          return key.time;
    return at;
  };
  const auto carry = [&](std::vector<PhAnimationChannel> channels) {
    for (PhAnimationChannel &channel : channels) {
      std::vector<PhKeyframe> keys = channel.keys();
      for (PhKeyframe &key : keys)
        if (isWithin(key, from, to)) {
          key.time = place(key.time);
          key.inTangent *= rate;
          key.outTangent *= rate;
        }
      channel.setKeys(std::move(keys));
    }
    return channels;
  };
  std::vector<PhReplacedKeys> all = property.replaced();
  // Each as it was put is what there is once those upon it are off.
  PhAnimationTrack left = property;
  std::vector<size_t> numbers(all.size());
  for (size_t i = 0; i < numbers.size(); ++i)
    numbers[i] = i;
  for (size_t i = numbers.size(); i-- > 0;) {
    if (!isAsPut(left, left.replaced()[i]))
      continue;
    PhReplacedKeys &what = all[numbers[i]];
    if (what.from > from - kKeyEpsilon && what.to < to + kKeyEpsilon) {
      what.begin = place(what.begin);
      what.end = place(what.end);
      what.from = place(what.from);
      what.to = place(what.to);
      what.channels = carry(std::move(what.channels));
      what.made = signOf(carry(left.channels()), what.from, what.to);
    }
    takeOff(left, i);
    numbers.erase(numbers.begin() + static_cast<std::ptrdiff_t>(i));
    i = numbers.size();
  }
  return all;
}

void forget(PhAnimationTrack &property) {
  // One that another is upon is as it was put once that is off.
  PhAnimationTrack left = property;
  std::vector<size_t> numbers(left.replaced().size()), kept;
  for (size_t i = 0; i < numbers.size(); ++i)
    numbers[i] = i;
  for (size_t i = numbers.size(); i-- > 0;)
    if (isAsPut(left, left.replaced()[i])) {
      kept.push_back(numbers[i]);
      takeOff(left, i);
      numbers.erase(numbers.begin() + static_cast<std::ptrdiff_t>(i));
      i = numbers.size();
    }
  if (numbers.empty())
    return;
  std::ranges::sort(kept);
  std::vector<PhReplacedKeys> all;
  for (const size_t number : kept)
    all.push_back(property.replaced()[number]);
  property.setReplaced(std::move(all));
}

} // namespace PhReplaced