#include "network/PhShowVariables.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraphValue.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhShowGroup.hpp"
#include "network/PhShowPlayback.hpp"

#include <cmath>
#include <utility>

namespace {

constexpr uint8_t kAnimated = 0x01;
constexpr uint8_t kFades = 0x02;
constexpr uint8_t kSwitches = 0x04;

} // namespace

std::string PhShowVariables::toBytes(const Settings &settings) {
  PhShowWriter bytes;
  bytes.number(static_cast<uint32_t>(settings.size()));
  for (const auto &setting : settings) {
    const bool fades = setting.seconds > 0.0;
    bytes.text(setting.name);
    bytes.number(static_cast<uint8_t>((setting.isAnimated ? kAnimated : 0) |
                                      (fades ? kFades : 0) |
                                      (setting.switches ? kSwitches : 0)));
    bytes.text<uint32_t>(phValueJson(setting.value));
    if (fades)
      bytes.number(setting.seconds)
          .number(setting.startNs)
          .number(static_cast<uint8_t>(setting.easing))
          .text<uint32_t>(phValueJson(setting.before));
  }
  return bytes.take();
}

std::optional<PhShowVariables::Settings>
PhShowVariables::fromBytes(std::string_view bytes, int64_t offsetNs) {
  PhShowReader reader(bytes);
  Settings settings;
  const auto valueOf = [](const std::string &json) {
    return phValueFromJson(json).value_or(PhVariant());
  };
  for (auto left = reader.number<uint32_t>(); left > 0; --left) {
    PhVariablesResource::Setting setting;
    setting.name = reader.text();
    const auto flags = reader.number<uint8_t>();
    setting.isAnimated = (flags & kAnimated) != 0;
    setting.switches = (flags & kSwitches) != 0;
    setting.value = valueOf(reader.text<uint32_t>());
    if ((flags & kFades) != 0) {
      setting.seconds = reader.number<double>();
      setting.startNs = reader.number<int64_t>() - offsetNs;
      const auto easing = reader.number<uint8_t>();
      setting.before = valueOf(reader.text<uint32_t>());
      if (!std::isfinite(setting.seconds) ||
          easing > static_cast<uint8_t>(PhTweenEasing::EaseInOutCubic))
        return std::nullopt;
      setting.easing = static_cast<PhTweenEasing>(easing);
    }
    if (!reader.isWhole())
      return std::nullopt;
    settings.push_back(std::move(setting));
  }
  return reader.isWhole() ? std::optional(std::move(settings)) : std::nullopt;
}

void PhShowVariables::lead(PhShowGroup &group) {
  const auto now = Clock::now();
  const uint64_t changes = PhVariablesResource::changes();
  // One that is gone changes nothing any more.
  if (changes == _told && now < _nextLook)
    return;
  _told = changes;
  _nextLook = now + std::chrono::seconds(1);
  std::map<uint64_t, bool> shared;
  for (const auto &variables : PhVariablesResource::all()) {
    if (!variables->sharedInShow() || variables->id().empty())
      continue;
    const uint64_t key = phShowKey(variables->id());
    const bool fits = group.share(key, toBytes(variables->settings()));
    const auto before = _shared.find(key);
    if (!fits && (before == _shared.end() || before->second))
      PH_LOG_WARN("Show Group: '{}' holds more than {} KB, too much to have it "
                  "the same on all machines",
                  variables->name(), PhShowGroup::kLongestValues / 1024);
    shared[key] = fits;
  }
  for (const auto &[key, fits] : _shared)
    if (!shared.contains(key))
      group.share(key, {});
  _shared = std::move(shared);
}

void PhShowVariables::follow(const PhShowGroup &group) {
  _follows = true;
  const uint64_t changes = group.sharedChanges();
  if (changes != _heardChanges) {
    _heardChanges = changes;
    const int64_t here = PhHostClock::now();
    const int64_t offset = group.leaderTime(here) - here;
    std::map<uint64_t, Heard> heard;
    for (const PhShowValues &values : group.shared()) {
      const auto before = _heard.find(values.key);
      if (before != _heard.end() &&
          before->second.revision == values.revision) {
        heard[values.key] = std::move(before->second);
        continue;
      }
      auto settings = fromBytes(*values.bytes, offset);
      if (!settings)
        continue;
      Heard &one = heard[values.key];
      one.revision = values.revision;
      one.settings = std::move(*settings);
      for (const auto &setting : one.settings)
        one.isAnimated |= setting.isAnimated;
    }
    _heard = std::move(heard);
  }
  // One may have been loaded, or edited, since the leader spoke of it.
  const auto now = Clock::now();
  const bool looksAgain = now >= _nextLook;
  if (looksAgain)
    _nextLook = now + std::chrono::seconds(1);
  for (const auto &variables : PhVariablesResource::all()) {
    const auto found = _heard.find(phShowKey(variables->id()));
    if (found == _heard.end() || !variables->sharedInShow())
      variables->letGo();
    else if (found->second.isNew || found->second.isAnimated || looksAgain ||
             !variables->isFollowing())
      variables->follow(found->second.settings);
  }
  for (auto &[key, one] : _heard)
    one.isNew = false;
}

void PhShowVariables::leave() {
  if (_follows)
    for (const auto &variables : PhVariablesResource::all())
      variables->letGo();
  *this = {};
}
