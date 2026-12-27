#include "output/PhThingShares.hpp"

#include <algorithm>
#include <functional>
#include <limits>

void PhThingShares::begin(size_t points) {
  _counts.assign(points, {});
  _names.clear();
  _known.clear();
}

uint16_t PhThingShares::numberOf(const std::string &name) {
  if (const auto found = _known.find(name); found != _known.end())
    return found->second;
  if (_names.size() >= std::numeric_limits<uint16_t>::max())
    return 0;
  _names.push_back(name);
  const auto number = static_cast<uint16_t>(_names.size());
  _known.emplace(name, number);
  return number;
}

void PhThingShares::add(const uint8_t *marks,
                        const std::vector<std::string> &names) {
  // Things may come and go from one picture to the next, and their numbers
  // with them. A name gets its number here where it is first seen.
  std::vector<uint16_t> numbers(names.size() + 1, 0);
  const auto numberAt = [&](size_t mark) -> uint16_t {
    if (mark == 0 || mark > names.size())
      return 0;
    uint16_t &number = numbers[mark];
    if (number == 0)
      number = numberOf(names[mark - 1]);
    return number;
  };
  for (Counts &counts : _counts) {
    const uint16_t thing = numberAt(marks[0] | marks[1] << 8);
    marks += 4;
    if (thing == 0)
      continue;
    for (auto &slot : counts) {
      if (slot.samples > 0 && slot.thing != thing)
        continue;
      slot.thing = thing;
      ++slot.samples;
      break;
    }
  }
}

void PhThingShares::addCovers(const uint8_t *covers,
                              std::span<const std::string> names) {
  std::array<uint16_t, 3> numbers{};
  for (Counts &counts : _counts) {
    for (size_t i = 0; i < names.size() && i < numbers.size(); ++i) {
      const uint16_t part = covers[i];
      if (part == 0)
        continue;
      if (numbers[i] == 0 && (numbers[i] = numberOf(names[i])) == 0)
        continue;
      // Its own slot or a free one; else the least there is makes room.
      auto *into = counts.data();
      for (auto &slot : counts) {
        if (slot.samples == 0 || slot.thing == numbers[i]) {
          into = &slot;
          break;
        }
        if (slot.samples < into->samples)
          into = &slot;
      }
      if (into->samples > 0 && into->thing != numbers[i]) {
        if (into->samples >= part)
          continue;
        *into = {};
      }
      into->thing = numbers[i];
      into->samples = static_cast<uint16_t>(into->samples + part);
    }
    covers += 4;
  }
}

void PhThingShares::end() {
  constexpr size_t kMost = PhMoviePasses::MostThings;
  static_assert(kMost <= Slots);
  _shares.resize(_counts.size() * kMost);
  auto *out = _shares.data();
  for (Counts &counts : _counts) {
    if (counts[1].samples > 0)
      std::ranges::stable_sort(counts, std::greater{},
                               &PhMoviePasses::Share::samples);
    std::copy_n(counts.begin(), kMost, out);
    out += kMost;
  }
}
