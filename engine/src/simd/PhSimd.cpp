#include "simd/PhSimd.hpp"

#include "core/PhLog.hpp"
#include "os/PhEnvironment.hpp"
#include "simd/PhSimdTargets.hpp"

#include <atomic>
#include <mutex>

#include <hwy/highway.h>
#include <hwy/targets.h>

namespace {

std::atomic<bool> enabled{true};

std::vector<int64_t> compiledTargets() {
  std::vector<int64_t> targets;
  hwy::SetSupportedTargetsForTest(0);
  for (int64_t bits = hwy::SupportedTargets() & HWY_TARGETS; bits != 0;
       bits &= bits - 1)
    targets.push_back(bits & ~(bits - 1));
  return targets;
}

// What the process runs on, decided once: the best, or PH_SIMD_TARGET.
void decideOnce() {
  static std::once_flag once;
  std::call_once(once, [] {
    const auto asked = PhEnvironment::get("PH_SIMD_TARGET");
    // Not through phSimdTarget(), which would wait on this very call.
    if (asked && !phSimdUseTarget(*asked))
      PH_LOG_WARN("PH_SIMD_TARGET={} is not a set this machine has; using "
                  "the best ({})",
                  *asked, phSimdTargets().front());
  });
}

} // namespace

std::string phSimdTarget() {
  decideOnce();
  if (!enabled.load(std::memory_order_relaxed))
    return "scalar";
  const int64_t targets = hwy::SupportedTargets() & HWY_TARGETS;
  return hwy::TargetName(targets & ~(targets - 1));
}

std::vector<std::string> phSimdTargets() {
  std::vector<std::string> names;
  const int64_t forced = hwy::SupportedTargets();
  for (int64_t target : compiledTargets())
    names.push_back(hwy::TargetName(target));
  // Listing them lifted any target being forced; put it back.
  if (forced != hwy::SupportedTargets())
    hwy::SetSupportedTargetsForTest(forced);
  names.push_back("scalar");
  return names;
}

bool phSimdUseTarget(std::string_view name) {
  if (name.empty()) {
    hwy::SetSupportedTargetsForTest(0);
    enabled = true;
    return true;
  }
  if (name == "scalar") {
    enabled = false;
    return true;
  }
  for (int64_t target : compiledTargets())
    if (name == hwy::TargetName(target)) {
      hwy::SetSupportedTargetsForTest(target);
      enabled = true;
      return true;
    }
  return false;
}

bool phSimdEnabled() {
  decideOnce();
  return enabled.load(std::memory_order_relaxed);
}
