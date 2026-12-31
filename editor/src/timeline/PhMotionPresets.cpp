#include "timeline/PhMotionPresets.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhReplaced.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhPreviewValues.hpp>
#include <animation/PhTimeline.hpp>
#include <core/PhFrameRate.hpp>
#include <core/PhNode.hpp>
#include <math/PhAABB.hpp>
#include <math/PhRect.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace PhMotionPresets {

namespace {

using enum PhTweenEasing;

// Two key times this close are one key.
constexpr double kKeyEpsilon = 1e-6;
// Eased keys that take no longer than this from the first to the last are a
// motion of these, or as good as one: a move across the scene takes longer.
constexpr double kLongest = 1.5;
// What is too short to be seen.
constexpr double kInstant = 1e-3;

Part from(Of of, double amount, PhTweenEasing easing) {
  const double rest = of == Of::Opacity || of == Of::Scale ? 1.0 : 0.0;
  return {of, {{0.0, amount, easing}, {1.0, rest}}};
}

Part to(Of of, double amount, PhTweenEasing easing) {
  const double rest = of == Of::Opacity || of == Of::Scale ? 1.0 : 0.0;
  return {of, {{0.0, rest, easing}, {1.0, amount}}};
}

const std::vector<Preset> &presets() {
  using enum Of;
  static const std::vector<Preset> all = {
      {"fadeIn", "Fade", Kind::In, 0.5, {from(Opacity, 0.0, EaseOutQuad)}},
      {"popIn", "Pop", Kind::In, 0.5, {from(Scale, 0.0, EaseOutBack)}},
      {"zoomIn",
       "Zoom",
       Kind::In,
       0.5,
       {from(Scale, 1.5, EaseOutCubic), from(Opacity, 0.0, EaseOutQuad)}},
      {"spinIn",
       "Spin",
       Kind::In,
       0.6,
       {from(Scale, 0.0, EaseOutCubic), from(Spin, -180.0, EaseOutCubic)}},
      {"dropIn", "Drop", Kind::In, 0.9, {from(OutsideTop, 1.0, EaseOutBounce)}},
      {"slideInLeft",
       "Slide from Left",
       Kind::In,
       0.5,
       {from(Left, 1.0, EaseOutCubic), from(Opacity, 0.0, EaseOutQuad)}},
      {"slideInRight",
       "Slide from Right",
       Kind::In,
       0.5,
       {from(Right, 1.0, EaseOutCubic), from(Opacity, 0.0, EaseOutQuad)}},
      {"slideInTop",
       "Slide from Top",
       Kind::In,
       0.5,
       {from(Top, 1.0, EaseOutCubic), from(Opacity, 0.0, EaseOutQuad)}},
      {"slideInBottom",
       "Slide from Bottom",
       Kind::In,
       0.5,
       {from(Bottom, 1.0, EaseOutCubic), from(Opacity, 0.0, EaseOutQuad)}},
      {"flyInLeft",
       "Fly in from Left",
       Kind::In,
       0.6,
       {from(OutsideLeft, 1.0, EaseOutCubic)}},
      {"flyInRight",
       "Fly in from Right",
       Kind::In,
       0.6,
       {from(OutsideRight, 1.0, EaseOutCubic)}},
      {"flyInTop",
       "Fly in from Top",
       Kind::In,
       0.6,
       {from(OutsideTop, 1.0, EaseOutCubic)}},
      {"flyInBottom",
       "Fly in from Bottom",
       Kind::In,
       0.6,
       {from(OutsideBottom, 1.0, EaseOutCubic)}},

      {"fadeOut", "Fade", Kind::Out, 0.5, {to(Opacity, 0.0, EaseInQuad)}},
      {"popOut", "Pop", Kind::Out, 0.4, {to(Scale, 0.0, EaseInBack)}},
      {"zoomOut",
       "Zoom",
       Kind::Out,
       0.5,
       {to(Scale, 1.5, EaseInCubic), to(Opacity, 0.0, EaseInQuad)}},
      {"spinOut",
       "Spin",
       Kind::Out,
       0.6,
       {to(Scale, 0.0, EaseInCubic), to(Spin, 180.0, EaseInCubic)}},
      {"slideOutLeft",
       "Slide to Left",
       Kind::Out,
       0.5,
       {to(Left, 1.0, EaseInCubic), to(Opacity, 0.0, EaseInQuad)}},
      {"slideOutRight",
       "Slide to Right",
       Kind::Out,
       0.5,
       {to(Right, 1.0, EaseInCubic), to(Opacity, 0.0, EaseInQuad)}},
      {"slideOutTop",
       "Slide to Top",
       Kind::Out,
       0.5,
       {to(Top, 1.0, EaseInCubic), to(Opacity, 0.0, EaseInQuad)}},
      {"slideOutBottom",
       "Slide to Bottom",
       Kind::Out,
       0.5,
       {to(Bottom, 1.0, EaseInCubic), to(Opacity, 0.0, EaseInQuad)}},
      {"flyOutLeft",
       "Fly out to Left",
       Kind::Out,
       0.6,
       {to(OutsideLeft, 1.0, EaseInCubic)}},
      {"flyOutRight",
       "Fly out to Right",
       Kind::Out,
       0.6,
       {to(OutsideRight, 1.0, EaseInCubic)}},
      {"flyOutTop",
       "Fly out to Top",
       Kind::Out,
       0.6,
       {to(OutsideTop, 1.0, EaseInCubic)}},
      {"flyOutBottom",
       "Fly out to Bottom",
       Kind::Out,
       0.6,
       {to(OutsideBottom, 1.0, EaseInCubic)}},

      {"pulse",
       "Pulse",
       Kind::Emphasis,
       0.6,
       {{Scale,
         {{0.0, 1.0, EaseInOutSine}, {0.5, 1.15, EaseInOutSine}, {1.0, 1.0}}}}},
      {"hop",
       "Hop",
       Kind::Emphasis,
       0.8,
       {{Top,
         {{0.0, 0.0, EaseOutQuad}, {0.35, 0.4, EaseOutBounce}, {1.0, 0.0}}}}},
      {"shake",
       "Shake",
       Kind::Emphasis,
       0.6,
       {{Right,
         {{0.0, 0.0, EaseInOutSine},
          {0.12, -0.05, EaseInOutSine},
          {0.3, 0.05, EaseInOutSine},
          {0.48, -0.035, EaseInOutSine},
          {0.66, 0.025, EaseInOutSine},
          {0.84, -0.01, EaseInOutSine},
          {1.0, 0.0}}}}},
      {"swing",
       "Swing",
       Kind::Emphasis,
       0.9,
       {{Sway,
         {{0.0, 0.0, EaseInOutSine},
          {0.2, 12.0, EaseInOutSine},
          {0.45, -8.0, EaseInOutSine},
          {0.7, 4.0, EaseInOutSine},
          {1.0, 0.0}}}}},
      {"turn",
       "Full Turn",
       Kind::Emphasis,
       1.0,
       {{Spin, {{0.0, 0.0, EaseInOutCubic}, {1.0, 360.0}}}}},
      {"blink",
       "Blink",
       Kind::Emphasis,
       0.8,
       {{Opacity,
         {{0.0, 1.0, EaseInOutSine},
          {0.25, 0.0, EaseInOutSine},
          {0.5, 1.0, EaseInOutSine},
          {0.75, 0.0, EaseInOutSine},
          {1.0, 1.0}}}}},
  };
  return all;
}

// What a motion somebody made is known by: of its keys it is known only where
// the thing is by itself.
const std::vector<Preset> &ownPresets() {
  using enum Of;
  static const std::vector<Part> parts = {
      {Opacity, {}}, {Scale, {}}, {Spin, {}}, {Right, {}}};
  static const std::vector<Preset> all = {
      {"comesTo", "", Kind::In, 0.0, parts},
      {"startsFrom", "", Kind::Out, 0.0, parts}};
  return all;
}

bool isOwn(const Preset &preset) { return preset.parts[0].steps.empty(); }

// Whatever keys are said to be of.
const Preset *known(std::string_view id) {
  for (const auto *some : {&presets(), &ownPresets()})
    for (const Preset &preset : *some)
      if (preset.id == id)
        return &preset;
  return nullptr;
}

bool isOutside(Of of) {
  return of >= Of::OutsideLeft && of <= Of::OutsideBottom;
}

const std::optional<Subject::Value> &valueOf(const Subject &subject, Of of) {
  switch (of) {
  case Of::Opacity:
    return subject.opacity;
  case Of::Scale:
    return subject.scale;
  case Of::Spin:
  case Of::Sway:
    return subject.rotation;
  case Of::Progress:
    return subject.progress;
  default:
    return subject.position;
  }
}

double dot(const std::array<double, 3> &a, const std::array<double, 3> &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// How far `position` is to the right of where the subject is now, and how far
// up, in units of the picture.
std::pair<double, double> besideNow(const Subject &subject,
                                    const std::vector<double> &position) {
  std::array<double, 3> by{};
  for (size_t i = 0; i < std::min<size_t>(3, position.size()); ++i)
    by[i] = position[i] - subject.position->numbers[i];
  // The two need not be at a right angle, as in a parent that is turned and
  // stretched.
  const double rr = dot(subject.right, subject.right);
  const double uu = dot(subject.up, subject.up);
  const double ru = dot(subject.right, subject.up);
  const double whole = rr * uu - ru * ru;
  if (std::abs(whole) < 1e-12)
    return {0.0, 0.0};
  const double r = dot(by, subject.right), u = dot(by, subject.up);
  return {(r * uu - u * ru) / whole, (u * rr - r * ru) / whole};
}

// The numbers of a step of something that is `rest` otherwise.
std::vector<double> numbersAt(const Subject &subject, Of of, double amount,
                              std::vector<double> rest) {
  switch (of) {
  case Of::Opacity:
  case Of::Scale:
    for (double &number : rest)
      number *= amount;
    return rest;
  case Of::Spin:
    rest[subject.spin] += amount;
    return rest;
  case Of::Sway:
    rest[subject.sway] += amount;
    return rest;
  case Of::Progress:
    return {amount};
  default:
    break;
  }
  const bool isAcross = of == Of::Left || of == Of::Right ||
                        of == Of::OutsideLeft || of == Of::OutsideRight;
  const bool isBack = of == Of::Left || of == Of::Bottom ||
                      of == Of::OutsideLeft || of == Of::OutsideBottom;
  double far = isAcross ? subject.width : subject.height;
  if (isOutside(of)) {
    const auto side =
        static_cast<size_t>(of) - static_cast<size_t>(Of::OutsideLeft);
    const auto [across, upwards] = besideNow(subject, rest);
    const double beside = isAcross ? across : upwards;
    // As far as from where it is now, less what it is nearer to that side; and
    // a little more, for what is drawn over its edges.
    far =
        std::max(0.0, (*subject.outside)[side] + (isBack ? beside : -beside)) +
        0.1 * far;
  }
  const std::array<double, 3> &way = isAcross ? subject.right : subject.up;
  for (size_t i = 0; i < std::min<size_t>(3, rest.size()); ++i)
    rest[i] += way[i] * far * amount * (isBack ? -1.0 : 1.0);
  return rest;
}

// How a property is when no motion of these has it, seen from `time` of the
// clip, and until when the one lasts that is there; and which kind of one it is
// in the middle of.
struct Rest {
  std::vector<double> numbers;
  double until;
  std::optional<Kind> underWay = {};
  std::vector<double> leftFrom = {}; // by the one that goes out then
};

// Whether a value may be how a property is by itself: some key has it, or there
// are none but those of one motion.
bool isAmong(const PhAnimationTrack &property, const std::vector<double> &value,
             double from, double to) {
  bool isOnly = true;
  for (const PhKeyframe &key : property.channels()[0].keys()) {
    if (key.time > from - kKeyEpsilon && key.time < to + kKeyEpsilon)
      continue;
    isOnly = false;
    bool isIt = true;
    for (size_t c = 0; c < std::min(value.size(), property.channels().size());
         ++c)
      isIt = isIt &&
             std::abs(property.channels()[c].evaluate(key.time) - value[c]) <=
                 1e-4 * std::max(1.0, std::abs(value[c]));
    if (isIt)
      return true;
  }
  return isOnly;
}

// Whether the keys of one that is known say all there is to it: two of them,
// eased, and no longer apart than a motion of these takes.
bool isPlain(const PhAnimationTrack &property, const PhReplacedKeys &what,
             double longest) {
  return what.end - what.begin <= longest &&
         std::ranges::all_of(property.channels(), [&](const auto &channel) {
           size_t count = 0;
           bool isEased = true;
           for (const PhKeyframe &key : channel.keys())
             if (key.time > what.begin - kKeyEpsilon &&
                 key.time < what.end + kKeyEpsilon) {
               isEased =
                   isEased && (count > 0 || key.interp == PhKeyInterp::Eased);
               ++count;
             }
           return count == 2 && isEased;
         });
}

// The same by what is known of a motion whose keys do not say it.
std::optional<Rest> knownRestAt(const PhAnimationTrack &property, double time,
                                double longest, size_t count) {
  const std::vector<PhKeyframe> &keys = property.channels()[0].keys();
  for (const PhReplacedKeys &what : property.replaced()) {
    const Preset *preset = known(what.by);
    if (!preset || PhReplaced::isKept(what) || what.rest.size() != count ||
        !PhReplaced::isAsPut(property, what) ||
        isPlain(property, what, longest))
      continue;
    const bool comesIn = preset->kind == Kind::In;
    const auto isKeyed = [&](double from, double to) {
      return std::ranges::any_of(keys, [&](const PhKeyframe &key) {
        return key.time > from && key.time < to;
      });
    };
    Rest rest{what.rest, time};
    if (time < what.begin - kKeyEpsilon) {
      if (!isKeyed(-std::numeric_limits<double>::infinity(),
                   what.begin - kKeyEpsilon))
        return rest;
      continue;
    }
    if (time > what.end + kKeyEpsilon) {
      // What went out is where that left it until it is keyed again.
      if (!comesIn && !isKeyed(what.end + kKeyEpsilon, time + kKeyEpsilon))
        return rest;
      continue;
    }
    rest.until = std::max(time, what.end);
    if (time > what.begin + kKeyEpsilon && time < what.end - kKeyEpsilon) {
      bool isBack = true;
      for (size_t c = 0; c < count; ++c) {
        isBack = isBack && std::abs(property.channels()[c].evaluate(what.end) -
                                    what.rest[c]) <=
                               1e-6 * std::max(1.0, std::abs(what.rest[c]));
        if (!comesIn)
          rest.leftFrom.push_back(property.channels()[c].evaluate(what.begin));
      }
      rest.underWay = comesIn ? Kind::In : isBack ? Kind::Emphasis : Kind::Out;
    }
    return rest;
  }
  return std::nullopt;
}

Rest restAt(const PhAnimationTrack &property, double time, double longest,
            const std::vector<double> &now,
            const std::vector<double> &own = {}) {
  Rest rest{now, time};
  if (property.channels().empty() || property.channels()[0].empty())
    return rest;
  if (property.channels().size() == now.size())
    if (auto by = knownRestAt(property, time, longest, now.size()))
      return *by;
  const std::vector<PhKeyframe> &keys = property.channels()[0].keys();
  const auto leadsOn = [&](size_t i) {
    return keys[i].interp == PhKeyInterp::Eased ||
           keys[i].interp == PhKeyInterp::Handles;
  };
  // Before the first key it is as it is at that.
  size_t first = 0;
  while (first + 1 < keys.size() && keys[first + 1].time <= time + kKeyEpsilon)
    ++first;
  size_t last = first;
  while (first > 0 && leadsOn(first - 1))
    --first;
  while (last + 1 < keys.size() && leadsOn(last))
    ++last;
  if (first == last || keys[last].time - keys[first].time > longest)
    return rest;
  // One that goes out holds what it came to, and began as it was. So does one
  // that came in, with another after it: that slows down where it gets to.
  const double half = keys[last - 1].progress(0.5);
  const bool isGone =
      keys[last].interp == PhKeyInterp::Constant && half < 0.5 + kKeyEpsilon;
  if (time > keys[last].time + kKeyEpsilon && !isGone)
    return rest;
  // Going out is a single step, which may be what ended another motion. One in
  // several that is as fast at both ends came back to how it was.
  const bool isStep = last - first == 1;
  const bool wentOut = isGone && (isStep || half < 0.5 - kKeyEpsilon);
  const double at = keys[wentOut ? last - 1 : last].time;
  for (size_t c = 0; c < std::min(now.size(), property.channels().size()); ++c)
    rest.numbers[c] = property.channels()[c].evaluate(at);
  const std::vector<double> there = rest.numbers;
  // It went out from the middle of another, which got nowhere: that does not
  // slow down there.
  if (wentOut && !isStep && own.size() == now.size() &&
      keys[last - 2].interp == PhKeyInterp::Handles &&
      std::abs(keys[last - 2].ease.arrive.y() - 1.0f) > 1e-3f &&
      isAmong(property, own, keys[first].time, keys[last].time))
    rest.numbers = own;
  if (time >= keys[first].time - kKeyEpsilon)
    rest.until = std::max(time, keys[last].time);
  if (time > keys[first].time + kKeyEpsilon &&
      time < keys[last].time - kKeyEpsilon) {
    const bool changes =
        std::ranges::any_of(property.channels(), [&](const auto &channel) {
          return channel.evaluate(keys[first].time) !=
                 channel.evaluate(keys[last].time);
        });
    const bool goesOut = wentOut && time > keys[last - 1].time + kKeyEpsilon;
    if (goesOut)
      rest.leftFrom = there;
    rest.underWay = goesOut ? Kind::Out
                    : isStep && changes && half > 0.5 + kKeyEpsilon
                        ? Kind::In
                        : Kind::Emphasis;
  }
  return rest;
}

// Whether a number is on its way from one key to another right before a time.
bool movesUntil(const PhAnimationChannel &channel, double time) {
  const auto &keys = channel.keys();
  const auto next = std::ranges::find_if(keys, [&](const PhKeyframe &key) {
    return key.time > time - kKeyEpsilon;
  });
  if (next == keys.begin() || next == keys.end())
    return false;
  const PhKeyframe &before = *(next - 1);
  return before.interp == PhKeyInterp::Bezier ||
         (before.interp != PhKeyInterp::Constant &&
          before.value != next->value);
}

// The keys before a time, for a motion to begin there and all to be as it was
// until then. One that `comesIn` does so all at once, not on its way from what
// was before; any other goes on from there, at `inTangent`.
std::vector<PhKeyframe> keysBefore(const PhAnimationChannel &channel,
                                   double time, bool comesIn, bool moves,
                                   double instant, double &inTangent) {
  const double at = comesIn && moves ? time - instant : time;
  PhKeyCuts::Cut cut = PhKeyCuts::before(channel, at, [&](double when) {
    return PhKeyframe(when, channel.evaluate(when), PhKeyInterp::Handles);
  });
  if (cut.keys.empty())
    return {};
  if (!comesIn) {
    // What it leads into is as it is itself.
    if (channel.endTime() < at - kKeyEpsilon)
      cut.keys.back().interp = channel.keys().back().interp;
    inTangent = cut.inTangent;
  } else if (moves) {
    PhKeyframe held(at, channel.evaluate(at), PhKeyInterp::Constant);
    held.inTangent = cut.inTangent;
    cut.keys.push_back(held);
  } else {
    cut.keys.back().interp = PhKeyInterp::Constant;
  }
  return std::move(cut.keys);
}

// How much of it a part does at a time of it, 0..1.
double amountAt(const Part &part, double time) {
  const std::vector<Step> &steps = part.steps;
  size_t s = 0;
  while (s + 1 < steps.size() && steps[s + 1].at <= time)
    ++s;
  if (s + 1 == steps.size() || time <= steps[s].at)
    return steps[s].amount;
  const double way = (time - steps[s].at) / (steps[s + 1].at - steps[s].at);
  return std::lerp(steps[s].amount, steps[s + 1].amount,
                   PhTween::ease(way, steps[s].easing));
}

// The keys of a property with a part of a motion on top of what moves it
// already, which goes on below. None where nothing does at that time, or where
// what comes after would not go with it.
struct Upon {
  std::vector<std::vector<PhKeyframe>> channels;
  std::vector<double> times; // of the keys of the part
  double until;              // what moves it goes on, or is held
};
std::optional<Upon> upon(const PhAnimationTrack &property, const Part &part,
                         const Subject &subject, double begin, double length) {
  const auto &channels = property.channels();
  if (channels.empty() || channels[0].empty() || isOutside(part.of))
    return std::nullopt;
  const std::vector<PhKeyframe> &keys = channels[0].keys();
  const double end = begin + length;
  // What is under way, until it is held.
  size_t last = 0;
  while (last + 1 < keys.size() && keys[last + 1].time <= begin + kKeyEpsilon)
    ++last;
  if (keys[last].time > begin + kKeyEpsilon)
    return std::nullopt;
  const size_t first = last;
  while (last + 1 < keys.size() && keys[last].time < end - kKeyEpsilon &&
         keys[last].interp != PhKeyInterp::Constant)
    ++last;
  if (last == first)
    return std::nullopt;
  const double until = keys[last].time;
  const auto below = [&](size_t c, double time) {
    return channels[c].evaluate(std::min(time, until));
  };
  const auto changes = [&](double from, double to) {
    for (size_t c = 0; c < channels.size(); ++c)
      for (int i = 1; i <= 32; ++i)
        if (const double was = below(c, from);
            std::abs(below(c, std::lerp(from, to, i / 32.0)) - was) >
            1e-6 * std::max(1.0, std::abs(was)))
          return true;
    return false;
  };
  if (!changes(begin, std::min(end, until)))
    return std::nullopt;
  const bool goesOn = until > end + kKeyEpsilon;
  if (goesOn && part.steps.back().amount != part.steps.front().amount)
    return std::nullopt;

  const bool isFactor = part.of == Of::Opacity || part.of == Of::Scale;
  std::vector<PhKeyCuts::Curve> curves;
  for (size_t c = 0; c < channels.size(); ++c)
    curves.emplace_back([&, c](double time) {
      const double amount =
          amountAt(part, std::clamp((time - begin) / length, 0.0, 1.0));
      if (isFactor)
        return below(c, time) * amount;
      return below(c, time) +
             numbersAt(subject, part.of, amount,
                       std::vector<double>(channels.size()))[c];
    });

  // Where either has a key, or bends.
  std::vector<double> times;
  const auto add = [&](double from, double to, PhTweenEasing easing) {
    times.push_back(from);
    for (const double bend : PhKeyCuts::bendsOf(easing))
      times.push_back(std::lerp(from, to, bend));
  };
  for (size_t s = 0; s < part.steps.size(); ++s)
    add(begin + part.steps[s].at * length,
        begin + part.steps[std::min(s + 1, part.steps.size() - 1)].at * length,
        part.steps[s].easing);
  for (size_t i = first; i < last; ++i)
    add(keys[i].time, keys[i + 1].time,
        keys[i].interp == PhKeyInterp::Eased ? keys[i].ease.easing
                                             : PhTweenEasing::Linear);
  times.push_back(until);
  std::ranges::sort(times);
  std::vector<double> during;
  for (const double time : times)
    if (time > begin - kKeyEpsilon && time < end + kKeyEpsilon &&
        (during.empty() || time > during.back() + kKeyEpsilon))
      during.push_back(time);
  // By what it does itself, however far the other goes: a two hundredth.
  double most = 0.0;
  for (int i = 0; i <= 64; ++i)
    for (size_t c = 0; c < channels.size(); ++c) {
      const double time = std::lerp(begin, end, i / 64.0);
      most = std::max(most, std::abs(curves[c](time) - below(c, time)));
    }
  const double tolerance = std::max(most / 200.0, 1e-9);

  Upon made{PhKeyCuts::along(curves, during, tolerance), {}, until};
  for (const PhKeyframe &key : made.channels[0])
    made.times.push_back(key.time);
  made.times.push_back(end);
  // Then what is left of it, and all after that as it was.
  std::vector<std::vector<PhKeyframe>> rest(channels.size());
  const bool isLeft = goesOn && changes(end, until);
  if (isLeft) {
    std::vector<double> after{end};
    for (const double time : times)
      if (time > end + kKeyEpsilon)
        after.push_back(time);
    rest = PhKeyCuts::along(curves, after, tolerance);
  }
  // A key that goes by its neighbours has another one before it now.
  std::vector<std::vector<PhKeyframe>> next(channels.size());
  if (isLeft && keys[last].interp == PhKeyInterp::Auto &&
      last + 1 < keys.size()) {
    const double both[] = {until, keys[last + 1].time};
    std::vector<PhKeyCuts::Curve> own;
    for (const PhAnimationChannel &channel : channels)
      own.emplace_back(
          [&channel](double time) { return channel.evaluate(time); });
    next = PhKeyCuts::along(own, both, tolerance);
  }
  for (size_t c = 0; c < channels.size(); ++c) {
    std::vector<PhKeyframe> &all = made.channels[c];
    if (isLeft) {
      all.insert(all.end(), rest[c].begin(), rest[c].end());
    } else {
      // On to the next as it went on to that, if there is one.
      const size_t from = goesOn ? last - 1 : last;
      all.emplace_back(end, curves[c](end), channels[c].keys()[from].interp);
      if (all.back().interp != PhKeyInterp::Constant)
        all.back().interp = PhKeyInterp::Auto;
    }
    for (const PhKeyframe &key : next[c])
      all.push_back(key);
  }
  return made;
}

// Half a frame of a timeline, by the time of one of its clips: a playhead that
// near is there.
double nearOf(const PhTimeline &timeline, const PhTimelineClip &clip) {
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  return 0.5 * scale / phFrameRateToFps(timeline.frameRate(), 60.0f);
}

// Takes off what was put there at `begin`, for another in its place. `now`, how
// the property is there, is then how it is without that.
void makeWay(PhAnimationTrack &property, double begin, double near,
             const std::vector<double> &own, std::vector<double> &now) {
  for (size_t i = property.replaced().size(); i-- > 0;) {
    const PhReplacedKeys &what = property.replaced()[i];
    if (std::abs(what.begin - begin) > near || !PhReplaced::isKept(what) ||
        !PhReplaced::isAsPut(property, what))
      continue;
    const size_t count = std::min(now.size(), property.channels().size());
    for (size_t c = 0; c < count; ++c)
      now[c] = property.channels()[c].evaluate(what.begin);
    PhReplaced::takeOff(property, i);
    if (!property.empty())
      for (size_t c = 0; c < count; ++c)
        now[c] = property.channels()[c].evaluate(begin);
    else if (own.size() == now.size())
      now = own;
    i = property.replaced().size();
  }
}

// What a key of `path` takes, when that is of this type and may be changed.
std::optional<Subject::Value> valueAt(PhNode &node, const char *path,
                                      const char *typeName) {
  if (node.isPropertyLocked(path))
    return std::nullopt;
  const auto keyable = PhKeyables::keyableAt(node, path);
  if (!keyable || keyable->first != typeName)
    return std::nullopt;
  const auto *adapter = PhAnimationAdapterRegistry::find(typeName);
  if (!adapter)
    adapter = PhAnimationAdapterRegistry::scalarFallback();
  Subject::Value value{path, typeName, adapter->numbersOf(keyable->second)};
  if (PhPreviewValues::holds(node, path))
    value.own = adapter->numbersOf(PhPreviewValues::own(node, path));
  return value;
}

// A side of something with nothing to be seen of it.
bool isNothing(double side) { return !(side > 1e-4) || !std::isfinite(side); }

void include(std::optional<PhRectf> &bounds, const PhRectf &more) {
  bounds = bounds ? bounds->merged(more) : more;
}

void addBounds(const PhLayer &layer, std::optional<PhRectf> &bounds) {
  include(bounds, layer.shownBounds());
  for (const PhLayer *child : layer.children())
    if (child->isActive())
      addBounds(*child, bounds);
}

void addBounds(const PhNode2d &node, std::optional<PhRectf> &bounds) {
  if (const auto own = PhScene2d::worldBounds(node))
    include(bounds, *own);
  for (const PhNode2d *child : node.children())
    if (child->isActive())
      addBounds(*child, bounds);
}

void addBounds(const PhNode3d &node, PhAABB &bounds) {
  for (const PhComponent3d *component : node.allComponents())
    if (component && component->isEnabled())
      if (const PhAABB own = component->worldBounds(); own.isValid()) {
        bounds.expand(own.min);
        bounds.expand(own.max);
      }
  for (const PhNode3d *child : node.children())
    if (child->isActive())
      addBounds(*child, bounds);
}

// A direction of the world in the frame of a parent placed by `world`.
std::array<double, 3> toParent(const PhMatrix4f &world, double x, double y) {
  const double a = world(0, 0), b = world(0, 1);
  const double c = world(1, 0), d = world(1, 1);
  const double whole = a * d - b * c;
  if (std::abs(whole) < 1e-9)
    return {x, y, 0.0};
  return {(d * x - b * y) / whole, (a * y - c * x) / whole, 0.0};
}

void measure(Subject &subject, const PhLayer &layer) {
  if (const PhLayer *parent = layer.parent()) {
    const PhMatrix4f world = parent->worldMatrix();
    subject.right = toParent(world, 1.0, 0.0);
    subject.up = toParent(world, 0.0, 1.0);
  }
  std::optional<PhRectf> bounds;
  addBounds(layer, bounds);
  // One that is popping in is of no size as yet.
  const bool isFlat = isNothing(bounds->width()) || isNothing(bounds->height());
  subject.width = isFlat ? layer.size().x() : bounds->width();
  subject.height = isFlat ? layer.size().y() : bounds->height();

  for (const PhLayer *above = layer.parent(); above; above = above->parent())
    if (above->getComponent<PhCanvasLayerComponent>()) {
      const PhRectf canvas = above->worldBounds();
      const PhVector2f half(static_cast<float>(subject.width) / 2.0f,
                            static_cast<float>(subject.height) / 2.0f);
      const PhRectf own =
          isFlat ? PhRectf(bounds->center() - half, half * 2.0f) : *bounds;
      subject.outside = {
          own.max().x() - canvas.min().x(), canvas.max().x() - own.min().x(),
          canvas.max().y() - own.min().y(), own.max().y() - canvas.min().y()};
      break;
    }
}

void measure(Subject &subject, const PhNode2d &node) {
  if (const PhNode2d *parent = node.parent()) {
    const PhMatrix4f world = parent->worldMatrix();
    subject.right = toParent(world, 1.0, 0.0);
    subject.up = toParent(world, 0.0, 1.0);
  }
  std::optional<PhRectf> bounds;
  addBounds(node, bounds);
  if (bounds && !isNothing(bounds->width()) && !isNothing(bounds->height())) {
    subject.width = bounds->width();
    subject.height = bounds->height();
  }
}

void measure(Subject &subject, const PhNode3d &node) {
  const PhVector3f right =
      node.worldDirectionToParent(PhVector3f(1.0f, 0.0f, 0.0f));
  const PhVector3f up =
      node.worldDirectionToParent(PhVector3f(0.0f, 1.0f, 0.0f));
  subject.right = {right.x(), right.y(), right.z()};
  subject.up = {up.x(), up.y(), up.z()};
  // Round about Y, as on a turntable, and over about Z.
  subject.spin = 1;
  subject.sway = 2;
  PhAABB bounds;
  addBounds(node, bounds);
  if (!bounds.isValid())
    return;
  const PhVector3f size = bounds.max - bounds.min;
  if (!isNothing(size.x()) && !isNothing(size.y())) {
    subject.width = size.x();
    subject.height = size.y();
  }
}

// What a part does to a number when it does one whole of it: of those that are
// times as much, that. `rest` is how the number is otherwise.
std::vector<double> wayOf(Of of, const Subject &subject,
                          const std::vector<double> &rest) {
  if (of == Of::Opacity || of == Of::Scale)
    return std::vector<double>(rest.size(), 1.0);
  if (!isOutside(of))
    return numbersAt(subject, of, 1.0, std::vector<double>(rest.size()));
  std::vector<double> way = numbersAt(subject, of, 1.0, rest);
  for (size_t i = 0; i < way.size(); ++i)
    way[i] -= rest[i];
  return way;
}

// Where a part goes, by the time of its clip.
struct Where {
  double begin;
  double length;
  double scale; // of the clip's time
  double near;
  // It was somewhere else: it is upon whatever is here, and takes the place of
  // nothing.
  bool isMoved = false;
};
// One that is off a property, with how that is by itself there; and its keys,
// where those say more than its preset.
struct Off {
  PhReplacedKeys what;
  std::vector<double> start;
  std::vector<PhAnimationChannel> keys = {};
};

// The keys of one that comes in or goes out as they are for something that is
// `rest` by itself, and for which one whole of it goes `way`.
class Copied {
public:
  Copied(const Off &off, Of of, const std::vector<double> &rest,
         std::vector<double> way)
      : _off(off), _isFactor(of == Of::Opacity || of == Of::Scale), _rest(rest),
        _way(std::move(way)) {}

  // Key number `i` of a channel, from `begin` on for `length`.
  PhKeyframe key(size_t channel, size_t i, double begin, double length) const {
    PhKeyframe key = _off.keys[channel].keys()[i];
    const double was = key.time, span = _off.what.end - _off.what.begin;
    std::vector<double> values, in, out;
    for (const PhAnimationChannel &each : _off.keys) {
      values.push_back(each.evaluate(was));
      const auto at = std::ranges::find_if(each.keys(), [&](const auto &other) {
        return std::abs(other.time - was) < kKeyEpsilon;
      });
      in.push_back(at == each.keys().end() ? 0.0 : at->inTangent);
      out.push_back(at == each.keys().end() ? 0.0 : at->outTangent);
    }
    for (size_t c = 0; c < values.size(); ++c)
      values[c] -= _off.start[c];
    key.time = begin + (was - _off.what.begin) / span * length;
    key.value = _rest[channel] + beside(channel, values);
    key.inTangent = beside(channel, in) * span / length;
    key.outTangent = beside(channel, out) * span / length;
    return key;
  }

private:
  // What is so far beside how the other is by itself.
  double beside(size_t channel, const std::vector<double> &by) const {
    if (_isFactor) {
      const double was = _off.start[channel];
      return by[channel] * (std::abs(was) > 1e-9 ? _rest[channel] / was : 1.0);
    }
    // Along the way by as much of it.
    const std::vector<double> &way = _off.what.way;
    double along = 0.0, whole = 0.0;
    for (size_t c = 0; c < by.size(); ++c) {
      along += by[c] * way[c];
      whole += way[c] * way[c];
    }
    const double part = whole > 1e-12 ? along / whole : 0.0;
    return by[channel] + part * (_way[channel] - way[channel]);
  }

  const Off &_off;
  bool _isFactor;
  const std::vector<double> &_rest;
  std::vector<double> _way;
};

// Those that are done where another begins lead on to that by their last key,
// which is nothing of what they do.
void leadOn(PhAnimationTrack &property, const PhAnimationTrack &was,
            double begin) {
  std::vector<PhReplacedKeys> all = property.replaced();
  for (PhReplacedKeys &what : all) {
    if (PhReplaced::isKept(what) || what.end > begin + kKeyEpsilon ||
        !PhReplaced::isAsPut(was, what))
      continue;
    const bool isSame = std::ranges::equal(
        was.channels(), property.channels(), [&](const auto &a, const auto &b) {
          return a.evaluate(what.end) == b.evaluate(what.end);
        });
    if (isSame)
      PhReplaced::renew(property, what);
  }
  property.setReplaced(std::move(all));
}

// Puts a part of a motion on its property, and answers the times of its keys;
// nothing where one that is moved cannot be, and the property is as it may be.
// The keys are those of `copied`, if there are any, for what this is put on.
std::optional<std::vector<double>>
putPart(PhAnimationTrack &property, const Preset &preset, const Part &part,
        const Subject &subject, const Subject::Value &value, const Where &where,
        const Off *copied = nullptr) {
  const double begin = where.begin, length = where.length;
  const size_t channels = value.numbers.size();
  property.ensureChannels(channels);
  // A progress goes on for as long as it takes, and nowhere else.
  const double longest = part.of == Of::Progress
                             ? std::numeric_limits<double>::max()
                             : kLongest * where.scale;
  std::vector<double> seen = value.numbers;
  if (part.of != Of::Progress && !where.isMoved)
    makeWay(property, begin, where.near, value.own, seen);
  const PhAnimationTrack was = property;
  const std::vector<PhAnimationChannel> &before = was.channels();
  const Rest rest = restAt(property, begin, longest, seen, value.own);
  // Up to `end`; `isInstead` of what was there, not beside it.
  const auto keep = [&](double end, bool isInstead) {
    if (part.of != Of::Progress) {
      std::vector<double> way = wayOf(part.of, subject, rest.numbers);
      leadOn(property, was, begin);
      if (preset.kind != Kind::Emphasis)
        PhReplaced::note(property, preset.id, begin, end, std::move(way),
                         rest.numbers);
      else
        PhReplaced::keep(property, before, preset.id, begin, end,
                         isInstead ? std::vector<double>() : std::move(way));
    }
    PhReplaced::forget(property);
  };
  const auto isKeyed = [&](double from, double to) {
    return std::ranges::any_of(before, [&](const auto &channel) {
      return std::ranges::any_of(channel.keys(), [&](const PhKeyframe &key) {
        return key.time > from - kKeyEpsilon && key.time < to + kKeyEpsilon;
      });
    });
  };
  // In the middle of a motion that is not on its way out it is upon that.
  const bool takesPlace = !rest.underWay && rest.until > begin + kKeyEpsilon;
  if (preset.kind == Kind::Emphasis && part.of != Of::Progress &&
      (where.isMoved || (!takesPlace && rest.underWay != Kind::Out)))
    if (const auto both = upon(property, part, subject, begin, length)) {
      const bool isInstead =
          both->until < begin + length - kKeyEpsilon &&
          isKeyed(both->until + 2.0 * kKeyEpsilon, begin + length);
      if (isInstead && where.isMoved)
        return std::nullopt;
      for (size_t c = 0; c < channels; ++c) {
        PhAnimationChannel &channel = property.channel(c);
        double inTangent = 0.0;
        std::vector<PhKeyframe> keys =
            keysBefore(channel, begin, false, true, 0.0, inTangent);
        const std::vector<PhKeyframe> &made = both->channels[c];
        keys.insert(keys.end(), made.begin(), made.end());
        for (PhKeyframe &key : keys)
          if (std::abs(key.time - begin) < kKeyEpsilon)
            key.inTangent = inTangent;
        for (const PhKeyframe &key : channel.keys())
          if (key.time > made.back().time + kKeyEpsilon)
            keys.push_back(key);
        channel.setKeys(std::move(keys));
      }
      keep(begin + length, isInstead);
      return both->times;
    }
  const double end = std::max(begin + length, rest.until);
  const bool changes = std::ranges::any_of(before, [&](const auto &channel) {
    const double was = channel.evaluate(begin);
    for (int i = 1; i <= 32; ++i)
      if (std::abs(channel.evaluate(std::lerp(begin, end, i / 32.0)) - was) >
          1e-6 * std::max(1.0, std::abs(was)))
        return true;
    return false;
  });
  const bool isInstead =
      takesPlace || changes || isKeyed(begin + 2.0 * kKeyEpsilon, end);
  if (isInstead && where.isMoved)
    return std::nullopt;
  std::vector<double> times;
  // Until the next one it stays as it is, if it was held until that.
  bool isHeld = false;
  if (!property.channels()[0].empty()) {
    const auto &keys = property.channels()[0].keys();
    const auto after = std::ranges::find_if(
        keys, [&](const auto &key) { return key.time > end + kKeyEpsilon; });
    isHeld = after != keys.begin() && after != keys.end() &&
             (after - 1)->interp == PhKeyInterp::Constant;
  }
  const bool comesIn = preset.kind == Kind::In;
  // One of its kind it is instead of, and any other it comes after.
  const bool replaces =
      part.of == Of::Progress ||
      (rest.underWay == preset.kind && preset.kind != Kind::Emphasis);
  const bool goesOn = rest.underWay && !replaces && !comesIn;
  const bool moves =
      std::ranges::any_of(property.channels(), [&](const auto &channel) {
        return movesUntil(channel, begin);
      });
  std::vector<double> now(channels), inTangents(channels);
  for (size_t c = 0; c < channels; ++c) {
    PhAnimationChannel &channel = property.channel(c);
    now[c] = channel.evaluate(begin);
    std::vector<PhKeyframe> keys = channel.keys();
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.time > begin - kKeyEpsilon && key.time < end + kKeyEpsilon;
    });
    if (!replaces) {
      std::erase_if(keys,
                    [&](const PhKeyframe &key) { return key.time < begin; });
      const auto before = keysBefore(channel, begin, comesIn, moves,
                                     kInstant * where.scale, inTangents[c]);
      keys.insert(keys.begin(), before.begin(), before.end());
    } else if (comesIn) {
      for (size_t i = keys.size(); i-- > 0;)
        if (keys[i].time < begin) {
          keys[i].interp = PhKeyInterp::Constant;
          break;
        }
    }
    channel.setKeys(std::move(keys));
  }
  // Where it begins, if not as its first step has it.
  const std::vector<double> begins = goesOn ? now
                                     : replaces && part.of != Of::Progress
                                         ? rest.leftFrom
                                         : std::vector<double>();
  // What is gone stays so until something has it back.
  const PhKeyInterp leadsOn = preset.kind == Kind::Out || isHeld
                                  ? PhKeyInterp::Constant
                                  : PhKeyInterp::Auto;
  if (copied && !copied->keys.empty()) {
    const Copied own(*copied, part.of, rest.numbers,
                     wayOf(part.of, subject, rest.numbers));
    for (size_t c = 0; c < channels; ++c) {
      const size_t count = copied->keys[c].keyCount();
      for (size_t i = 0; i < count; ++i) {
        PhKeyframe key = own.key(c, i, begin, length);
        if (i == 0) {
          key.inTangent = inTangents[c];
          if (!begins.empty())
            key.value = begins[c];
          else if (preset.kind == Kind::Out)
            key.value = rest.numbers[c];
        }
        if (i + 1 == count && (isHeld || !isOwn(preset)))
          key.interp = leadsOn;
        property.channel(c).insertKey(key);
        times.push_back(key.time);
      }
    }
    keep(begin + length, isInstead);
    return times;
  }
  for (size_t s = 0; s < part.steps.size(); ++s) {
    const Step &step = part.steps[s];
    const bool isLast = s + 1 == part.steps.size();
    const std::vector<double> numbers =
        s > 0 || begins.empty()
            ? numbersAt(subject, part.of, step.amount, rest.numbers)
            : begins;
    const double at = begin + step.at * length;
    for (size_t c = 0; c < channels; ++c) {
      PhKeyframe key(at, numbers[c], isLast ? leadsOn : PhKeyInterp::Eased);
      if (!isLast)
        key.ease.easing = step.easing;
      if (s == 0)
        key.inTangent = inTangents[c];
      property.channel(c).insertKey(key);
    }
    times.push_back(at);
  }
  keep(begin + length, isInstead);
  return times;
}

// Whether a part is of the property at `path`.
bool isOf(Of of, const std::string &path) {
  switch (of) {
  case Of::Opacity:
    return path == "opacity";
  case Of::Scale:
    return path == "scale";
  case Of::Spin:
  case Of::Sway:
    return path == "rotation" || path == "eulerAngles";
  case Of::Progress:
    return false;
  default:
    return path == "position";
  }
}

// The side that has no need of a picture to be out of.
Of besideOf(Of of) {
  if (!isOutside(of))
    return of;
  return static_cast<Of>(static_cast<int>(of) -
                         static_cast<int>(Of::OutsideLeft) +
                         static_cast<int>(Of::Left));
}

// What a part was put on, as far as it is needed to put it there again.
Subject subjectFor(Of of, Subject::Value value,
                   const std::vector<double> &way) {
  Subject subject;
  switch (of) {
  case Of::Opacity:
    subject.opacity = std::move(value);
    return subject;
  case Of::Scale:
    subject.scale = std::move(value);
    return subject;
  case Of::Spin:
  case Of::Sway:
    subject.spin = subject.sway =
        static_cast<size_t>(std::ranges::max_element(way) - way.begin());
    subject.rotation = std::move(value);
    return subject;
  default:
    break;
  }
  const double sign = of == Of::Left || of == Of::Bottom ? -1.0 : 1.0;
  for (size_t i = 0; i < std::min<size_t>(3, way.size()); ++i)
    subject.right[i] = subject.up[i] = way[i] * sign;
  subject.position = std::move(value);
  return subject;
}
} // namespace

std::span<const Preset> all() { return presets(); }

const Preset *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      presets(), [&](const Preset &preset) { return preset.id == id; });
  return it == presets().end() ? nullptr : &*it;
}

Subject subjectOf(PhObject &object) {
  Subject subject;
  auto *layer = dynamic_cast<PhLayer *>(&object);
  auto *node2d = dynamic_cast<PhNode2d *>(&object);
  auto *node3d = dynamic_cast<PhNode3d *>(&object);
  if (!layer && !node2d && !node3d)
    return subject;
  auto &node =
      static_cast<PhNode &>(layer ? static_cast<PhNode &>(*layer)
                                  : (node2d ? static_cast<PhNode &>(*node2d)
                                            : static_cast<PhNode &>(*node3d)));
  const char *vector = node3d ? "Vector3f" : "Vector2f";
  subject.opacity = valueAt(node, "opacity", "float");
  subject.position = valueAt(node, "position", vector);
  subject.scale = valueAt(node, "scale", vector);
  subject.rotation = node3d ? valueAt(node, "eulerAngles", "Vector3f")
                            : valueAt(node, "rotation", "float");
  if (layer)
    measure(subject, *layer);
  else if (node2d)
    measure(subject, *node2d);
  else
    measure(subject, *node3d);
  return subject;
}

bool takes(const Subject &subject, const Preset &preset) {
  return std::ranges::all_of(preset.parts, [&](const Part &part) {
    return valueOf(subject, part.of) &&
           (!isOutside(part.of) || subject.outside);
  });
}

std::string pathOf(const Subject &subject, const Preset &preset) {
  const auto &value = valueOf(subject, preset.parts.front().of);
  return value ? value->path : std::string();
}

PhKeyEdits::Keys put(PhTimeline &timeline, int track, double time,
                     const Preset &preset, const Subject &subject) {
  PhKeyEdits::Keys placed;
  auto tracks = timeline.tracks();
  if (track < 0 || track >= static_cast<int>(tracks.size()) ||
      tracks[static_cast<size_t>(track)].kind !=
          PhTimelineTrackKind::Animation ||
      !takes(subject, preset))
    return placed;
  time = std::max(time, 0.0);
  PhTimelineTrack &target = tracks[static_cast<size_t>(track)];
  // A model's clip turns a node by its "rotation". With angles beside that the
  // two would take turns.
  if (std::ranges::any_of(preset.parts, [&](const Part &part) {
        const std::string &path = valueOf(subject, part.of)->path;
        return path == "eulerAngles" && target.keys("rotation");
      }))
    return placed;
  // They stay in one clip, that of the first.
  PhTimelineClip &clip = target.clipToKeyAt(time);
  const int index = static_cast<int>(&clip - target.clips.data());
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  const double begin = std::max(0.0, clip.localTime(time));
  const double length = preset.seconds * scale;
  clip.reachTo(begin + length);

  for (const Part &part : preset.parts) {
    const Subject::Value &value = *valueOf(subject, part.of);
    PhAnimationTrack &property =
        clip.animation.track(value.path, value.typeName);
    if (property.typeName() != value.typeName)
      continue;
    const auto times = putPart(property, preset, part, subject, value,
                               {begin, length, scale, nearOf(timeline, clip)});
    for (const double at : *times)
      placed.push_back({track, index, value.path, at});
  }
  if (!placed.empty())
    timeline.setTracks(std::move(tracks));
  return placed;
}

namespace {

// Its keys, by channel.
std::vector<PhAnimationChannel> within(const PhAnimationTrack &property,
                                       const PhReplacedKeys &what) {
  std::vector<PhAnimationChannel> all = property.channels();
  for (PhAnimationChannel &channel : all) {
    std::vector<PhKeyframe> keys = channel.keys();
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.time < what.begin - kKeyEpsilon ||
             key.time > what.end + kKeyEpsilon;
    });
    channel.setKeys(std::move(keys));
  }
  return all;
}

// The numbers of the last keys, or of the first.
std::vector<double> endsOf(const std::vector<PhAnimationChannel> &channels,
                           bool isLast) {
  std::vector<double> all;
  for (const PhAnimationChannel &channel : channels)
    all.push_back(channel.empty() ? 0.0
                  : isLast        ? channel.keys().back().value
                                  : channel.keys().front().value);
  return all;
}

// Takes off those whose keys are at `times`, from the last to the first.
// Nothing where there are others among the keys, or where one was put instead
// of some: those are not to come back. With `isAny` also those that come in and
// go out, whose keys stay there.
std::optional<std::vector<Off>> offAt(PhAnimationTrack &property,
                                      std::span<const double> times,
                                      bool isAny = false) {
  const std::vector<PhAnimationChannel> channels = property.channels();
  const auto isAt = [](const PhReplacedKeys &what, double time) {
    return time > what.begin - kKeyEpsilon && time < what.end + kKeyEpsilon;
  };
  const auto isWhole = [&](const PhReplacedKeys &what) {
    size_t count = 0;
    for (const PhAnimationChannel &channel : channels)
      for (const PhKeyframe &key : channel.keys())
        if (isAt(what, key.time)) {
          if (std::ranges::none_of(times, [&](double each) {
                return std::abs(each - key.time) < kKeyEpsilon;
              }))
            return false;
          ++count;
        }
    return count > 0;
  };
  std::vector<Off> off;
  for (size_t i = property.replaced().size(); i-- > 0;) {
    const PhReplacedKeys what = property.replaced()[i];
    const Preset *preset = known(what.by);
    if (!((isAny && preset) || PhReplaced::isKept(what)) || !isWhole(what) ||
        !PhReplaced::isAsPut(property, what))
      continue;
    if (what.way.empty())
      return std::nullopt;
    const bool comesIn = preset && preset->kind == Kind::In;
    Off &each = off.emplace_back(what);
    if (PhReplaced::isKept(what)) {
      for (const PhAnimationChannel &channel : property.channels())
        each.start.push_back(channel.evaluate(what.begin));
    } else {
      each.keys = within(property, what);
      each.start = what.rest;
      if (each.start.size() != each.keys.size())
        each.start = endsOf(each.keys, comesIn);
    }
    PhReplaced::takeOff(property, i);
    i = property.replaced().size();
  }
  if (off.empty() || !std::ranges::all_of(times, [&](double time) {
        return std::ranges::any_of(
            off, [&](const Off &each) { return isAt(each.what, time); });
      }))
    return std::nullopt;
  return off;
}

// Puts one on a property again, by its own way, but from or to outside of the
// picture `onto` is in by the way of that. `rest` is how the property is where
// nothing keys it. False where it cannot be, and the property is as it was.
bool putAgain(PhAnimationTrack &property, const Off &off,
              const std::vector<double> &rest, const Where &where,
              const Subject *onto = nullptr) {
  const Preset *preset = known(off.what.by);
  if (!preset || !(where.length > kInstant))
    return false;
  const auto part = std::ranges::find_if(preset->parts, [&](const Part &each) {
    return isOf(each.of, property.path());
  });
  if (part == preset->parts.end() || off.what.way.size() != rest.size())
    return false;
  if (!off.keys.empty() &&
      (off.keys.size() != rest.size() ||
       std::ranges::any_of(off.keys, [](const PhAnimationChannel &channel) {
         return channel.keyCount() < 2;
       })))
    return false;
  Subject::Value value{property.path(), property.typeName(), rest, rest};
  if (!property.empty()) {
    if (property.channels().size() != rest.size())
      return false;
    for (size_t c = 0; c < rest.size(); ++c)
      value.numbers[c] = property.channels()[c].evaluate(where.begin);
  }
  PhAnimationTrack made = property;
  Part own = *part;
  const bool isOnto = isOutside(own.of) && onto && takes(*onto, *preset);
  if (!isOnto)
    own.of = besideOf(own.of);
  const Subject subject =
      isOnto ? *onto : subjectFor(own.of, value, off.what.way);
  if (!putPart(made, *preset, own, subject, value, where, &off))
    return false;
  property = std::move(made);
  return true;
}

// The times of the keys of all of them, which are put where `where` says.
std::vector<double> timesOf(const PhAnimationTrack &property,
                            const std::vector<Off> &off,
                            const std::function<double(double)> &where) {
  std::vector<double> times;
  for (const PhAnimationChannel &channel : property.channels())
    for (const PhKeyframe &key : channel.keys())
      if (std::ranges::any_of(off, [&](const Off &each) {
            return key.time > where(each.what.begin) - kKeyEpsilon &&
                   key.time < where(each.what.end) + kKeyEpsilon;
          }))
        times.push_back(key.time);
  std::ranges::sort(times);
  times.erase(std::unique(times.begin(), times.end(),
                          [](double a, double b) {
                            return std::abs(a - b) < kKeyEpsilon;
                          }),
              times.end());
  return times;
}

// One that comes in or goes out, of which keys were changed, as it is now.
// Nothing where that is no such one any more: one of its ends is gone, they
// are the other way round, or keys that are nothing of it are among its own.
std::optional<PhReplacedKeys> changed(const PhAnimationTrack &property,
                                      const PhAnimationTrack &was,
                                      const PhReplacedKeys &what,
                                      const KeyTime &where) {
  const Preset *preset = known(what.by);
  if (!preset || property.channels().size() != was.channels().size())
    return std::nullopt;
  const auto isOfIt = [&](double time) {
    return time > what.begin - kKeyEpsilon && time < what.end + kKeyEpsilon;
  };
  PhReplacedKeys now = what;
  now.begin = std::numeric_limits<double>::infinity();
  now.end = -now.begin;
  for (size_t c = 0; c < was.channels().size(); ++c) {
    std::vector<double> own;
    for (const PhKeyframe &key : was.channels()[c].keys())
      if (isOfIt(key.time))
        own.push_back(key.time);
    if (own.size() < 2)
      return std::nullopt;
    const auto first = where(c, own.front()), last = where(c, own.back());
    if (!first || !last || !(*last - *first > kInstant))
      return std::nullopt;
    for (const double time : own)
      if (const auto at = where(c, time);
          at && (*at < *first - kKeyEpsilon || *at > *last + kKeyEpsilon))
        return std::nullopt;
    now.begin = std::min(now.begin, *first);
    now.end = std::max(now.end, *last);
  }
  for (size_t c = 0; c < was.channels().size(); ++c)
    for (const PhKeyframe &key : was.channels()[c].keys())
      if (const auto at = isOfIt(key.time) ? std::nullopt : where(c, key.time);
          at && *at > now.begin - kKeyEpsilon && *at < now.end + kKeyEpsilon)
        return std::nullopt;

  // What is by itself elsewhere now is as far from the outside as that makes
  // it.
  const bool comesIn = preset->kind == Kind::In;
  const std::vector<double> before = endsOf(within(was, what), comesIn);
  const std::vector<double> after = endsOf(within(property, now), comesIn);
  if (now.rest.size() != before.size())
    now.rest = before;
  std::vector<double> by(before.size());
  for (size_t c = 0; c < by.size(); ++c) {
    by[c] = after[c] - before[c];
    now.rest[c] += by[c];
  }
  const auto part = std::ranges::find_if(preset->parts, [&](const Part &each) {
    return isOf(each.of, property.path());
  });
  if (part != preset->parts.end() && isOutside(part->of) &&
      now.way.size() == by.size()) {
    double along = 0.0, whole = 0.0;
    for (size_t c = 0; c < by.size(); ++c) {
      along += by[c] * now.way[c];
      whole += now.way[c] * now.way[c];
    }
    if (whole - along > 1e-3 * whole)
      for (double &number : now.way)
        number *= 1.0 - along / whole;
  }
  PhReplaced::renew(property, now);
  return now;
}

} // namespace

void follow(PhAnimationTrack &property, const PhAnimationTrack &was,
            const KeyTime &where) {
  std::vector<PhReplacedKeys> all = property.replaced();
  if (all.empty() || all.size() != was.replaced().size())
    return;
  // Each is as it was put once those upon it are off. Where one cannot be any
  // more, the keys are nothing of those below.
  std::vector<std::pair<double, double>> mixed;
  PhAnimationTrack left = was, now = property;
  std::vector<size_t> numbers(all.size());
  for (size_t i = 0; i < numbers.size(); ++i)
    numbers[i] = i;
  for (size_t i = numbers.size(); i-- > 0;) {
    const PhReplacedKeys what = left.replaced()[i];
    if (!PhReplaced::isAsPut(left, what))
      continue;
    const bool isStill = PhReplaced::isAsPut(now, now.replaced()[i]);
    if (!isStill && PhReplaced::isKept(what))
      mixed.emplace_back(what.from, what.to);
    else if (!isStill && std::ranges::none_of(mixed, [&](const auto &range) {
               return what.begin < range.second - kKeyEpsilon &&
                      what.end > range.first + kKeyEpsilon;
             }))
      if (auto other = changed(now, left, what, where))
        all[numbers[i]] = std::move(*other);
    if (isStill) {
      PhReplaced::takeOff(now, i);
    } else {
      auto others = now.replaced();
      others.erase(others.begin() + static_cast<std::ptrdiff_t>(i));
      now.setReplaced(std::move(others));
    }
    PhReplaced::takeOff(left, i);
    numbers.erase(numbers.begin() + static_cast<std::ptrdiff_t>(i));
    i = numbers.size();
  }
  property.setReplaced(std::move(all));
}

bool isByRest(const PhAnimationTrack &property) {
  return std::ranges::any_of(ownPresets()[0].parts, [&](const Part &part) {
    return isOf(part.of, property.path());
  });
}

bool makeOwn(PhAnimationTrack &property, bool comesTo) {
  if (!isByRest(property) || property.channels().empty())
    return false;
  double begin = std::numeric_limits<double>::infinity(), end = -begin;
  for (const PhAnimationChannel &channel : property.channels()) {
    if (channel.empty())
      return false;
    begin = std::min(begin, channel.startTime());
    end = std::max(end, channel.endTime());
  }
  if (!(end - begin > kInstant))
    return false;
  // One with a single key is there all the time.
  for (size_t c = 0; c < property.channels().size(); ++c)
    if (property.channels()[c].keyCount() == 1) {
      PhKeyframe key = property.channels()[c].keys()[0];
      for (const double time : {begin, end}) {
        key.time = time;
        property.channel(c).insertKey(key);
      }
    }
  const std::vector<double> rest = endsOf(property.channels(), comesTo);
  property.setReplaced({});
  PhReplaced::note(property, ownPresets()[comesTo ? 0 : 1].id, begin, end,
                   std::vector<double>(rest.size()), rest);
  return true;
}

bool takeOffAll(PhAnimationTrack &property, std::span<const double> times) {
  PhAnimationTrack left = property;
  if (!offAt(left, times))
    return false;
  property = std::move(left);
  return true;
}

std::optional<std::vector<double>>
moveAlong(PhAnimationTrack &property, std::span<const double> times,
          double scale, const std::function<double(double)> &where) {
  PhAnimationTrack left = property;
  const auto off = offAt(left, times);
  if (!off)
    return std::nullopt;
  for (size_t i = off->size(); i-- > 0;) {
    const Off &each = (*off)[i];
    const double begin = where(each.what.begin);
    if (!putAgain(left, each, each.start,
                  {begin, where(each.what.end) - begin, scale, 0.0, true}))
      return std::nullopt;
  }
  property = std::move(left);
  return timesOf(property, *off, where);
}

std::optional<PhAnimationTrack> alone(const PhAnimationTrack &property,
                                      std::span<const double> times,
                                      double scale) {
  PhAnimationTrack left = property;
  const auto off = offAt(left, times, true);
  if (!off)
    return std::nullopt;
  PhAnimationTrack made(property.path(), property.typeName());
  for (size_t i = off->size(); i-- > 0;) {
    const Off &each = (*off)[i];
    if (!putAgain(made, each, each.start,
                  {each.what.begin, each.what.end - each.what.begin, scale, 0.0,
                   true}))
      return std::nullopt;
  }
  return made;
}

std::optional<std::vector<double>>
putAlone(PhAnimationTrack &property, const PhAnimationTrack &copied,
         const Subject &onto, double scale, double near,
         const std::function<double(double)> &where) {
  std::vector<double> times;
  for (const PhAnimationChannel &channel : copied.channels())
    for (const PhKeyframe &key : channel.keys())
      times.push_back(key.time);
  PhAnimationTrack from = copied, made = property;
  const auto off = offAt(from, times, true);
  if (!off)
    return std::nullopt;
  const Subject::Value *rest = nullptr;
  for (const auto *value :
       {&onto.opacity, &onto.position, &onto.scale, &onto.rotation})
    if (*value && (*value)->path == property.path())
      rest = &**value;
  for (size_t i = off->size(); i-- > 0;) {
    const Off &each = (*off)[i];
    Where there{where(each.what.begin), 0.0, scale, near};
    there.length = where(each.what.end) - there.begin;
    // Those that came together stay together, also where one is upon another.
    there.isMoved = i + 1 < off->size();
    const std::vector<double> &numbers = !rest               ? each.start
                                         : rest->own.empty() ? rest->numbers
                                                             : rest->own;
    if (putAgain(made, each, numbers, there, &onto))
      continue;
    there.isMoved = false;
    if (!putAgain(made, each, numbers, there, &onto))
      return std::nullopt;
  }
  property = std::move(made);
  return timesOf(property, *off, where);
}
namespace {

// Each one that can be taken off a track at a time:
// `found(clip, property, number)`.
template <typename F>
void eachPut(const PhTimeline &timeline, int track, double time, F &&found) {
  if (track < 0 || track >= static_cast<int>(timeline.tracks().size()))
    return;
  const PhTimelineTrack &target = timeline.tracks()[static_cast<size_t>(track)];
  const int index = target.clipForKey(std::max(time, 0.0));
  if (target.kind != PhTimelineTrackKind::Animation || index < 0)
    return;
  const PhTimelineClip &clip = target.clips[static_cast<size_t>(index)];
  const double at = clip.localTime(time);
  const double near = nearOf(timeline, clip);
  for (const PhAnimationTrack &property : clip.animation.tracks())
    for (size_t i = property.replaced().size(); i-- > 0;) {
      const PhReplacedKeys &what = property.replaced()[i];
      if (at >= what.begin - near && at <= what.end + near &&
          PhReplaced::isKept(what) && PhReplaced::isAsPut(property, what))
        found(static_cast<size_t>(index), property, i);
    }
}

} // namespace

std::vector<const Preset *> putAt(const PhTimeline &timeline, int track,
                                  double time) {
  std::vector<const Preset *> all;
  eachPut(timeline, track, time,
          [&](size_t, const PhAnimationTrack &property, size_t number) {
            const Preset *preset = find(property.replaced()[number].by);
            if (preset && std::ranges::find(all, preset) == all.end())
              all.push_back(preset);
          });
  return all;
}

std::optional<std::vector<Left>> takeOff(PhTimeline &timeline, int track,
                                         double time, const Preset &preset) {
  struct Found {
    size_t clip;
    std::string path;
    size_t number;
  };
  std::vector<Found> all;
  eachPut(timeline, track, time,
          [&](size_t clip, const PhAnimationTrack &property, size_t number) {
            if (property.replaced()[number].by == preset.id &&
                (all.empty() || all.back().path != property.path()))
              all.push_back({clip, property.path(), number});
          });
  if (all.empty())
    return std::nullopt;
  std::vector<Left> left;
  auto tracks = timeline.tracks();
  for (const auto &[index, path, number] : all) {
    PhAnimationClip &animation =
        tracks[static_cast<size_t>(track)].clips[index].animation;
    PhAnimationTrack &property = *animation.findTrack(path);
    PhVariant value = property.sample(property.replaced()[number].begin);
    PhReplaced::takeOff(property, number);
    PhReplaced::forget(property);
    if (property.empty()) {
      left.push_back({path, std::move(value)});
      animation.removeTrack(path);
    }
  }
  timeline.setTracks(std::move(tracks));
  return left;
}

double restOf(const PhTimeline &timeline, int track, const std::string &path,
              double time, double now) {
  if (track < 0 || track >= static_cast<int>(timeline.tracks().size()))
    return now;
  // The clip a motion would be put in there.
  PhTimelineTrack looked = timeline.tracks()[static_cast<size_t>(track)];
  const PhTimelineClip &clip = looked.clipToKeyAt(time);
  const PhAnimationTrack *property = clip.animation.findTrack(path);
  if (!property)
    return now;
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  return restAt(*property, std::max(0.0, clip.localTime(time)),
                kLongest * scale, {now})
      .numbers[0];
}

} // namespace PhMotionPresets
