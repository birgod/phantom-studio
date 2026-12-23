#include "audio/PhTapTempo.hpp"

namespace {

constexpr double kBounce = 0.05;
constexpr double kPause = 2.5;
constexpr size_t kMostTaps = 8;

// How long there is between two of evenly spaced moments that lie as near as
// can be to these.
double spacing(const std::vector<double> &moments) {
  const auto count = static_cast<double>(moments.size());
  const double middle = (count - 1.0) / 2.0;
  double along = 0.0;
  double across = 0.0;
  for (size_t i = 0; i < moments.size(); ++i) {
    const double place = static_cast<double>(i) - middle;
    along += place * (moments[i] - moments.front());
    across += place * place;
  }
  return along / across;
}

} // namespace

std::optional<double> PhTapTempo::tap(double seconds) {
  if (!_taps.empty()) {
    const double gap = seconds - _taps.back();
    if (gap >= 0.0 && gap < kBounce)
      return _taps.size() > 1 ? std::optional(60.0 / spacing(_taps))
                              : std::nullopt;
    if (gap < 0.0 || gap > kPause) {
      _taps.clear();
    } else if (_taps.size() > 1) {
      const double ratio = gap / spacing(_taps);
      if (ratio < 0.7 || ratio > 1.4)
        _taps.erase(_taps.begin(), _taps.end() - 1);
    }
  }
  _taps.push_back(seconds);
  if (_taps.size() > kMostTaps)
    _taps.erase(_taps.begin());
  if (_taps.size() < 2)
    return std::nullopt;
  return 60.0 / spacing(_taps);
}
