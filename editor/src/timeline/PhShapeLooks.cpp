#include "timeline/PhShapeLooks.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhPreviewValues.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

namespace PhShapeLooks {

namespace {

using Shape = PhShapeLayerComponent;
using Line = PhShapeLineLayerComponent;
using Fill = PhShapeFillLayerComponent;
using Numbers = std::vector<double>;

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;

constexpr const char *kComes = "comes";
constexpr const char *kStarts = "starts";
constexpr const char *kPath = "vectorShape";
constexpr const char *kPathType = "VectorShape2d";
constexpr const char *kCorners = "cornerRadius";

// ── Values ───────────────────────────────────────────────────────────────────

const PhAnimationValueAdapter &adapterOf(const std::string &typeName) {
  auto *adapter = PhAnimationAdapterRegistry::find(typeName);
  return adapter ? *adapter : *PhAnimationAdapterRegistry::scalarFallback();
}

bool isSame(const Numbers &a, const Numbers &b) {
  return std::ranges::equal(a, b, [](double x, double y) {
    return std::abs(x - y) <= 1e-4 * std::max({1.0, std::abs(x), std::abs(y)});
  });
}

// All of a property at the time of a key.
Numbers numbersAt(const PhAnimationTrack &property, const PhKeyframe &key) {
  if (adapterOf(property.typeName()).isWhole())
    return Numbers(key.numbers.values().begin(), key.numbers.values().end());
  Numbers numbers;
  for (const PhAnimationChannel &channel : property.channels())
    numbers.push_back(channel.evaluate(key.time));
  return numbers;
}
const PhKeyframe &firstOf(const PhAnimationTrack &property) {
  return property.channels()[0].keys().front();
}
const PhKeyframe &lastOf(const PhAnimationTrack &property) {
  return property.channels()[0].keys().back();
}
bool isWhole(const PhAnimationTrack &property) {
  return !property.channels().empty() &&
         std::ranges::none_of(
             property.channels(),
             [](const auto &channel) { return channel.empty(); }) &&
         std::ssize(property.channels()) ==
             adapterOf(property.typeName()).channelCount();
}

// Whether more of it is more: a length, a place. A colour is another one.
bool isAmount(const std::string &typeName) {
  return typeName == "float" || typeName == "double" ||
         typeName.starts_with("Vector2") || typeName.starts_with("Vector3") ||
         typeName.starts_with("Vector4");
}

std::shared_ptr<PhVectorShape2d> pathOf(const Numbers &numbers) {
  const PhVariant value = adapterOf(kPathType).compose(numbers);
  const auto path = value.getAs<PhVectorShape2d>();
  return path ? std::make_shared<PhVectorShape2d>(*path) : nullptr;
}
Numbers numbersOf(const PhVectorShape2d &path) {
  return adapterOf(kPathType).numbersOf(
      PhVariant(std::make_shared<PhVectorShape2d>(path)));
}

// ── Components ───────────────────────────────────────────────────────────────

const char *sortOf(const PhObject &object) {
  return dynamic_cast<const Shape *>(&object)  ? "shape"
         : dynamic_cast<const Line *>(&object) ? "line"
         : dynamic_cast<const Fill *>(&object) ? "fill"
                                               : nullptr;
}

double sideOf(const PhLayer &layer) {
  return std::min(layer.size().x(), layer.size().y());
}

// Whether a key of that would be seen on the component.
bool shows(PhComponent &component, const PhAnimationTrack &property) {
  const std::string &path = property.path();
  if (!isLook(component, path) || !isWhole(property) ||
      component.isPropertyLocked(path))
    return false;
  if (path == kPath) {
    const auto is = pathOf(numbersAt(property, firstOf(property)));
    return property.typeName() == kPathType && is &&
           is->closed() == static_cast<Shape &>(component).asPath().closed();
  }
  const auto keyable = PhKeyables::keyableAt(component, path);
  if (!keyable || keyable->first != property.typeName())
    return false;

  const auto *shape = dynamic_cast<const Shape *>(&component);
  const auto *line = dynamic_cast<const Line *>(&component);
  const auto *fill = dynamic_cast<const Fill *>(&component);
  const Shape::Fill paint = shape  ? shape->fill()
                            : line ? line->paint()
                                   : fill->fill();
  const bool hasGradient = shape  ? shape->hasGradient()
                           : line ? line->hasGradient()
                                  : fill->hasGradient();
  if (path == "fillColor" || (line && path == "lineColor"))
    return paint == Shape::Fill::Solid;
  if (path.starts_with("gradient") || path == "fillGradient" ||
      path == "lineGradient")
    return hasGradient;
  if (path == kCorners)
    return shape->hasCorners();
  if (path == "points")
    return shape->hasPoints();
  if (path == "innerRadius")
    return shape->kind() == Shape::Kind::Star;
  if (path == "closed" || path == "interpolation")
    return shape->kind() == Shape::Kind::Path;
  return true;
}

// Whether it is of a line, which has to be there for that.
bool isOfLine(const PhObject &component, const std::string &path) {
  return dynamic_cast<const Line *>(&component) || path.starts_with("line") ||
         path.starts_with("dash") || path == "gap" || path == "miterLimit";
}

// ── From keys ────────────────────────────────────────────────────────────────

// Has the keys say of themselves how they go on, as those of one under way do.
void sayHow(PhAnimationTrack &property) {
  if (adapterOf(property.typeName()).isWhole()) {
    // It goes on by the order of the keys.
    std::vector<PhKeyframe> keys = property.channels()[0].keys();
    PhAnimationChannel order;
    for (size_t i = 0; i < keys.size(); ++i) {
      PhKeyframe key(keys[i].time, static_cast<double>(i), keys[i].interp);
      key.ease = keys[i].ease;
      if (key.interp == PhKeyInterp::Bezier)
        key.interp = PhKeyInterp::Linear;
      order.insertKey(key);
    }
    PhKeyCuts::sayHow(order);
    if (order.keyCount() != keys.size())
      return;
    for (size_t i = 0; i < keys.size(); ++i) {
      keys[i].interp = order.keys()[i].interp;
      keys[i].ease = order.keys()[i].ease;
    }
    property.channel(0).setKeys(std::move(keys));
    return;
  }
  const size_t count = property.channels().size();
  for (size_t c = 0; c < count; ++c)
    PhKeyCuts::sayHow(property.channel(c));
  // What stays as it is in one of them may not on another shape, and goes with
  // the one that changes most then.
  const std::vector<PhAnimationChannel> all = property.channels();
  if (std::ranges::any_of(all, [&](const PhAnimationChannel &channel) {
        return channel.keyCount() != all[0].keyCount();
      }))
    return;
  std::vector<std::vector<PhKeyframe>> keys;
  for (const PhAnimationChannel &channel : all)
    keys.push_back(channel.keys());
  for (size_t i = 1; i < all[0].keyCount(); ++i) {
    const auto way = [&](size_t c) {
      return std::abs(keys[c][i].value - keys[c][i - 1].value);
    };
    size_t most = 0;
    for (size_t c = 1; c < count; ++c)
      if (way(c) > way(most))
        most = c;
    for (size_t c = 0; c < count; ++c)
      if (way(c) < 1e-6) {
        keys[c][i - 1].interp = keys[most][i - 1].interp;
        keys[c][i - 1].ease = keys[most][i - 1].ease;
      }
  }
  for (size_t c = 0; c < count; ++c)
    property.channel(c).setKeys(std::move(keys[c]));
}

struct Keyed {
  PhComponent *component;
  std::vector<PhAnimationTrack> keys;
};

// What of copied keys is one, by component, in the order those are drawn in.
std::vector<Keyed> keyedIn(const PhTimeline &copied,
                           const ComponentOf &componentOf) {
  std::vector<Keyed> all;
  for (const PhTimelineTrack &track : copied.tracks()) {
    PhComponent *component = componentOf ? componentOf(track.target) : nullptr;
    if (!component || !dynamic_cast<PhLayer *>(component->ownerNode()))
      continue;
    for (const PhTimelineClip &clip : track.clips)
      for (const PhAnimationTrack &property : clip.animation.tracks()) {
        if (!isLook(*component, property.path()) || !isWhole(property))
          continue;
        auto it = std::ranges::find(all, component, &Keyed::component);
        if (it == all.end())
          it = all.insert(it, {component, {}});
        const auto same = std::ranges::find(it->keys, property.path(),
                                            &PhAnimationTrack::path);
        if (same == it->keys.end()) {
          it->keys.push_back(property);
          it->keys.back().setReplaced({});
          continue;
        }
        for (size_t c = 0;
             c < std::min(same->channels().size(), property.channels().size());
             ++c)
          for (const PhKeyframe &key : property.channels()[c].keys())
            same->channel(c).insertKey(key);
      }
  }
  // What stays as it is does nothing.
  for (Keyed &keyed : all)
    std::erase_if(keyed.keys, [](const PhAnimationTrack &property) {
      const Numbers first = numbersAt(property, firstOf(property));
      return std::ranges::all_of(
          property.channels()[0].keys(), [&](const PhKeyframe &key) {
            return isSame(numbersAt(property, key), first);
          });
    });
  std::erase_if(all, [](const Keyed &keyed) { return keyed.keys.empty(); });
  std::ranges::stable_sort(all, {}, [](const Keyed &keyed) {
    const auto components =
        static_cast<PhLayer *>(keyed.component->ownerNode())->allComponents();
    return std::ranges::find(components, keyed.component) - components.begin();
  });
  return all;
}

// Whether it comes to how the component is by itself with its last key, or
// starts from that; nothing where it is that with neither, or with both.
std::optional<bool> comesTo(PhComponent &component,
                            const PhAnimationTrack &property) {
  const std::string &path = property.path();
  const Numbers is = adapterOf(property.typeName())
                         .numbersOf(PhPreviewValues::holds(component, path)
                                        ? PhPreviewValues::own(component, path)
                                        : component.getProperty(path));
  const bool first = isSame(is, numbersAt(property, firstOf(property)));
  const bool last = isSame(is, numbersAt(property, lastOf(property)));
  return first == last ? std::nullopt : std::optional(last);
}

// ── Onto a shape ─────────────────────────────────────────────────────────────

struct Putting {
  PhTimeline &timeline;
  PhObject *owner;
  double playhead, at;
  double larger; // the shorter side of the layer than that it was made for
  PhKeyEdits::Keys &placed;
  std::vector<PhScenePropertyEdit> &settings;
  bool isOnlyShown;

  // How it is at a time; nothing where it is not keyed.
  std::optional<PhVariant> keyedAt(PhObject &component, const std::string &path,
                                   double time) const {
    int track = -1;
    // Looking for it makes one where there is none.
    std::optional<PhTimeline> looked;
    if (PhTimelineOwner::isTimeline(owner))
      track = PhTimelineOwner::trackOf(timeline, component, path);
    else
      track = PhTimelineOwner::trackFor(looked.emplace(timeline), owner,
                                        component, path);
    if (track < 0 || track >= std::ssize(timeline.tracks()) ||
        !timeline.tracks()[static_cast<size_t>(track)].keys(path))
      return std::nullopt;
    return PhMotionSteps::valueAt(timeline, track, path, time);
  }

  // The keys for something that is `own` by itself, which this was as `rest`.
  std::vector<PhAnimationChannel> keysFor(const PhAnimationTrack &saved,
                                          const Numbers &rest,
                                          const Numbers &own) const {
    std::vector<PhAnimationChannel> channels = saved.channels();
    const bool isPath = saved.path() == kPath;
    if (isPath || adapterOf(saved.typeName()).isWhole()) {
      std::vector<PhKeyframe> keys = channels[0].keys();
      const auto isRest = [&](const PhKeyframe &key) {
        return isSame(numbersAt(saved, key), rest);
      };
      for (size_t i = 0; i < keys.size(); ++i) {
        if (!isRest(saved.channels()[0].keys()[i]))
          continue;
        Numbers is = own;
        if (isPath) {
          // With its points where those of the next one are most like them.
          const auto &was = saved.channels()[0].keys();
          size_t other = i;
          while (other < was.size() && isRest(was[other]))
            ++other;
          if (other == was.size())
            for (other = i; other > 0 && isRest(was[other]);)
              --other;
          const auto next = pathOf(numbersAt(saved, was[other]));
          const auto mine = pathOf(own);
          if (next && mine)
            is = numbersOf(PhVectorShape2d::matched(*next, *mine).second);
        }
        keys[i].numbers =
            PhKeyNumbers(std::vector<float>(is.begin(), is.end()));
      }
      channels[0].setKeys(std::move(keys));
      return channels;
    }
    const size_t count = std::min({channels.size(), rest.size(), own.size()});
    for (size_t c = 0; c < count; ++c) {
      std::vector<PhKeyframe> keys = channels[c].keys();
      if (isAmount(saved.typeName())) {
        // A corner is as many times as round, or by the size of the layer.
        const bool isCorner = saved.path() == kCorners;
        const bool isTimes = isCorner && rest[c] > 1e-3 && own[c] > 1e-3;
        const double by = isTimes ? own[c] / rest[c] : isCorner ? larger : 1.0;
        const double more = isTimes ? 0.0 : own[c] - rest[c] * by;
        for (PhKeyframe &key : keys) {
          key.value = more + key.value * by;
          if (isCorner)
            key.value = std::max(key.value, 0.0);
          key.inTangent *= by;
          key.outTangent *= by;
        }
      } else {
        for (PhKeyframe &key : keys)
          if (isSame(numbersAt(saved, key), rest))
            key.value = own[c];
      }
      channels[c].setKeys(std::move(keys));
    }
    return channels;
  }

  // As a motion does: what goes on from there leads into it, and what it comes
  // from is held until then.
  void insert(PhAnimationTrack &property,
              const std::vector<PhAnimationChannel> &made, bool comes,
              double begin, double scale) const {
    const PhAnimationValueAdapter &adapter = adapterOf(property.typeName());
    property.ensureChannels(made.size());
    const std::vector<PhAnimationChannel> was = property.channels();
    const auto leadsOn = [](const PhKeyframe &key) {
      return key.interp == PhKeyInterp::Eased ||
             key.interp == PhKeyInterp::Handles;
    };
    for (size_t c = 0; c < made.size(); ++c) {
      const std::vector<PhKeyframe> &before = was[c].keys();
      double until = begin + made[c].endTime() * scale;
      // One that is under way goes no further than here.
      for (size_t i = 1; i < before.size(); ++i)
        if (leadsOn(before[i - 1]) &&
            before[i - 1].time < begin + kKeyEpsilon &&
            before[i].time > begin + kKeyEpsilon)
          until = std::max(until, before[i].time);
      const auto after =
          std::ranges::find_if(before, [&](const PhKeyframe &key) {
            return key.time > until + kKeyEpsilon;
          });
      const bool isHeld = after != before.begin() && after != before.end() &&
                          (after - 1)->interp == PhKeyInterp::Constant;
      auto cut = PhKeyCuts::before(was[c], begin, [&](double time) {
        return adapter.keysOf(adapter.numbersOf(adapter.sample(was, time)),
                              time, PhKeyInterp::Handles)[c];
      });
      std::vector<PhKeyframe> keys = std::move(cut.keys);
      if (comes && !keys.empty())
        keys.back().interp = PhKeyInterp::Constant;
      const size_t first = keys.size();
      for (PhKeyframe key : made[c].keys()) {
        key.time = begin + key.time * scale;
        key.inTangent /= scale;
        key.outTangent /= scale;
        keys.push_back(std::move(key));
      }
      if (!comes && first > 0)
        keys[first].inTangent = cut.inTangent;
      if (after != before.end())
        keys.back().interp = isHeld ? PhKeyInterp::Constant : PhKeyInterp::Auto;
      keys.insert(keys.end(), after, before.end());
      property.channel(c).setKeys(std::move(keys));
    }
  }

  bool key(PhComponent &component, const PhAnimationTrack &saved, bool comes) {
    const std::string &path = saved.path();
    auto *shape = path == kPath ? dynamic_cast<Shape *>(&component) : nullptr;
    const PhAnimationValueAdapter &adapter = adapterOf(saved.typeName());
    // Keys of a path say nothing as long as it is none.
    const auto now =
        shape && shape->kind() != Shape::Kind::Path
            ? std::nullopt
            : keyedAt(component, path, comes ? at + saved.endTime() : at);
    const Numbers own = now ? adapter.numbersOf(*now)
                        : shape
                            ? numbersOf(shape->asPath())
                            : adapter.numbersOf(component.getProperty(path));
    const Numbers rest =
        numbersAt(saved, comes ? lastOf(saved) : firstOf(saved));
    const auto made = keysFor(saved, rest, own);

    const int track =
        PhTimelineOwner::trackFor(timeline, owner, component, path);
    if (track < 0)
      return false;
    auto tracks = timeline.tracks();
    PhTimelineTrack &lane = tracks[static_cast<size_t>(track)];
    // One whose turn is yet to come waits as it begins.
    if (at > playhead)
      lane.clipToKeyAt(playhead);
    PhTimelineClip &clip = lane.clipToKeyAt(at);
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    const double begin = std::max(0.0, clip.localTime(at));
    PhAnimationTrack &property = clip.animation.track(path, saved.typeName());
    if (property.typeName() != saved.typeName())
      return false;
    insert(property, made, comes, begin, scale);
    clip.reachTo(begin + saved.endTime() * scale);

    const auto index = static_cast<int>(&clip - lane.clips.data());
    std::vector<double> times;
    for (const PhAnimationChannel &channel : made)
      for (const PhKeyframe &key : channel.keys())
        if (std::ranges::none_of(times, [&](double each) {
              return std::abs(each - key.time) < kKeyEpsilon;
            })) {
          times.push_back(key.time);
          placed.push_back({track, index, path, begin + key.time * scale});
        }
    timeline.setTracks(std::move(tracks));

    if (shape && shape->kind() != Shape::Kind::Path) {
      Shape like;
      like.setKind(Shape::Kind::Path);
      settings.push_back(
          {PhRef<PhObject>(shape), "shape", like.getProperty("shape")});
      if (isOnlyShown)
        settings.push_back(
            {PhRef<PhObject>(shape), path, adapter.compose(own)});
    }
    if (!isOnlyShown)
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, playhead))
        settings.push_back(
            {PhRef<PhObject>(&component), path, std::move(*value)});
    return true;
  }
};

// What there is of `own` for each component of a layer; of a line when that
// `hasLine`.
template <typename HasLine, typename F>
void eachFor(const Own &own, const PhLayer &layer, HasLine &&hasLine, F &&f) {
  size_t lines = 0, fills = 0;
  for (PhLayerComponent *component : layer.allComponents()) {
    const char *sort =
        component && component->isEnabled() ? sortOf(*component) : nullptr;
    if (!sort)
      continue;
    size_t number = 0;
    if (dynamic_cast<Line *>(component))
      number = lines++;
    else if (dynamic_cast<Fill *>(component))
      number = fills++;
    if (component->isLockedInHierarchy())
      continue;
    // That of its number, or the last one there is.
    const auto has = [&](size_t i) {
      const std::string target = sort + (" " + std::to_string(i));
      return std::ranges::any_of(
          own.keys.tracks(),
          [&](const PhTimelineTrack &track) { return track.target == target; });
    };
    while (number > 0 && !has(number))
      --number;
    const std::string target = sort + (" " + std::to_string(number));
    for (const PhTimelineTrack &track : own.keys.tracks())
      if (track.target == target)
        for (const PhTimelineClip &clip : track.clips)
          for (const PhAnimationTrack &property : clip.animation.tracks())
            if (shows(*component, property) &&
                (!isOfLine(*component, property.path()) || hasLine(*component)))
              f(*component, property, track.name == kComes);
  }
}

bool hasWidth(const PhObject &component) {
  return component.getProperty("lineWidth").toDouble() > 0.0;
}

// How much more of it comes to how the shape is than starts from that.
int sidesOf(const std::vector<Keyed> &all) {
  int comes = 0;
  for (const Keyed &keyed : all)
    for (const PhAnimationTrack &property : keyed.keys)
      if (const auto to = comesTo(*keyed.component, property))
        comes += *to ? 1 : -1;
  return comes;
}

} // namespace

bool isLook(PhObject &object, const std::string &path) {
  if (!sortOf(object) || PhShapeMotions::isDrawing(object, path))
    return false;
  // What every component has, as whether it is there, says nothing of a shape.
  const auto &own = object.typeInfo()->properties();
  const auto it = std::ranges::find_if(
      own, [&](const PhPropertyInfo &each) { return each.name() == path; });
  return it != own.end() && !it->isReadOnly();
}

std::optional<Side> sideOf(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const ComponentOf &componentOf) {
  const auto all = keyedIn(PhKeyEdits::copy(timeline, keys), componentOf);
  if (all.empty())
    return std::nullopt;
  Side side{true, sidesOf(all) > 0};
  for (const Keyed &keyed : all)
    for (const PhAnimationTrack &property : keyed.keys)
      if (!isSame(numbersAt(property, firstOf(property)),
                  numbersAt(property, lastOf(property))))
        side.isKnown = false;
  return side;
}

std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, std::optional<bool> comes,
                        const ComponentOf &componentOf) {
  auto all = keyedIn(PhKeyEdits::copy(timeline, keys), componentOf);
  if (all.empty())
    return std::nullopt;
  Own own;
  own.side = sideOf(*static_cast<PhLayer *>(all[0].component->ownerNode()));
  own.after = std::numeric_limits<double>::infinity();
  for (const Keyed &keyed : all)
    for (const PhAnimationTrack &property : keyed.keys)
      own.after = std::min(own.after, firstOf(property).time);

  const bool likely = sidesOf(all) > 0;
  size_t lines = 0, fills = 0;
  for (const Keyed &keyed : all) {
    size_t number = 0;
    if (dynamic_cast<Line *>(keyed.component))
      number = lines++;
    else if (dynamic_cast<Fill *>(keyed.component))
      number = fills++;
    const std::string target =
        sortOf(*keyed.component) + (" " + std::to_string(number));
    for (const bool side : {true, false}) {
      std::vector<PhAnimationTrack> of;
      for (const PhAnimationTrack &property : keyed.keys) {
        const bool its =
            comes ? *comes
                  : comesTo(*keyed.component, property).value_or(likely);
        if (its != side)
          continue;
        PhAnimationTrack moved = property;
        for (size_t c = 0; c < moved.channels().size(); ++c) {
          std::vector<PhKeyframe> each = moved.channels()[c].keys();
          for (PhKeyframe &key : each)
            key.time = std::max(0.0, key.time - own.after);
          moved.channel(c).setKeys(std::move(each));
        }
        sayHow(moved);
        of.push_back(std::move(moved));
      }
      if (of.empty())
        continue;
      PhTimelineTrack &track = own.keys.addTrack(PhTimelineTrackKind::Animation,
                                                 side ? kComes : kStarts);
      track.target = target;
      track.clips.emplace_back().animation.setTracks(std::move(of));
    }
  }
  return own;
}

bool takes(const Own &own, PhObject &object) {
  bool any = false;
  for (const PhLayer *layer : PhShapeMotions::shapesOf(object))
    eachFor(own, *layer, hasWidth,
            [&](auto &, const auto &, bool) { any = true; });
  return any;
}

void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &own, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, std::vector<PhScenePropertyEdit> &settings) {
  PhShapeMotions::eachShape(object, done, [&](PhLayer &layer, double after) {
    const double side = sideOf(layer);
    Putting putting{timeline,
                    owner,
                    time,
                    time + own.after + after,
                    own.side > 1e-3 && side > 1e-3 ? side / own.side : 1.0,
                    placed,
                    settings,
                    PhTimelineOwner::canPreview(owner)};
    bool isReached = true;
    // Or it is given one by what else the motion does.
    const auto hasLine = [&](PhObject &component) {
      return hasWidth(component) ||
             putting.keyedAt(component, "lineWidth", time).has_value();
    };
    eachFor(own, layer, hasLine,
            [&](PhComponent &component, const PhAnimationTrack &property,
                bool comes) {
              isReached = putting.key(component, property, comes) && isReached;
            });
    if (!isReached)
      PH_LOG_WARN("{}: the animation clip does not reach all of its Shape",
                  layer.name());
  });
}

} // namespace PhShapeLooks
