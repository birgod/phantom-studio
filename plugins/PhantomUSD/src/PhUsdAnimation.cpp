#include "PhUsdAnimation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace pxr;

PhUsdAnimation::PhUsdAnimation(const UsdStageRefPtr &stage)
    : _start(stage->GetStartTimeCode()), _end(stage->GetEndTimeCode()),
      _perSecond(stage->GetTimeCodesPerSecond()) {
  // A range of nothing is what a file without one often says.
  _ranged = stage->HasAuthoredTimeCodeRange() && _end > _start;
  if (!(_perSecond > 0.0))
    _perSecond = 24.0;
}

std::vector<double> PhUsdAnimation::timesFor(std::vector<double> samples,
                                             bool between) const {
  if (samples.size() < 2)
    return {};
  std::ranges::sort(samples);
  if (_ranged) {
    const double first = samples.front();
    const double last = samples.back();
    std::erase_if(samples, [&](double t) { return t < _start || t > _end; });
    if (first < _start)
      samples.push_back(_start);
    if (last > _end)
      samples.push_back(_end);
    std::ranges::sort(samples);
  }
  if (between && !samples.empty()) {
    const size_t said = samples.size();
    for (size_t i = 0; i + 1 < said; ++i)
      for (double t = std::floor(samples[i]) + 1.0; t < samples[i + 1];
           t += 1.0)
        samples.push_back(t);
    std::ranges::sort(samples);
  }
  const auto same = std::ranges::unique(samples);
  samples.erase(same.begin(), same.end());
  return samples;
}

double PhUsdAnimation::start() const {
  return _ranged ? _start : std::min(clip.start(), _first);
}

double PhUsdAnimation::secondsAt(double time) const {
  return (time - start()) / _perSecond;
}

void PhUsdAnimation::finish(std::string name, Ph3dDecodeResult &out) {
  clip.finish(std::move(name), start(), _perSecond, out);
}
