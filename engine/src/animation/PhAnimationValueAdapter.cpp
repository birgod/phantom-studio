#include "animation/PhAnimationValueAdapter.hpp"

#include <array>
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
