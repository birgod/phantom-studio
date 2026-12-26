#include "output/PhThingShares.hpp"

#include <algorithm>
#include <functional>
#include <limits>

void PhThingShares::begin(size_t points) {
  _counts.assign(points, {});
  _names.clear();
  _known.clear();
}

void PhThingShares::add(const uint8_t *marks,
                        const std::vector<std::string> &names) {
  // Things may come and go from one picture to the next, and their numbers
  // with them. A name gets its number here where it is first seen.
  std::vector<uint16_t> numbers(names.size() + 1, 0);
  const auto numberOf = [&](size_t mark) -> uint16_t {
    if (mark == 0 || mark > names.size())
      return 0;
    uint16_t &number = numbers[mark];
    if (number == 0) {
      const std::string &name = names[mark - 1];
      const auto found = _known.find(name);
      if (found != _known.end()) {
        number = found->second;
      } else if (_names.size() < std::numeric_limits<uint16_t>::max()) {
        _names.push_back(name);
        number = static_cast<uint16_t>(_names.size());
        _known.emplace(name, number);
      }
    }
    return number;
  };
  for (Counts &counts : _counts) {
    const uint16_t thing = numberOf(marks[0] | marks[1] << 8);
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
