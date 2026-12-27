#include "timeline/PhOwnParts.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhShineMotions.hpp"
#include "timeline/PhTextMotions.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include "timeline/PhWipeMotions.hpp"
#include <reflection/PhReflection.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>

namespace PhOwnParts {

namespace {

using PhMotionPresets::Kind;
using PhMotionSteps::Keyed;
using PhMotionSteps::Moving;
using PhShineMotions::Shine;
using PhTextMotions::Animator;
using PhWipeMotions::Wipe;

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;

constexpr const char *kFontSize = "fontSize";
constexpr const char *kCount = "count";
constexpr const char *kVertical = "vertical";
constexpr const char *kPlace = "place";
constexpr const char *kDim = "dim";

std::optional<Keyed> keyedOf(const PhComponent &component) {
  for (const auto of : {&PhTextMotions::keyedOf, &PhWipeMotions::keyedOf,
                        &PhShineMotions::keyedOf})
    if (auto keyed = of(component))
      return keyed;
  return std::nullopt;
}

std::vector<const char *> namesOf(const PhComponent &component) {
  if (dynamic_cast<const Animator *>(&component))
    return PhTextMotions::names();
  if (dynamic_cast<const Wipe *>(&component))
    return PhWipeMotions::names();
  return {PhShineMotions::kName};
}

template <typename T> std::shared_ptr<T> madeOf(const PhArchive &saved) {
  PhTypeInfo *type = PhTypeRegistry::getType<T>();
  if (!type || !saved.isObject() || saved.value("__type", "") != type->name())
    return nullptr;
  auto component = std::make_shared<T>();
  return PhReflectionArchive::load(component.get(), type, saved) ? component
                                                                 : nullptr;
}

// ── Where a layer is ─────────────────────────────────────────────────────────

// By rows, what it makes of a direction in the layer.
using Place = std::array<double, 4>;

Place placeOf(const PhLayer &layer) {
  const PhMatrix4f all = PhWipeMotions::placeOf(layer);
  return {all(0, 0), all(0, 1), all(1, 0), all(1, 1)};
}
double wholeOf(const Place &p) { return p[0] * p[3] - p[1] * p[2]; }
// The other way round.
Place backFrom(const Place &p) {
  const double whole = wholeOf(p);
  return {p[3] / whole, -p[1] / whole, -p[2] / whole, p[0] / whole};
}
Place across(const Place &p) { return {p[0], p[2], p[1], p[3]}; }

// An angle in one place so that it is seen as it is in the other. What is of no
// size there is as good as not turned.
double turned(double angle, const Place &by, const Place &back) {
  const double turn = angle * std::numbers::pi / 180.0;
  const double x = std::cos(turn), y = std::sin(turn);
  const double seenX = by[0] * x + by[1] * y, seenY = by[2] * x + by[3] * y;
  return std::atan2(back[2] * seenX + back[3] * seenY,
                    back[0] * seenX + back[1] * seenY) *
         180.0 / std::numbers::pi;
}

std::optional<Place> savedPlace(const PhArchive &of) {
  const PhArchive *place = of.find(kPlace);
  if (!place || !place->isArray() || place->size() != 4)
    return std::nullopt;
  Place saved{};
  for (size_t i = 0; i < 4; ++i)
    saved[i] = (*place)[i].asDouble();
  return saved;
}
bool hasSize(const Place &place) {
  const double whole = wholeOf(place);
  return std::isfinite(whole) && std::abs(whole) > 1e-9;
}

// ── Of keys ──────────────────────────────────────────────────────────────────

PhAnimationTrack *trackOf(std::vector<PhAnimationTrack> &keys,
                          std::string_view path) {
  const auto it =
      std::ranges::find(keys, path, [](const PhAnimationTrack &each) {
        return std::string_view(each.path());
      });
  return it == keys.end() ? nullptr : &*it;
}

template <typename F> void eachKey(PhAnimationTrack &property, F &&change) {
  for (size_t c = 0; c < property.channels().size(); ++c) {
    std::vector<PhKeyframe> keys = property.channels()[c].keys();
    for (PhKeyframe &key : keys)
      change(key);
    property.channel(c).setKeys(std::move(keys));
  }
}

void enlarge(std::vector<PhAnimationTrack> &keys, std::string_view path,
             double by) {
  if (PhAnimationTrack *property = trackOf(keys, path))
    eachKey(*property, [&](PhKeyframe &key) {
      key.value *= by;
      key.inTangent *= by;
      key.outTangent *= by;
    });
}

// About the first of them all.
void stretch(std::vector<PhAnimationTrack> &keys, double by) {
  double first = std::numeric_limits<double>::infinity();
  for (const PhAnimationTrack &property : keys)
    for (const PhAnimationChannel &channel : property.channels())
      if (!channel.empty())
        first = std::min(first, channel.startTime());
  for (PhAnimationTrack &property : keys)
    eachKey(property, [&](PhKeyframe &key) {
      key.time = first + (key.time - first) * by;
      key.inTangent /= by;
      key.outTangent /= by;
    });
}

double secondsOf(const PhAnimationTrack &property) {
  return property.endTime() - property.channels()[0].startTime();
}

// The same curve by keys that say of themselves how they go on: what is under
// way is known by those.
void sayHow(PhAnimationChannel &channel) {
  const PhAnimationChannel was = channel;
  std::vector<PhKeyframe> keys;
  for (size_t i = 0; i < was.keyCount(); ++i) {
    PhKeyframe key = was.keys()[i];
    if (i + 1 < was.keyCount() && key.interp == PhKeyInterp::Linear) {
      key.interp = PhKeyInterp::Eased;
      key.ease = {};
      key.ease.easing = PhTweenEasing::Linear;
    } else if (i + 1 < was.keyCount() && (key.interp == PhKeyInterp::Auto ||
                                          key.interp == PhKeyInterp::Bezier)) {
      const PhKeyframe &next = was.keys()[i + 1];
      const PhKeyCuts::Curve curves[] = {[&](double time) {
        return time < next.time - kKeyEpsilon ? was.evaluate(time) : next.value;
      }};
      const double times[] = {key.time, next.time};
      const auto between = PhKeyCuts::along(curves, times, 5e-4);
      keys.insert(keys.end(), between[0].begin(), between[0].end());
      continue;
    }
    keys.push_back(key);
  }
  channel.setKeys(std::move(keys));
}

// ── Of each ──────────────────────────────────────────────────────────────────

// Lengths go by the size of what is written, and each letter, word or line
// takes as long as it did, however many there are.
void setUp(Animator &animator, const PhArchive &of,
           const PhTextLayerComponent &text,
           std::vector<PhAnimationTrack> &keys) {
  const double size = of.value(kFontSize, 0.0);
  if (std::isfinite(size) && size > 0.0 && text.fontSize() > 0) {
    const double by = text.fontSize() / size;
    const auto ratio = static_cast<float>(by);
    animator.setPosition(PhVector2f(animator.position() * ratio));
    animator.setLetterSpacing(animator.letterSpacing() * ratio);
    animator.setDrawnWidth(animator.drawnWidth() * ratio);
    for (const char *path : {"position", "letterSpacing", "drawnWidth"})
      enlarge(keys, path, by);
  }
  // What comes out from behind its line is beside it in a column.
  if (animator.masked() && of.value(kVertical, false) != text.isVertical()) {
    animator.setPosition({animator.position().y(), animator.position().x()});
    if (PhAnimationTrack *way = trackOf(keys, "position");
        way && way->channels().size() == 2) {
      auto channels = way->channels();
      std::swap(channels[0], channels[1]);
      way->setChannels(std::move(channels));
    }
  }

  const int before = of.value(kCount, 0);
  animator.setUnit(PhTextMotions::unitIn(text, animator.unit()));
  const int now = PhTextMotions::countOf(text, animator.unit());
  if (before < 1 || now < 1 || before == now)
    return;
  const double most = animator.unit() == Animator::Unit::Characters
                          ? PhTextMotions::kLongestTyped
                          : PhTextMotions::kLongest;
  if (animator.selection() == Animator::Selection::Sequence) {
    PhAnimationTrack *progress = trackOf(keys, "progress");
    if (!progress || trackOf(keys, "overlap"))
      return;
    const double seconds = secondsOf(*progress);
    if (!(seconds > kInstant))
      return;
    const double after = 1.0 - animator.overlap();
    const double each = seconds / (1.0 + (before - 1) * after);
    const double all = each * (1.0 + (now - 1) * after);
    const double until = std::min(all, std::max(seconds, most));
    if (until < all)
      animator.setOverlap(
          static_cast<float>(1.0 - (until - each) / ((now - 1) * each)));
    stretch(keys, until / seconds);
    return;
  }
  // A range that goes all through it, from right before it to right after it.
  PhAnimationTrack *offset = trackOf(keys, "offset");
  if (!offset || trackOf(keys, "start") || trackOf(keys, "end"))
    return;
  const double width = animator.end(), seconds = secondsOf(*offset);
  const auto &all = offset->channels()[0].keys();
  const auto [from, to] = std::minmax(all.front().value, all.back().value);
  if (animator.start() != 0.0f || !(width > 0.0) || !(seconds > kInstant) ||
      std::abs(from + width) > 1e-4 || std::abs(to - 1.0) > 1e-4)
    return;
  const double each = seconds * width / (1.0 + width);
  const double until =
      std::min(each + (seconds - each) / before * now, std::max(seconds, most));
  const double wide = each / (until - each);
  animator.setEnd(static_cast<float>(wide));
  eachKey(*offset, [&](PhKeyframe &key) {
    if (key.value < 0.0)
      key.value *= wide / width;
  });
  stretch(keys, until / seconds);
}

void setUp(Wipe &wipe, const PhArchive &of, const PhLayer &layer,
           const std::vector<PhAnimationTrack> &) {
  const auto was = savedPlace(of);
  const Place is = placeOf(layer);
  if (!was || !hasSize(*was) || !hasSize(is))
    return;
  // Along a side of its layer it is along one of this.
  const auto alongSide = [](double angle) {
    return std::round(angle / 90.0) * 90.0;
  };
  const bool isAlong = std::abs(wipe.angle() - alongSide(wipe.angle())) < 1e-3;
  const double angle = turned(wipe.angle(), *was, backFrom(is));
  wipe.setAngle(static_cast<float>(
      std::remainder(isAlong ? alongSide(angle) : angle, 360.0)));
  // In a mirror a clock goes the other way round.
  if (wipe.kind() == Wipe::Kind::Clock &&
      (wholeOf(*was) < 0.0) != (wholeOf(is) < 0.0))
    wipe.setReverse(!wipe.reverse());
}

void setUp(Shine &shine, const PhArchive &of, const PhLayer &layer,
           const std::vector<PhAnimationTrack> &) {
  // What is all white is darker beside it, unless somebody says how dark.
  if (!of.has(kDim))
    shine.setDim(PhShineMotions::shineFor(layer)->dim());
  const auto was = savedPlace(of);
  const Place is = placeOf(layer);
  // Its band stays as it is seen, and it goes across that.
  if (was && hasSize(*was) && hasSize(is))
    shine.setAngle(static_cast<float>(
        turned(shine.angle(), backFrom(across(*was)), across(is))));
}

// Made anew and set up, with its keys; null where there is nothing for it.
template <typename T, typename On>
std::shared_ptr<PhComponent> madeFor(const Part &part, On *on,
                                     std::vector<PhAnimationTrack> &keys) {
  if (!on)
    return nullptr;
  auto component = madeOf<T>(part.component);
  if (component)
    setUp(*component, part.of, *on, keys);
  return component;
}

bool isA(const Part &part, const PhTypeInfo *type) {
  return type && part.component.value("__type", "") == type->name();
}

} // namespace

bool isOne(const PhObject &object) {
  const auto *component = dynamic_cast<const PhComponent *>(&object);
  return component && component->ownerNode() && keyedOf(*component);
}

std::optional<Part> partOf(PhComponent &component, const std::string &track) {
  if (!isOne(component))
    return std::nullopt;
  Part part;
  const std::string start =
      PhTimelineOwner::displayName(&component).toStdString() + " › ";
  for (const char *name : namesOf(component))
    if (track == start + name)
      part.name = name;
  part.of = PhArchive::object();
  part.component = PhReflectionArchive::save(&component, component.typeInfo());
  for (const char *of : {"id", "name", "enabled", "locked"})
    part.component.remove(of);

  if (const auto *animator = dynamic_cast<const Animator *>(&component)) {
    if (const auto *text = PhTextMotions::textOf(component)) {
      part.of[kFontSize] = static_cast<double>(text->fontSize());
      part.of[kCount] = PhTextMotions::countOf(*text, animator->unit());
      part.of[kVertical] = text->isVertical();
    }
    return part;
  }
  const auto *layer = dynamic_cast<const PhLayer *>(component.ownerNode());
  if (!layer)
    return part;
  part.of[kPlace] = PhArchive::arrayOf(placeOf(*layer));
  if (const auto *shine = dynamic_cast<const Shine *>(&component);
      shine && shine->dim() != PhShineMotions::shineFor(*layer)->dim())
    part.of[kDim] = true;
  return part;
}

bool fits(const Part &part, PhObject &node) {
  if (isA(part, PhTypeRegistry::getType<Animator>()))
    return PhTextMotions::textOf(node);
  return (isA(part, PhTypeRegistry::getType<Wipe>()) ||
          isA(part, PhTypeRegistry::getType<Shine>())) &&
         PhWipeMotions::layerOf(node);
}

std::optional<Moving> movingFor(const Part &part, PhObject &node,
                                std::vector<PhAnimationTrack> keys) {
  if (!fits(part, node))
    return std::nullopt;
  std::erase_if(keys, [](const PhAnimationTrack &property) {
    return property.empty() || property.channels()[0].empty();
  });
  Moving moving;
  const auto take = [&](std::shared_ptr<PhComponent> made) {
    if (!moving.component)
      moving.component = std::move(made);
  };
  take(madeFor<Animator>(part, PhTextMotions::textOf(node), keys));
  take(madeFor<Wipe>(part, PhWipeMotions::layerOf(node), keys));
  take(madeFor<Shine>(part, PhWipeMotions::layerOf(node), keys));
  if (!moving.component || keys.empty())
    return std::nullopt;

  const Keyed keyed = *keyedOf(*moving.component);
  moving.kind = keyed.kind;
  moving.name = part.name;
  moving.names = namesOf(*moving.component);
  // One of another sort is none it is instead of.
  if (dynamic_cast<const Animator *>(moving.component.get()))
    moving.keyed = &PhTextMotions::keyedOf;
  else if (dynamic_cast<const Wipe *>(moving.component.get()))
    moving.keyed = &PhWipeMotions::keyedOf;
  else
    moving.keyed = &PhShineMotions::keyedOf;

  double first = std::numeric_limits<double>::infinity();
  for (const PhAnimationTrack &property : keys)
    for (const PhAnimationChannel &channel : property.channels())
      if (!channel.empty())
        first = std::min(first, channel.startTime());
  if (PhAnimationTrack *path = trackOf(keys, keyed.path);
      path && path->channels().size() == 1 && secondsOf(*path) > kInstant) {
    moving.path = keyed.path;
    sayHow(path->channel(0));
    const auto &all = path->channels()[0].keys();
    first = all.front().time;
    moving.seconds = all.back().time - first;
    moving.from = all.front().value;
    moving.to = all.back().value;
  }
  moving.after = first;
  for (PhAnimationTrack &property : keys)
    eachKey(property, [&](PhKeyframe &key) { key.time -= first; });
  moving.keys = std::move(keys);
  return moving;
}

} // namespace PhOwnParts
