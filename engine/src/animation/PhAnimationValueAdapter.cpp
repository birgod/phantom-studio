#include "animation/PhAnimationValueAdapter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

PhVariant
PhAnimationValueAdapter::sample(const std::vector<PhAnimationChannel> &channels,
                                double time) const {
  const int n = channelCount();
  std::array<double, 8> values{}; // no adapter exceeds 8 channels
  for (int i = 0; i < n; ++i) {
    if (static_cast<size_t>(i) < channels.size())
      values[static_cast<size_t>(i)] =
          channels[static_cast<size_t>(i)].evaluate(time);
  }
  return compose(
      std::span<const double>(values.data(), static_cast<size_t>(n)));
}

PhVariant PhAnimationValueAdapter::blend(const PhVariant &from,
                                         const PhVariant &to,
                                         double part) const {
  if (isWhole())
    return to;
  std::vector<double> numbers = numbersOf(from);
  const std::vector<double> ends = numbersOf(to);
  for (size_t i = 0; i < numbers.size(); ++i)
    numbers[i] = std::lerp(numbers[i], ends[i], part);
  return compose(numbers);
}

std::vector<double>
PhAnimationValueAdapter::numbersOf(const PhVariant &value) const {
  std::vector<double> numbers(static_cast<size_t>(channelCount()));
  decompose(value, numbers);
  return numbers;
}

std::vector<PhKeyframe>
PhAnimationValueAdapter::keysOf(std::span<const double> numbers, double time,
                                PhKeyInterp interp) const {
  std::vector<PhKeyframe> keys(static_cast<size_t>(channelCount()),
                               PhKeyframe(time, 0.0, interp));
  if (isWhole())
    keys.front().numbers = PhKeyNumbers({numbers.begin(), numbers.end()});
  else
    for (size_t i = 0; i < std::min(keys.size(), numbers.size()); ++i)
      keys[i].value = numbers[i];
  return keys;
}

namespace {
std::unordered_map<std::string, std::shared_ptr<PhAnimationValueAdapter>> &
registry() {
  static std::unordered_map<std::string,
                            std::shared_ptr<PhAnimationValueAdapter>>
      map;
  return map;
}

// Numeric scalar fallback so any float/double/int/enum property animates with
// no dedicated adapter.
class ScalarFallbackAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 1; }
  const char *channelName(int) const override { return "value"; }
  void decompose(const PhVariant &value, std::span<double> out) const override {
    out[0] = value.isBool() ? (value.toBool() ? 1.0 : 0.0) : value.toReal();
  }
  PhVariant compose(std::span<const double> in) const override {
    return PhVariant(in[0]);
  }
};
} // namespace

void PhAnimationAdapterRegistry::registerAdapter(
    const std::string &typeName,
    std::shared_ptr<PhAnimationValueAdapter> adapter) {
  registry()[typeName] = std::move(adapter);
}

PhAnimationValueAdapter *PhAnimationAdapterRegistry::scalarFallback() {
  static auto fallback = std::make_shared<ScalarFallbackAdapter>();
  return fallback.get();
}

PhAnimationValueAdapter *
PhAnimationAdapterRegistry::find(const std::string &typeName) {
  auto it = registry().find(typeName);
  if (it != registry().end())
    return it->second.get();
  return nullptr;
}
