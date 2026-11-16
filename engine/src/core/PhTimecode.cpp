#include "core/PhTimecode.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

bool isPulledDown(PhFrameRate rate) {
  switch (rate) {
  case PhFrameRate::Fps_2398:
  case PhFrameRate::Fps_2997:
  case PhFrameRate::Fps_4795:
  case PhFrameRate::Fps_5994:
  case PhFrameRate::Fps_9590:
  case PhFrameRate::Fps_11988:
    return true;
  default:
    return false;
  }
}

int64_t wrapped(int64_t frame, int64_t day) {
  if (day <= 0)
    return 0;
  frame %= day;
  return frame < 0 ? frame + day : frame;
}

} // namespace

PhTimecode::PhTimecode(int hours, int minutes, int seconds, int frames,
                       PhFrameRate rate, bool dropFrame)
    : _hours(hours), _minutes(minutes), _seconds(seconds), _frames(frames),
      _rate(rate), _dropFrame(dropFrame) {}

int PhTimecode::nominalFps() const {
  const double fps = ratio().toFps();
  return std::max(1, static_cast<int>(std::lround(fps)));
}

PhFrameRatio PhTimecode::ratio() const {
  return phFrameRateToRatio(_rate, _customFps);
}

int PhTimecode::droppedLabels() const {
  if (!_dropFrame || !isPulledDown(_rate))
    return 0;
  // Two a minute for every 30 frames a second: 29.97 drops 2, 59.94 drops 4.
  const int n = nominalFps();
  return n % 30 == 0 ? n / 15 : 0;
}

bool PhTimecode::isDropFrame() const { return droppedLabels() > 0; }

int64_t PhTimecode::framesPerDay() const {
  const int64_t n = nominalFps();
  const int64_t d = droppedLabels();
  return 24 * 6 * (600 * n - 9 * d);
}

bool PhTimecode::isValid() const {
  const int n = nominalFps();
  if (_hours < 0 || _hours > 23 || _minutes < 0 || _minutes > 59 ||
      _seconds < 0 || _seconds > 59 || _frames < 0 || _frames >= n)
    return false;
  const int d = droppedLabels();
  return !(d > 0 && _seconds == 0 && _minutes % 10 != 0 && _frames < d);
}

int64_t PhTimecode::toFrameNumber() const {
  const int64_t n = nominalFps();
  const int64_t d = droppedLabels();
  const int64_t totalMinutes = int64_t{_hours} * 60 + _minutes;
  const int64_t labels =
      (int64_t{_hours} * 3600 + int64_t{_minutes} * 60 + _seconds) * n +
      _frames;
  return labels - d * (totalMinutes - totalMinutes / 10);
}

PhTimecode PhTimecode::fromFrameNumber(int64_t frame, PhFrameRate rate,
                                       bool dropFrame, float customFps) {
  PhTimecode tc;
  tc._rate = rate;
  tc._customFps = customFps;
  tc._dropFrame = dropFrame;
  const int64_t n = tc.nominalFps();
  const int64_t d = tc.droppedLabels();
  frame = wrapped(frame, tc.framesPerDay());
  if (d > 0) {
    // Put the skipped labels back so the count reads as a plain one.
    const int64_t perMinute = 60 * n - d;
    const int64_t perTenMinutes = 600 * n - 9 * d;
    const int64_t tens = frame / perTenMinutes;
    const int64_t rest = frame % perTenMinutes;
    frame += 9 * d * tens;
    if (rest > d)
      frame += d * ((rest - d) / perMinute);
  }
  tc._frames = static_cast<int>(frame % n);
  const int64_t totalSeconds = frame / n;
  tc._seconds = static_cast<int>(totalSeconds % 60);
  tc._minutes = static_cast<int>((totalSeconds / 60) % 60);
  tc._hours = static_cast<int>((totalSeconds / 3600) % 24);
  return tc;
}

double PhTimecode::toSeconds() const {
  const PhFrameRatio r = ratio();
  if (r.numerator <= 0)
    return 0.0;
  return static_cast<double>(toFrameNumber()) * r.denominator / r.numerator;
}

PhTimecode PhTimecode::fromSeconds(double seconds, PhFrameRate rate,
                                   bool dropFrame, float customFps) {
  const PhFrameRatio r = phFrameRateToRatio(rate, customFps);
  const double frames =
      r.denominator > 0 ? seconds * r.numerator / r.denominator : 0.0;
  // A hair over, so a time computed from a frame number lands on it.
  return fromFrameNumber(static_cast<int64_t>(std::floor(frames + 1e-6)), rate,
                         dropFrame, customFps);
}

PhTimecode PhTimecode::plusFrames(int64_t frames) const {
  PhTimecode tc =
      fromFrameNumber(toFrameNumber() + frames, _rate, _dropFrame, _customFps);
  tc._userBits = _userBits;
  return tc;
}

int64_t PhTimecode::framesSince(const PhTimecode &other) const {
  const int64_t day = framesPerDay();
  int64_t diff = wrapped(toFrameNumber() - other.toFrameNumber(), day);
  if (diff > day / 2)
    diff -= day;
  return diff;
}

std::string PhTimecode::toString() const {
  char text[32];
  std::snprintf(text, sizeof text, "%02d:%02d:%02d%c%0*d", _hours, _minutes,
                _seconds, isDropFrame() ? ';' : ':', nominalFps() > 100 ? 3 : 2,
                _frames);
  return text;
}

PhTimecode PhTimecode::fromString(const std::string &text, PhFrameRate rate,
                                  bool dropFrame) {
  PhTimecode tc;
  tc._rate = rate;
  tc._dropFrame = dropFrame;
  std::vector<std::string> groups;
  char lastSeparator = 0;
  std::string digits;
  bool bad = false;
  for (const char c : text) {
    if (c >= '0' && c <= '9') {
      digits += c;
    } else if (c == ':' || c == ';' || c == '.' || c == ',') {
      if (digits.empty())
        bad = true;
      groups.push_back(digits);
      digits.clear();
      lastSeparator = c;
    } else if (c != ' ' && c != '\t') {
      bad = true;
    }
  }
  if (!digits.empty())
    groups.push_back(digits);
  // "01000000": eight digits with nothing between them.
  if (groups.size() == 1 && groups[0].size() == 8) {
    const std::string all = groups[0];
    groups = {all.substr(0, 2), all.substr(2, 2), all.substr(4, 2),
              all.substr(6, 2)};
  }
  if (bad || groups.empty() || groups.size() > 4) {
    tc._frames = -1;
    return tc;
  }
  if (lastSeparator == ';' || lastSeparator == '.' || lastSeparator == ',')
    tc._dropFrame = true;
  int fields[4] = {0, 0, 0, 0}; // frames, seconds, minutes, hours
  for (size_t i = 0; i < groups.size(); ++i) {
    const std::string &g = groups[groups.size() - 1 - i];
    if (g.empty() || g.size() > 3) {
      tc._frames = -1;
      return tc;
    }
    fields[i] = std::stoi(g);
  }
  tc._frames = fields[0];
  tc._seconds = fields[1];
  tc._minutes = fields[2];
  tc._hours = fields[3];
  return tc;
}

bool PhTimecode::operator==(const PhTimecode &other) const {
  return _hours == other._hours && _minutes == other._minutes &&
         _seconds == other._seconds && _frames == other._frames &&
         _rate == other._rate && isDropFrame() == other.isDropFrame() &&
         (_rate != PhFrameRate::Fps_Custom || _customFps == other._customFps);
}

PhFrameRate phGuessTimecodeRate(int nominalFps, bool dropFrame,
                                bool pulledDown) {
  const bool slow = dropFrame || pulledDown;
  switch (nominalFps) {
  case 24:
    return slow ? PhFrameRate::Fps_2398 : PhFrameRate::Fps_24;
  case 25:
    return PhFrameRate::Fps_25;
  case 30:
    return slow ? PhFrameRate::Fps_2997 : PhFrameRate::Fps_30;
  case 48:
    return slow ? PhFrameRate::Fps_4795 : PhFrameRate::Fps_48;
  case 50:
    return PhFrameRate::Fps_50;
  case 60:
    return slow ? PhFrameRate::Fps_5994 : PhFrameRate::Fps_60;
  default:
    return PhFrameRate::Fps_Custom;
  }
}

PhFrameRate phTimecodeFrameRate(PhTimecodeRate rate) {
  switch (rate) {
  case PhTimecodeRate::Fps_2398:
    return PhFrameRate::Fps_2398;
  case PhTimecodeRate::Fps_24:
    return PhFrameRate::Fps_24;
  case PhTimecodeRate::Fps_25:
    return PhFrameRate::Fps_25;
  case PhTimecodeRate::Fps_2997_Drop:
  case PhTimecodeRate::Fps_2997:
    return PhFrameRate::Fps_2997;
  case PhTimecodeRate::Fps_30:
    break;
  }
  return PhFrameRate::Fps_30;
}

bool phTimecodeDropFrame(PhTimecodeRate rate) {
  return rate == PhTimecodeRate::Fps_2997_Drop;
}

PhTimecodeRate phTimecodeRateOf(PhFrameRate rate, bool dropFrame) {
  switch (rate) {
  case PhFrameRate::Fps_2398:
  case PhFrameRate::Fps_4795:
    return PhTimecodeRate::Fps_2398;
  case PhFrameRate::Fps_24:
  case PhFrameRate::Fps_48:
  case PhFrameRate::Fps_96:
    return PhTimecodeRate::Fps_24;
  case PhFrameRate::Fps_25:
  case PhFrameRate::Fps_50:
  case PhFrameRate::Fps_100:
    return PhTimecodeRate::Fps_25;
  case PhFrameRate::Fps_2997:
  case PhFrameRate::Fps_5994:
  case PhFrameRate::Fps_9590:
  case PhFrameRate::Fps_11988:
    return dropFrame ? PhTimecodeRate::Fps_2997_Drop : PhTimecodeRate::Fps_2997;
  default:
    return PhTimecodeRate::Fps_30;
  }
}

PH_REGISTRATION {
  PhEnum<PhTimecodeRate>("TimecodeRate")
      .module("Core")
      .value("Fps_2398", PhTimecodeRate::Fps_2398)
      .value("Fps_24", PhTimecodeRate::Fps_24)
      .value("Fps_25", PhTimecodeRate::Fps_25)
      .value("Fps_2997_Drop", PhTimecodeRate::Fps_2997_Drop)
      .value("Fps_2997", PhTimecodeRate::Fps_2997)
      .value("Fps_30", PhTimecodeRate::Fps_30);

  PhType<PhTimecode>("Timecode")
      .module("Core")
      .constructor<>()
      .constructor<int, int, int, int>()
      .property(
          "hours", [](const PhTimecode &t) { return t.hours(); },
          [](PhTimecode &t, int v) { t.setHours(v); })
      .property(
          "minutes", [](const PhTimecode &t) { return t.minutes(); },
          [](PhTimecode &t, int v) { t.setMinutes(v); })
      .property(
          "seconds", [](const PhTimecode &t) { return t.seconds(); },
          [](PhTimecode &t, int v) { t.setSeconds(v); })
      .property(
          "frames", [](const PhTimecode &t) { return t.frames(); },
          [](PhTimecode &t, int v) { t.setFrames(v); })
      .property(
          "rate",
          [](const PhTimecode &t) { return static_cast<int>(t.rate()); },
          [](PhTimecode &t, int v) { t.setRate(static_cast<PhFrameRate>(v)); })
      .meta(PhMeta::Enum, "FrameRate")
      .property(
          "customFps", [](const PhTimecode &t) { return t.customFps(); },
          [](PhTimecode &t, float v) { t.setCustomFps(v); })
      .property(
          "dropFrame", [](const PhTimecode &t) { return t.dropFrame(); },
          [](PhTimecode &t, bool v) { t.setDropFrame(v); })
      .property(
          "userBits",
          [](const PhTimecode &t) {
            return static_cast<int64_t>(t.userBits());
          },
          [](PhTimecode &t, int64_t v) {
            t.setUserBits(static_cast<uint32_t>(v));
          })
      .method("isValid", &PhTimecode::isValid)
      .method("nominalFps", &PhTimecode::nominalFps)
      .method("toFrameNumber", &PhTimecode::toFrameNumber)
      .method("toSeconds", &PhTimecode::toSeconds)
      .method("toString", &PhTimecode::toString)
      .method("plusFrames", &PhTimecode::plusFrames)
      .method("framesSince", &PhTimecode::framesSince)
      .static_method("fromString", &PhTimecode::fromString)
      .static_method("fromFrameNumber", &PhTimecode::fromFrameNumber)
      .static_method("fromSeconds", &PhTimecode::fromSeconds);
}
