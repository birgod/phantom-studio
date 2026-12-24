#include "animation/PhTimelineTake.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "animation/PhTimeline.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace {

using Sample = PhTimelineTake::Sample;

// How far a value may be off what was taken down, of all it went through.
constexpr double kTolerance = 0.005;
constexpr double kTimeEpsilon = 1e-6;

// Those of `samples` that straight lines between them show all of.
std::vector<size_t> cornersOf(std::span<const Sample> samples) {
  const size_t channels = samples.front().numbers.size();
  std::vector<double> off(channels);
  for (size_t c = 0; c < channels; ++c) {
    double low = samples.front().numbers[c];
    double high = low;
    for (const Sample &sample : samples) {
      low = std::min(low, sample.numbers[c]);
      high = std::max(high, sample.numbers[c]);
    }
    off[c] = std::max((high - low) * kTolerance, 1e-9);
  }

  std::vector<bool> kept(samples.size());
  kept.front() = kept.back() = true;
  std::vector<std::pair<size_t, size_t>> open{{0, samples.size() - 1}};
  while (!open.empty()) {
    const auto [from, to] = open.back();
    open.pop_back();
    const Sample &a = samples[from];
    const Sample &b = samples[to];
    double worst = 1.0;
    size_t at = 0;
    for (size_t i = from + 1; i < to; ++i) {
      const double u = (samples[i].time - a.time) / (b.time - a.time);
      for (size_t c = 0; c < channels; ++c) {
        const double line = std::lerp(a.numbers[c], b.numbers[c], u);
        if (const double by = std::abs(samples[i].numbers[c] - line) / off[c];
            by > worst) {
          worst = by;
          at = i;
        }
      }
    }
    if (at == 0)
      continue;
    kept[at] = true;
    open.emplace_back(from, at);
    open.emplace_back(at, to);
  }

  std::vector<size_t> corners;
  for (size_t i = 0; i < kept.size(); ++i)
    if (kept[i])
      corners.push_back(i);
  return corners;
}

// The same of each run with as many numbers in one as in the next: a path that
// got more points goes there at once.
std::vector<size_t> cornersOfEach(std::span<const Sample> samples) {
  std::vector<size_t> corners;
  for (size_t begin = 0; begin < samples.size();) {
    size_t end = begin + 1;
    while (end < samples.size() &&
           samples[end].numbers.size() == samples[begin].numbers.size())
      ++end;
    for (const size_t i : cornersOf(samples.subspan(begin, end - begin)))
      corners.push_back(begin + i);
    begin = end;
  }
  return corners;
}

// Those that hold something else than the one before.
std::vector<size_t> stepsOf(std::span<const Sample> samples) {
  std::vector<size_t> steps{0};
  for (size_t i = 1; i < samples.size(); ++i)
    if (samples[i].numbers != samples[steps.back()].numbers)
      steps.push_back(i);
  return steps;
}

void writeInto(PhTimelineClip &clip, const PhTimelineTake &take,
               std::span<const Sample> samples) {
  PhAnimationTrack &track = clip.animation.track(take.path, take.typeName);
  const PhAnimationValueAdapter &adapter = *track.adapter();
  const size_t count = adapter.isWhole() ? 1 : samples.front().numbers.size();
  track.ensureChannels(count);
  const double from = clip.localTime(samples.front().time);
  const double to = clip.localTime(samples.back().time);
  const PhKeyInterp held = adapter.recordedInterp();
  const PhKeyInterp interp =
      held == PhKeyInterp::Constant ? held : PhKeyInterp::Linear;
  const std::vector<size_t> at = interp == PhKeyInterp::Constant
                                     ? stepsOf(samples)
                                     : cornersOfEach(samples);
  for (size_t c = 0; c < count; ++c) {
    std::vector<PhKeyframe> keys = track.channel(c).keys();
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.time > from - kTimeEpsilon && key.time < to + kTimeEpsilon;
    });
    for (const size_t i : at) {
      const double time = std::max(clip.localTime(samples[i].time), 0.0);
      if (adapter.isWhole())
        keys.push_back(
            adapter.keysOf(samples[i].numbers, time, interp).front());
      else
        keys.emplace_back(time, samples[i].numbers[c], interp);
    }
    track.channel(c).setKeys(std::move(keys));
  }
  // One with a length of its own plays no keys past it.
  if (clip.animation.duration() > 0.0 && clip.animation.duration() < to)
    clip.animation.setDuration(to);
}

} // namespace

bool PhTimelineTake::writeTo(PhTimeline &timeline) const {
  auto tracks = timeline.tracks();
  const auto track = std::ranges::find_if(tracks, [&](const auto &each) {
    return each.keys(path) && each.target == target;
  });
  if (track == tracks.end() || samples.empty())
    return false;
  const std::span<const Sample> all(samples);
  for (size_t begin = 0; begin < all.size();) {
    // As much of it as goes into the same clip.
    const int clip = track->clipForKey(all[begin].time);
    size_t end = begin + 1;
    while (end < all.size() && track->clipForKey(all[end].time) == clip)
      ++end;
    track->clipToKeyAt(all[begin].time);
    writeInto(track->clipToKeyAt(all[end - 1].time), *this,
              all.subspan(begin, end - begin));
    begin = end;
  }
  timeline.setTracks(std::move(tracks));
  return true;
}