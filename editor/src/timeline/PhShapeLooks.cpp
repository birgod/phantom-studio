#include "timeline/PhShapeLooks.hpp"

#include "timeline/PhFlowingKeys.hpp"
#include "timeline/PhGradientMotions.hpp"
#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhShadowMotions.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhPreviewValues.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <string_view>
#include <utility>

namespace PhShapeLooks {

namespace {

using Shape = PhShapeLayerComponent;
using Line = PhShapeLineLayerComponent;
using Fill = PhShapeFillLayerComponent;
using Text = PhTextLayerComponent;
using TextOutline = PhTextOutlineLayerComponent;
using Modifier = PhShapeModifierLayerComponent;
using Trim = PhShapeTrimLayerComponent;
using Numbers = std::vector<double>;
using PhGradientMotions::Painted;

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;

constexpr const char *kComes = "comes";
constexpr const char *kStarts = "starts";
constexpr const char *kPath = "vectorShape";
constexpr const char *kPathType = "VectorShape2d";
constexpr const char *kCorners = "cornerRadius";
constexpr const char *kAside = "offset"; // of a Text Outline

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

// How what is keyed goes to something that is another one by itself.
enum class Way {
  Instead, // that is there instead of the one that was, and all else stays
  More,    // as much more or less than that
  Times,   // as many times that
  Length,  // that too, or by the size of the layer
  Part,    // of what a trim leaves
};
Way wayOf(const std::string &sort, const std::string &path,
          const std::string &typeName) {
  if (typeName != "float" && typeName != "Vector2f")
    return Way::Instead;
  if (sort == "trim" && path != "offset")
    return Way::Part;
  if (path == kCorners || path == "radius" || path == "amount" ||
      path == "spacing" || path == "move" || path == "lineWidth" ||
      (sort == "outline" && path == kAside))
    return Way::Length;
  return path == "scale" || path == "speed" || path.ends_with("Opacity")
             ? Way::Times
             : Way::More;
}
bool isNothing(const Numbers &numbers) {
  return std::ranges::all_of(
      numbers, [](double number) { return std::abs(number) < 1e-3; });
}
// How many times one is the other; nothing where it goes another way.
std::optional<double> ratioOf(const Numbers &one, const Numbers &other) {
  double times = 0.0, most = 0.0;
  for (size_t i = 0; i < std::min(one.size(), other.size()); ++i)
    if (std::abs(other[i]) > most) {
      most = std::abs(other[i]);
      times = one[i] / other[i];
    }
  Numbers made = other;
  for (double &number : made)
    number *= times;
  return most > 0.0 && isSame(made, one) ? std::optional(times) : std::nullopt;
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

// So many times as much, and more.
void change(PhAnimationTrack &property, double by, double more) {
  for (size_t c = 0; c < property.channels().size(); ++c) {
    std::vector<PhKeyframe> keys = property.channels()[c].keys();
    for (PhKeyframe &key : keys) {
      key.value = key.value * by + more;
      key.inTangent *= by;
      key.outTangent *= by;
    }
    property.channel(c).setKeys(std::move(keys));
  }
}

// ── Components ───────────────────────────────────────────────────────────────

// What makes something of what the layers under it are is none of these.
struct SortOfModifier {
  const char *name;
  bool (*is)(const PhObject &);
  std::shared_ptr<PhLayerComponent> (*make)();
};
template <typename T>
constexpr SortOfModifier sortOfModifier(const char *name) {
  return {name,
          [](const PhObject &object) {
            return dynamic_cast<const T *>(&object) != nullptr;
          },
          []() -> std::shared_ptr<PhLayerComponent> {
            return std::make_shared<T>();
          }};
}
constexpr SortOfModifier kModifiers[] = {
    sortOfModifier<PhShapeTrimLayerComponent>("trim"),
    sortOfModifier<PhShapeRoundLayerComponent>("round"),
    sortOfModifier<PhShapeOffsetLayerComponent>("offset"),
    sortOfModifier<PhShapeWiggleLayerComponent>("wiggle"),
    sortOfModifier<PhShapeRepeaterLayerComponent>("repeater"),
};
// What is something more there as well, for a text.
constexpr SortOfModifier kOutline = sortOfModifier<TextOutline>("outline");
// A shadow or an extrusion.
bool isAside(const PhObject &object) {
  const auto *outline = dynamic_cast<const TextOutline *>(&object);
  return outline && outline->style() != TextOutline::Style::Line;
}

const char *sortOf(const PhObject &object) {
  for (const SortOfModifier &each : kModifiers)
    if (each.is(object))
      return each.name;
  return dynamic_cast<const Shape *>(&object)         ? "shape"
         : dynamic_cast<const Line *>(&object)        ? "line"
         : dynamic_cast<const Fill *>(&object)        ? "fill"
         : dynamic_cast<const Text *>(&object)        ? "text"
         : dynamic_cast<const TextOutline *>(&object) ? "outline"
                                                      : nullptr;
}
std::string targetOf(const char *sort, size_t number) {
  return sort + (" " + std::to_string(number));
}

// One that was saved; null when that is none of its sort.
std::shared_ptr<PhLayerComponent> madeOf(const Own::Modifier &saved) {
  const auto madeAs =
      [&](const SortOfModifier &sort) -> std::shared_ptr<PhLayerComponent> {
    if (!saved.target.starts_with(std::string(sort.name) + " "))
      return nullptr;
    auto made = sort.make();
    PhTypeInfo *type = made->typeInfo();
    return saved.component.isObject() &&
                   saved.component.value("__type", "") == type->name() &&
                   PhReflectionArchive::load(made.get(), type, saved.component)
               ? made
               : nullptr;
  };
  for (const SortOfModifier &each : kModifiers)
    if (auto made = madeAs(each))
      return made;
  return madeAs(kOutline);
}
std::shared_ptr<TextOutline> outlineOf(const Own::Modifier &saved) {
  return std::dynamic_pointer_cast<TextOutline>(madeOf(saved));
}
std::shared_ptr<TextOutline> outlineOf(const Own &own,
                                       const std::string &target) {
  const auto it =
      std::ranges::find(own.modifiers, target, &Own::Modifier::target);
  return it == own.modifiers.end() ? nullptr : outlineOf(*it);
}

// ── The outline of a text ────────────────────────────────────────────────────

bool isOfOutline(const std::string &path) {
  return path.starts_with("outline");
}
// Whether it could get one.
bool lacksOutline(const Text &text) {
  return !(text.outlineWidth() > 0.0f &&
           text.outlineFill() != Text::Fill::None) &&
         !text.isLockedInHierarchy() && !text.isPropertyLocked("outlineWidth");
}
// A text with the same one, as it is by itself; null where there is none.
std::shared_ptr<Text> likeOutlineOf(const PhLayer &layer) {
  auto *text = layer.getEnabledComponent<Text>();
  if (!text)
    return nullptr;
  auto like = std::make_shared<Text>();
  for (const PhPropertyInfo &each : text->typeInfo()->properties())
    if (isOfOutline(each.name()))
      like->setProperty(each.name(),
                        PhPreviewValues::holds(*text, each.name())
                            ? PhPreviewValues::own(*text, each.name())
                            : text->getProperty(each.name()));
  return lacksOutline(*like) ? nullptr : like;
}
PhArchive savedOutline(Text &text) {
  const PhArchive all = PhReflectionArchive::save(&text, text.typeInfo());
  PhArchive saved = PhArchive::object();
  for (const PhPropertyInfo &each : text.typeInfo()->properties())
    if (isOfOutline(each.name()))
      if (const PhArchive *value = all.find(each.name()))
        saved[each.name()] = *value;
  return saved;
}
// The one that was saved; null for none.
std::shared_ptr<Text> outlinedAs(const Own &own) {
  if (!own.outline.isObject())
    return nullptr;
  auto made = std::make_shared<Text>();
  return PhReflectionArchive::load(made.get(), made->typeInfo(), own.outline) &&
                 !lacksOutline(*made)
             ? made
             : nullptr;
}

// ── Gradients ────────────────────────────────────────────────────────────────

bool isOfGradient(const std::string &path) {
  return path.starts_with("gradient") || path == "fillGradient" ||
         path == "lineGradient" || path.starts_with("outlineGradient");
}
std::vector<Painted> paintedOf(PhObject &object) {
  auto *component = dynamic_cast<PhLayerComponent *>(&object);
  return component ? PhGradientMotions::paintedBy(*component)
                   : std::vector<Painted>();
}
// The one that has its colour or its gradient there.
std::optional<Painted> paintedAt(PhObject &object, const std::string &path) {
  for (Painted &each : paintedOf(object))
    if (path == each.colorPath || each.isOfGradient(path))
      return std::move(each);
  return std::nullopt;
}

struct Keyed {
  PhComponent *component;
  std::vector<PhAnimationTrack> keys;
  bool isStill = false; // by those
};

// How one is filled, and its outline drawn, where its gradients have keys;
// nothing where none has.
std::optional<Own::Paint> paintFrom(const Keyed &keyed,
                                    const std::string &target) {
  PhComponent &component = *keyed.component;
  const PhArchive all =
      PhReflectionArchive::save(&component, component.typeInfo());
  PhArchive saved = PhArchive::object();
  bool any = false;
  for (const Painted &painted : paintedOf(component)) {
    if (!painted.hasGradient() ||
        std::ranges::none_of(keyed.keys, [&](const PhAnimationTrack &property) {
          return painted.isOfGradient(property.path());
        }))
      continue;
    any = true;
    for (const PhPropertyInfo &each : component.typeInfo()->properties())
      if (each.name() == painted.fillPath || painted.isOfGradient(each.name()))
        if (const PhArchive *value = all.find(each.name()))
          saved[each.name()] = *value;
  }
  return any ? std::optional(Own::Paint{target, std::move(saved)})
             : std::nullopt;
}
// Something that is filled so; null where nothing is known of that.
std::shared_ptr<PhLayerComponent> filledAs(const Own &own,
                                           const std::string &target) {
  const auto paint = std::ranges::find(own.paints, target, &Own::Paint::target);
  if (paint == own.paints.end() || !paint->component.isObject())
    return nullptr;
  std::shared_ptr<PhLayerComponent> made;
  if (target.starts_with("shape "))
    made = std::make_shared<Shape>();
  else if (target.starts_with("line "))
    made = std::make_shared<Line>();
  else if (target.starts_with("fill "))
    made = std::make_shared<Fill>();
  else if (target.starts_with("outline "))
    made = std::make_shared<TextOutline>();
  else if (target.starts_with("text ")) {
    auto text = std::make_shared<Text>();
    text->setOutlineWidth(1.0f); // or it would have none to be of any colour
    made = std::move(text);
  }
  if (!made || !PhReflectionArchive::load(made.get(), made->typeInfo(),
                                          paint->component))
    return nullptr;
  return made;
}
// The same one of something filled so; nothing where that has no gradient.
std::optional<Painted> gradientOf(PhObject *filled, const Painted &painted) {
  if (filled)
    for (Painted &each : paintedOf(*filled))
      if (each.fillPath == std::string_view(painted.fillPath) &&
          each.hasGradient())
        return std::move(each);
  return std::nullopt;
}

// Whether its colours are with the last key where they were with the first.
bool goesAround(PhObject &component, const PhAnimationTrack &property) {
  const auto painted = paintedAt(component, property.path());
  const double round = painted && property.path() == painted->offsetPath()
                           ? painted->round()
                           : 0.0;
  if (!(round > 0.0))
    return false;
  const double rounds =
      (lastOf(property).value - firstOf(property).value) / round;
  return std::abs(rounds - std::round(rounds)) < 1e-3;
}

double sideOf(const PhLayer &layer) {
  return std::min(layer.size().x(), layer.size().y());
}

// Whether a key of that would be seen on the component, which gets a gradient
// where it is of one colour and what it is to be `like` has one.
bool shows(PhComponent &component, const PhAnimationTrack &property,
           PhComponent *like = nullptr) {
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
  if (dynamic_cast<const Modifier *>(&component))
    return true;

  if (const auto painted = paintedAt(component, path)) {
    const bool isOfOne = painted->fill == Shape::Fill::Solid;
    if (path == painted->colorPath)
      return isOfOne;
    return painted->hasGradient() ||
           (isOfOne && gradientOf(like, *painted) &&
            !component.isPropertyLocked(painted->fillPath));
  }
  const auto *shape = dynamic_cast<const Shape *>(&component);
  // Of an outline that a text has not.
  if (dynamic_cast<const Text *>(&component))
    return false;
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
  return dynamic_cast<const Line *>(&component) ||
         dynamic_cast<const TextOutline *>(&component) ||
         path.starts_with("line") || path.starts_with("dash") ||
         path == "gap" || path == "miterLimit";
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

// Whether it is the same with all of its keys.
bool staysAsItIs(const PhAnimationTrack &property) {
  const Numbers first = numbersAt(property, firstOf(property));
  return std::ranges::all_of(property.channels()[0].keys(),
                             [&](const PhKeyframe &key) {
                               return isSame(numbersAt(property, key), first);
                             });
}
// All of one layer, in the order they are drawn in.
void putInOrder(std::vector<Keyed> &all) {
  std::ranges::stable_sort(all, {}, [](const Keyed &keyed) {
    const auto components =
        static_cast<PhLayer *>(keyed.component->ownerNode())->allComponents();
    return std::ranges::find(components, keyed.component) - components.begin();
  });
}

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
          if (const auto flow = PhFlowingKeys::of(property))
            PhFlowingKeys::note(it->keys.back(), flow->begin, flow->end,
                                flow->round);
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
    std::erase_if(keyed.keys, staysAsItIs);
  std::erase_if(all, [](const Keyed &keyed) { return keyed.keys.empty(); });
  putInOrder(all);
  return all;
}

// The Text Outlines of a layer that are to be seen and that nothing moves, each
// with the keys that hold it as it is.
std::vector<Keyed> stillOnesOf(const PhLayer &layer, const PhTimeline &timeline,
                               const ComponentOf &componentOf) {
  std::vector<Keyed> all;
  if (!layer.getEnabledComponent<Text>())
    return all;
  for (TextOutline *outline : layer.getComponents<TextOutline>()) {
    if (!outline->isEnabled())
      continue;
    Keyed keyed{outline, {}, true};
    for (const PhTimelineTrack &track : timeline.tracks()) {
      if (!componentOf || componentOf(track.target) != outline)
        continue;
      for (const PhTimelineClip &clip : track.clips)
        for (const PhAnimationTrack &property : clip.animation.tracks()) {
          if (!isWhole(property))
            continue;
          const auto same = std::ranges::find(keyed.keys, property.path(),
                                              &PhAnimationTrack::path);
          if (!staysAsItIs(property) ||
              (same != keyed.keys.end() &&
               !isSame(numbersAt(*same, firstOf(*same)),
                       numbersAt(property, firstOf(property)))))
            keyed.isStill = false;
          else if (same == keyed.keys.end())
            keyed.keys.push_back(property);
        }
    }
    if (keyed.keys.empty() &&
        (outline->paint() == Shape::Fill::None ||
         (!isAside(*outline) && !(outline->lineWidth() > 0))))
      continue;
    if (keyed.isStill)
      all.push_back(std::move(keyed));
  }
  return all;
}

const PhAnimationTrack *keysOf(const Keyed &keyed, const char *path) {
  const auto it =
      std::ranges::find(keyed.keys, path, [](const PhAnimationTrack &each) {
        return std::string_view(each.path());
      });
  return it == keyed.keys.end() ? nullptr : &*it;
}

// Where a trim begins and ends.
using Span = std::pair<double, double>;
bool hasAny(const Span &span) {
  return std::abs(span.second - span.first) > 1e-4;
}
Span spanAt(const Keyed &trim, double time) {
  const auto at = [&](const char *path) {
    const PhAnimationTrack *keys = keysOf(trim, path);
    return keys ? keys->channels()[0].evaluate(time)
                : trim.component->getProperty(path).toDouble();
  };
  return {at("start"), at("end")};
}
// When the first key is, and the last, of where it begins and ends.
std::optional<Span> timesOf(const Keyed &trim) {
  std::optional<Span> times;
  if (dynamic_cast<const Trim *>(trim.component))
    for (const char *path : {"start", "end"})
      if (const PhAnimationTrack *keys = keysOf(trim, path)) {
        const Span its{firstOf(*keys).time, lastOf(*keys).time};
        times = times ? Span{std::min(times->first, its.first),
                             std::max(times->second, its.second)}
                      : its;
      }
  return times;
}
// Whether it comes or goes where there is nothing of the shape at one end.
std::optional<bool> comesByItself(const Keyed &keyed) {
  const auto times = timesOf(keyed);
  if (!times)
    return std::nullopt;
  const bool first = hasAny(spanAt(keyed, times->first));
  const bool last = hasAny(spanAt(keyed, times->second));
  return first == last ? std::nullopt : std::optional(last);
}
// What a trim leaves without the motion.
Span restOf(const Keyed &trim, bool comes) {
  const auto times = timesOf(trim);
  if (!times)
    return {0.0, 1.0};
  // One that comes and goes again leaves nothing at either end.
  const Span rest = spanAt(trim, comes ? times->second : times->first);
  return hasAny(rest) ? rest : Span{0.0, 1.0};
}

// Whether it comes to how the component is by itself with its last key, or
// starts from that; nothing where it is that with neither, or with both.
std::optional<bool> comesTo(const Keyed &keyed,
                            const PhAnimationTrack &property) {
  if (const auto comes = comesByItself(keyed))
    return comes;
  PhComponent &component = *keyed.component;
  if (goesAround(component, property))
    return std::nullopt;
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

// The gradient that something of one colour gets where another had this one:
// all of that colour, where that was of one too.
PhVariant givenFor(const PhVariant &gradient, const PhColor &color) {
  const auto was = PhGradient::fromPlain(gradient).value_or(PhGradient());
  const bool isOfOne =
      std::ranges::all_of(was.stops(), [&](const PhGradientStop &stop) {
        return stop.color == was.stops().front().color;
      });
  return PhVariant(std::make_shared<PhGradient>(
      isOfOne ? PhGradient({{0.0f, color}, {1.0f, color}})
              : PhGradientMotions::faded(was, color.a)));
}

struct Putting {
  PhTimeline &timeline;
  PhObject *owner;
  double playhead, at;
  double larger;     // the shorter side of the layer than that it was made for
  double largerText; // and its letters
  PhKeyEdits::Keys &placed;
  PhMotionSteps::Making &making;
  bool isOnlyShown;

  // What is given to the shape is not there to be changed as yet.
  const PhComponent *given = nullptr;

  // What the gradients of those that are keyed are to be.
  struct Gradient {
    Painted of;
    bool isKept = false;          // its own colour has keys, and it has none
    std::optional<PhColor> color; // of one that gets it
    double turns = 1.0; // how much farther it moves on to be as it was
  };
  std::vector<Gradient> gradients;
  // That of a property; null where it is of none, or none is known.
  const Gradient *gradientAt(const PhComponent &component,
                             const std::string &path) const {
    const auto it = std::ranges::find_if(gradients, [&](const Gradient &each) {
      return each.of.component == &component && each.of.isOfGradient(path);
    });
    return it == gradients.end() ? nullptr : &*it;
  }
  const Gradient *prepared(PhComponent &component, const Own &own,
                           const std::string &target, const std::string &path);

  void set(PhComponent &component, const std::string &path, PhVariant value) {
    if (&component == given)
      component.setProperty(path, value);
    else
      making.settings.push_back(
          {PhRef<PhObject>(&component), path, std::move(value)});
  }

  double largerFor(const PhObject &component) const {
    return dynamic_cast<const TextOutline *>(&component) ? largerText : larger;
  }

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

  // The keys for something that is `own` by itself, which this was as `rest`,
  // and so many times as `large`.
  std::vector<PhAnimationChannel> keysFor(const PhAnimationTrack &saved,
                                          Way way, const Numbers &rest,
                                          const Numbers &own,
                                          double large) const {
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
    // As many times that, or as much more or less.
    std::optional<double> times;
    if ((way == Way::Times || way == Way::Length) && !isNothing(own))
      times = ratioOf(own, rest);
    const double size = way == Way::Length ? large : 1.0;
    const bool isMore =
        way == Way::More ||
        (way == Way::Length && (isNothing(rest) || isNothing(own)));
    const double by = times.value_or(size);
    const size_t count = std::min({channels.size(), rest.size(), own.size()});
    for (size_t c = 0; c < count; ++c) {
      std::vector<PhKeyframe> keys = channels[c].keys();
      const double more = isMore && !times ? own[c] - rest[c] * by : 0.0;
      for (PhKeyframe &key : keys) {
        const bool isRest = isSame(numbersAt(saved, key), rest);
        key.value = more + key.value * by;
        key.inTangent *= by;
        key.outTangent *= by;
        if (isRest)
          key.value = own[c];
        else if (saved.path() == kCorners || saved.path() == "radius")
          key.value = std::max(key.value, 0.0);
      }
      channels[c].setKeys(std::move(keys));
    }
    return channels;
  }

  // What a trim leaves by itself.
  Span spanOf(PhComponent &trim, double time) const {
    const Span is{trim.getProperty("start").toDouble(),
                  trim.getProperty("end").toDouble()};
    const auto at = [&](const char *path, double otherwise) {
      const auto keyed = keyedAt(trim, path, time);
      return keyed ? keyed->toDouble() : otherwise;
    };
    for (const Span &span :
         {Span{at("start", is.first), at("end", is.second)}, is})
      if (hasAny(span))
        return span;
    return {0.0, 1.0};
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

  // A trim's keys are for `span`. `like` is the shadow or extrusion those were
  // for, as it was without them.
  bool key(PhComponent &component, const PhAnimationTrack &saved, bool comes,
           const Span &span = {0.0, 1.0}, PhComponent *like = nullptr) {
    const std::string &path = saved.path();
    const Way way = wayOf(sortOf(component), path, saved.typeName());
    auto *shape = path == kPath ? dynamic_cast<Shape *>(&component) : nullptr;
    const PhAnimationValueAdapter &adapter = adapterOf(saved.typeName());
    // Keys of a path say nothing as long as it is none.
    const auto now =
        shape && shape->kind() != Shape::Kind::Path
            ? std::nullopt
            : keyedAt(component, path, comes ? at + saved.endTime() : at);
    const Gradient *gradient = gradientAt(component, path);
    PhAnimationTrack parts = saved;
    if (way == Way::Part)
      change(parts, span.second - span.first, span.first);
    else if (gradient && path == gradient->of.offsetPath())
      change(parts, gradient->turns, 0.0);
    // What flows does so to the end there is here.
    auto flow = PhFlowingKeys::of(saved);
    if (flow) {
      if (gradient)
        flow->round *= gradient->turns;
      const auto way = PhFlowingKeys::wayFor(
          flow->round, timeline.effectiveDuration() - at - flow->begin, 0.0);
      std::vector<PhKeyframe> keys = parts.channels()[0].keys();
      flow->end = flow->begin + way.seconds;
      keys.back().time = flow->end;
      keys.back().value = keys[keys.size() - 2].value + way.by;
      parts.channel(0).setKeys(std::move(keys));
    }
    Numbers rest = numbersAt(parts, comes ? lastOf(parts) : firstOf(parts));
    // One that comes and goes again is nothing at either end.
    if (like && way == Way::Length && isNothing(rest))
      rest = adapter.numbersOf(like->getProperty(path));
    // The places of a gradient that is given to it are as they were.
    const bool isGiven = !now && gradient && gradient->color;
    Numbers own = now ? adapter.numbersOf(*now)
                  : isGiven
                      ? (adapter.isWhole()
                             ? adapter.numbersOf(givenFor(adapter.compose(rest),
                                                          *gradient->color))
                             : rest)
                  : shape ? numbersOf(shape->asPath())
                          : adapter.numbersOf(component.getProperty(path));
    // And so may this one be at the time.
    if (like && path == kAside && isNothing(own) && !isNothing(rest) &&
        isAside(component))
      if (const auto *text = static_cast<PhLayer *>(component.ownerNode())
                                 ->getComponent<Text>()) {
        const PhVector2f is = PhShadowMotions::restOf(
            timeline, owner, *text, static_cast<TextOutline &>(component));
        own = {is.x(), is.y()};
      }
    const auto made =
        way == Way::Part ? parts.channels()
                         : keysFor(parts, way, rest, own, largerFor(component));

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
    if (flow)
      PhFlowingKeys::note(property, begin + flow->begin * scale,
                          begin + flow->end * scale, flow->round);
    clip.reachTo(begin + parts.endTime() * scale);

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
      set(component, "shape", like.getProperty("shape"));
      if (isOnlyShown)
        set(component, path, adapter.compose(own));
    }
    if (!isOnlyShown)
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, playhead))
        set(component, path, std::move(*value));
    return true;
  }

  // Has a text that has none get the outline of another.
  void outline(Text &text, const Text &like) {
    if (!lacksOutline(text) ||
        PhMotionSteps::isKeyed(timeline, owner, text, "outlineWidth"))
      return;
    for (const PhPropertyInfo &each : text.typeInfo()->properties()) {
      const std::string &path = each.name();
      if (!isOfOutline(path) || text.isPropertyLocked(path) ||
          PhMotionSteps::isKeyed(timeline, owner, text, path))
        continue;
      making.set(text, path,
                 path == "outlineWidth" ? PhVariant(static_cast<float>(
                                              like.outlineWidth() * largerText))
                                        : like.getProperty(path));
    }
  }

  // All of a modifier, which is there or is given to the layer.
  bool key(PhLayer &layer, const Own &own, const Own::Modifier &modifier);
};

// Which of `own` the Text Outlines of a layer go by, each in its turn: by that
// of its number among those of its style that a text gets, where there is any,
// and all others by the lines there are; the last one where there are fewer.
class OutlineTargets {
public:
  explicit OutlineTargets(const Own &own) {
    for (const Own::Modifier &modifier : own.modifiers)
      if (const auto its = outlineOf(modifier))
        _given[its->style()].push_back(modifier.target);
    for (const PhTimelineTrack &track : own.keys.tracks()) {
      if (!track.target.starts_with("outline ") ||
          std::ranges::find(_others, track.target) != _others.end())
        continue;
      const auto its = outlineOf(own, track.target);
      if (!its || !isAside(*its))
        _others.push_back(track.target);
    }
  }
  // Empty for none.
  std::string next(const TextOutline &outline) {
    const auto its = _given.find(outline.style());
    const auto &all = its != _given.end() ? its->second : _others;
    size_t &number =
        its != _given.end() ? _numbers[outline.style()] : _otherNumber;
    return all.empty() ? std::string()
                       : all[std::min(number++, all.size() - 1)];
  }

private:
  std::map<TextOutline::Style, std::vector<std::string>> _given;
  std::map<TextOutline::Style, size_t> _numbers;
  std::vector<std::string> _others;
  size_t _otherNumber = 0;
};

// What there is of `own` for each component of a layer; of a line when that
// `hasLine`.
template <typename HasLine, typename F>
void eachFor(const Own &own, const PhLayer &layer, HasLine &&hasLine, F &&f) {
  std::map<std::string_view, size_t> numbers;
  OutlineTargets outlines(own);
  for (PhLayerComponent *component : layer.allComponents()) {
    const char *sort =
        component && component->isEnabled() ? sortOf(*component) : nullptr;
    if (!sort || dynamic_cast<const Modifier *>(component))
      continue;
    const auto *outline = dynamic_cast<const TextOutline *>(component);
    size_t number = outline ? 0 : numbers[sort]++;
    std::string target = outline ? outlines.next(*outline) : std::string();
    if (component->isLockedInHierarchy() || (outline && target.empty()))
      continue;
    // That of its number, or the last one there is.
    const auto has = [&](size_t i) {
      const std::string target = targetOf(sort, i);
      return std::ranges::any_of(
          own.keys.tracks(),
          [&](const PhTimelineTrack &track) { return track.target == target; });
    };
    while (number > 0 && !has(number))
      --number;
    if (!outline)
      target = targetOf(sort, number);
    const auto like = filledAs(own, target);
    for (const PhTimelineTrack &track : own.keys.tracks())
      if (track.target == target)
        for (const PhTimelineClip &clip : track.clips)
          for (const PhAnimationTrack &property : clip.animation.tracks())
            if (shows(*component, property, like.get()) &&
                (!isOfLine(*component, property.path()) || hasLine(*component)))
              f(*component, target, property, track.name == kComes);
  }
}

const Putting::Gradient *Putting::prepared(PhComponent &component,
                                           const Own &own,
                                           const std::string &target,
                                           const std::string &path) {
  if (const Gradient *made = gradientAt(component, path))
    return made;
  const auto painted = paintedAt(component, path);
  if (!painted || !painted->isOfGradient(path))
    return nullptr;
  Gradient &gradient = gradients.emplace_back(*painted);
  const auto like = filledAs(own, target);
  const auto its = gradientOf(like.get(), *painted);
  if (!its)
    return &gradient;
  const auto keys = [&](std::string_view path) {
    return std::ranges::any_of(
        own.keys.tracks(), [&](const PhTimelineTrack &track) {
          return track.target == target &&
                 std::ranges::any_of(
                     track.clips, [&](const PhTimelineClip &clip) {
                       return clip.animation.findTrack(std::string(path));
                     });
        });
  };
  if (!painted->hasGradient()) {
    if (keyedAt(component, painted->colorPath, at)) {
      gradient.isKept = true;
      PH_LOG_WARN("{}: its colour has keys, which a gradient would not go by",
                  component.ownerNode()->name());
      return &gradient;
    }
    const auto color =
        component.getProperty(painted->colorPath).getAs<PhColor>();
    gradient.color = color ? *color : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    for (const PhPropertyInfo &each : component.typeInfo()->properties())
      if (each.name() == painted->fillPath ||
          (painted->isOfGradient(each.name()) &&
           each.name() != painted->gradientPath))
        set(component, each.name(), like->getProperty(each.name()));
    set(component, painted->gradientPath,
        givenFor(like->getProperty(painted->gradientPath), *gradient.color));
    return &gradient;
  }
  // What flows goes around as often there, and without an edge.
  const double round = its->round();
  if (!keys(painted->offsetPath()) || !(round > 0.0))
    return &gradient;
  Painted flowing = *painted;
  if (!(flowing.round() > 0.0)) {
    const auto now = keyedAt(component, painted->gradientPath, at);
    const auto colors = PhGradient::fromPlain(
        now ? *now : component.getProperty(painted->gradientPath));
    flowing.spread = PhGradientMotions::spreadToFlow(
        colors.value_or(PhGradient()), now || keys(painted->gradientPath));
    set(component, painted->spreadPath(),
        PhVariant(static_cast<int64_t>(flowing.spread)));
  }
  gradient.turns = flowing.round() / round;
  return &gradient;
}

// The one of a layer that is that of `own`; null where there is none.
PhLayerComponent *modifierOf(const PhLayer &layer, const Own &own,
                             const Own::Modifier &modifier) {
  if (const auto its = outlineOf(modifier)) {
    // That of its number among those of its style.
    size_t number = 0;
    for (const Own::Modifier &each : own.modifiers) {
      if (&each == &modifier)
        break;
      const auto other = outlineOf(each);
      number += other && other->style() == its->style() ? 1 : 0;
    }
    for (TextOutline *each : layer.getComponents<TextOutline>())
      if (each->isEnabled() && each->style() == its->style() && number-- == 0)
        return each;
    return nullptr;
  }
  std::map<std::string, size_t> numbers;
  for (PhLayerComponent *component : layer.allComponents())
    if (component && component->isEnabled() &&
        dynamic_cast<const Modifier *>(component))
      if (const char *sort = sortOf(*component);
          sort && targetOf(sort, numbers[sort]++) == modifier.target)
        return component;
  return nullptr;
}
// One for a layer that has none; null where its shape is to stay as it is.
std::shared_ptr<PhLayerComponent> givenTo(const PhLayer &layer,
                                          const Own::Modifier &modifier) {
  auto made = madeOf(modifier);
  const PhLayerComponent *on =
      dynamic_cast<const TextOutline *>(made.get())
          ? static_cast<PhLayerComponent *>(layer.getEnabledComponent<Text>())
          : layer.getEnabledComponent<Shape>();
  return on && !on->isLocked() ? made : nullptr;
}
// Where it goes among the components: a Text Outline after the one it was
// after, and a shadow under all it is cast by.
size_t placeFor(const PhLayer &layer, const Own &own,
                const Own::Modifier &modifier) {
  const auto outline = outlineOf(modifier);
  if (!outline)
    return SIZE_MAX;
  const auto components = layer.nodeComponents();
  const auto isShadow = [](const PhComponent *each) {
    const auto *outline = dynamic_cast<const TextOutline *>(each);
    return outline && outline->style() == TextOutline::Style::Shadow;
  };
  const auto at = [&](const Own::Modifier &other) -> std::optional<size_t> {
    const PhLayerComponent *its =
        outlineOf(other) ? modifierOf(layer, own, other) : nullptr;
    const auto it = std::ranges::find(components, its);
    return its && it != components.end()
               ? std::optional(static_cast<size_t>(it - components.begin()))
               : std::nullopt;
  };
  const auto self = static_cast<size_t>(&modifier - own.modifiers.data());
  std::optional<size_t> place;
  for (size_t i = self; i > 0 && !place; --i)
    if (const auto before = at(own.modifiers[i - 1]))
      place = *before + 1;
  for (size_t i = self + 1; i < own.modifiers.size() && !place; ++i)
    place = at(own.modifiers[i]);
  if (isShadow(outline.get())) {
    for (size_t i = place.value_or(components.size()); i < components.size();
         ++i)
      if (dynamic_cast<const TextOutline *>(components[i]) &&
          !isShadow(components[i]))
        place = i + 1;
  } else if (!place) {
    const auto shadow = std::ranges::find_if(components, isShadow);
    if (shadow != components.end())
      place = static_cast<size_t>(shadow - components.begin());
  }
  return place.value_or(SIZE_MAX);
}
// The keys of `own` for one, that show on it.
template <typename F>
void eachKeyed(const Own &own, const Own::Modifier &modifier,
               PhComponent &component, F &&f) {
  for (const PhTimelineTrack &track : own.keys.tracks())
    if (track.target == modifier.target)
      for (const PhTimelineClip &clip : track.clips)
        for (const PhAnimationTrack &property : clip.animation.tracks())
          if (shows(component, property))
            f(property, track.name == kComes);
}

bool Putting::key(PhLayer &layer, const Own &own,
                  const Own::Modifier &modifier) {
  PhLayerComponent *component = modifierOf(layer, own, modifier);
  // A Text Outline that is there has its keys as what else there is has.
  if (component && (component->isLockedInHierarchy() ||
                    dynamic_cast<const TextOutline *>(component)))
    return true;
  std::shared_ptr<PhLayerComponent> made;
  if (!component) {
    made = givenTo(layer, modifier);
    const bool isStill =
        dynamic_cast<const TextOutline *>(made.get()) &&
        std::ranges::find(own.keys.tracks(), modifier.target,
                          &PhTimelineTrack::target) == own.keys.tracks().end();
    std::string first;
    if (made)
      eachKeyed(own, modifier, *made,
                [&](const PhAnimationTrack &property, bool) {
                  first = property.path();
                });
    if (first.empty() && !isStill)
      return true;
    // Its lengths are for a layer of that size.
    for (const PhPropertyInfo &each : made->typeInfo()->properties())
      if (const auto keyable = PhKeyables::keyableAt(*made, each.name());
          keyable &&
          wayOf(sortOf(*made), each.name(), keyable->first) == Way::Length) {
        const PhAnimationValueAdapter &adapter = adapterOf(keyable->first);
        Numbers numbers = adapter.numbersOf(keyable->second);
        for (double &number : numbers)
          number *= largerFor(*made);
        made->setProperty(each.name(), adapter.compose(numbers));
      }
    const size_t place = placeFor(layer, own, modifier);
    if (isStill)
      return making.add(layer, made, place);
    if (making.add(timeline, owner, layer, made, first, place) < 0)
      return false;
    component = made.get();
  }
  given = made.get();
  const auto like = outlineOf(modifier);
  // As it is before any of these keys are there.
  std::optional<Span> span;
  bool isReached = true;
  eachKeyed(own, modifier, *component,
            [&](const PhAnimationTrack &property, bool comes) {
              if (!span && dynamic_cast<Trim *>(component))
                span = spanOf(*component, comes ? at + property.endTime() : at);
              isReached = key(*component, property, comes,
                              span.value_or(Span{0.0, 1.0}), like.get()) &&
                          isReached;
            });
  given = nullptr;
  return isReached;
}

bool hasWidth(const PhObject &component) {
  // A shadow of a text may be no wider than what is over it.
  return isAside(component) ||
         component.getProperty("lineWidth").toDouble() > 0.0;
}

// The one that has a text, or else those under it.
void collectTexts(PhLayer &layer, std::vector<PhLayer *> &found) {
  if (layer.getEnabledComponent<Text>()) {
    if (std::ranges::find(found, &layer) == found.end())
      found.push_back(&layer);
    return;
  }
  for (PhLayer *child : layer.children())
    if (child && child->isActive())
      collectTexts(*child, found);
}

// How much more of it comes to how the shape is than starts from that.
int sidesOf(const std::vector<Keyed> &all) {
  int comes = 0;
  for (const Keyed &keyed : all)
    for (const PhAnimationTrack &property : keyed.keys)
      if (const auto to = comesTo(keyed, property))
        comes += *to ? 1 : -1;
  return comes;
}

// How far a shadow or an extrusion is aside, or how wide it is, where that
// comes and goes again: by itself, or else what its keys have at most.
PhVariant mostOf(PhComponent &component, const PhAnimationTrack &property) {
  const PhAnimationValueAdapter &adapter = adapterOf(property.typeName());
  Numbers most;
  double size = 0.0;
  const auto add = [&](const Numbers &numbers) {
    double sum = 0.0;
    for (const double number : numbers)
      sum += number * number;
    if (most.empty() || sum > size) {
      most = numbers;
      size = sum;
    }
  };
  if (PhPreviewValues::holds(component, property.path()))
    add(adapter.numbersOf(PhPreviewValues::own(component, property.path())));
  if (most.empty() || isNothing(most))
    for (const PhAnimationChannel &channel : property.channels())
      for (const PhKeyframe &key : channel.keys())
        add(numbersAt(property, key));
  return adapter.compose(most);
}

// The modifier with what is keyed of it as it is without the motion.
PhArchive savedOf(const Keyed &keyed, const std::vector<bool> &comes) {
  PhComponent &component = *keyed.component;
  PhTypeInfo *type = component.typeInfo();
  const auto withoutSelf = [](PhArchive archive) {
    for (const char *of : {"id", "name", "enabled", "locked"})
      archive.remove(of);
    return archive;
  };
  const PhArchive saved =
      withoutSelf(PhReflectionArchive::save(&component, type));
  const Own::Modifier as{targetOf(sortOf(component), 0), saved};
  const auto rest = madeOf(as);
  if (!rest)
    return saved;
  // Not as other keys of it show it at the moment.
  for (const PhPropertyInfo &each : type->properties())
    if (!each.isReadOnly() && PhPreviewValues::holds(component, each.name()))
      rest->setProperty(each.name(),
                        PhPreviewValues::own(component, each.name()));
  for (size_t i = 0; i < keyed.keys.size(); ++i) {
    const PhAnimationTrack &property = keyed.keys[i];
    const PhKeyframe &key = comes[i] ? lastOf(property) : firstOf(property);
    const bool isGone = dynamic_cast<const TextOutline *>(&component) &&
                        wayOf(sortOf(component), property.path(),
                              property.typeName()) == Way::Length &&
                        isNothing(numbersAt(property, key));
    rest->setProperty(property.path(), isGone ? mostOf(component, property)
                                              : property.sample(key.time));
  }
  if (timesOf(keyed)) {
    const auto it =
        std::ranges::find_if(keyed.keys, [](const PhAnimationTrack &property) {
          return property.path() == "start" || property.path() == "end";
        });
    const Span span =
        restOf(keyed, comes[static_cast<size_t>(it - keyed.keys.begin())]);
    rest->setProperty("start", PhVariant(static_cast<float>(span.first)));
    rest->setProperty("end", PhVariant(static_cast<float>(span.second)));
  }
  return withoutSelf(PhReflectionArchive::save(rest.get(), type));
}

} // namespace

bool isLook(PhObject &object, const std::string &path) {
  if (!sortOf(object) || PhShapeMotions::isDrawing(object, path))
    return false;
  // What else there is of a text is what it says, and how that is set.
  if (dynamic_cast<const Text *>(&object) && path != "color" &&
      path != "outlineColor" && !isOfGradient(path))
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
      if (!comesByItself(keyed) && !goesAround(*keyed.component, property) &&
          !isSame(numbersAt(property, firstOf(property)),
                  numbersAt(property, lastOf(property))))
        side.isKnown = false;
  return side;
}

std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, std::optional<bool> comes,
                        const ComponentOf &componentOf,
                        const PhLayer *outlined) {
  auto all = keyedIn(PhKeyEdits::copy(timeline, keys), componentOf);
  if (outlined) {
    std::ranges::move(stillOnesOf(*outlined, timeline, componentOf),
                      std::back_inserter(all));
    putInOrder(all);
  }
  const auto outline = outlined ? likeOutlineOf(*outlined) : nullptr;
  if (all.empty() && !outline)
    return std::nullopt;
  Own own;
  const auto &layer =
      outlined ? *outlined
               : *static_cast<PhLayer *>(all[0].component->ownerNode());
  own.side = sideOf(layer);
  if (const auto *text = layer.getComponent<Text>())
    own.fontSize = text->fontSize();
  own.after = std::numeric_limits<double>::infinity();
  for (const Keyed &keyed : all)
    for (const PhAnimationTrack &property : keyed.keys)
      if (!keyed.isStill)
        own.after = std::min(own.after, firstOf(property).time);
  if (!std::isfinite(own.after))
    own.after = 0.0;

  const bool likely = sidesOf(all) > 0;
  std::map<std::string, size_t> numbers;
  for (const Keyed &keyed : all) {
    const char *sort = sortOf(*keyed.component);
    const std::string target = targetOf(sort, numbers[sort]++);
    if (keyed.isStill) {
      own.modifiers.push_back(
          {target,
           savedOf(keyed, std::vector<bool>(keyed.keys.size(), false))});
      continue;
    }
    std::vector<bool> sides;
    for (const PhAnimationTrack &property : keyed.keys) {
      const auto itself = comesByItself(keyed);
      sides.push_back(itself                        ? *itself
                      : PhFlowingKeys::of(property) ? false
                      : comes ? *comes
                              : comesTo(keyed, property).value_or(likely));
    }
    const bool isModifier = dynamic_cast<const Modifier *>(keyed.component);
    if (isModifier || isAside(*keyed.component) ||
        (outlined && dynamic_cast<const TextOutline *>(keyed.component)))
      own.modifiers.push_back({target, savedOf(keyed, sides)});
    if (outline && keyed.component == layer.getEnabledComponent<Text>())
      for (size_t i = 0; i < keyed.keys.size(); ++i)
        if (const PhAnimationTrack &each = keyed.keys[i];
            isOfOutline(each.path()))
          outline->setProperty(
              each.path(),
              each.sample((sides[i] ? lastOf(each) : firstOf(each)).time));
    if (auto paint = isModifier ? std::nullopt : paintFrom(keyed, target))
      own.paints.push_back(std::move(*paint));
    for (const bool side : {true, false}) {
      std::vector<PhAnimationTrack> of;
      for (size_t i = 0; i < keyed.keys.size(); ++i) {
        if (sides[i] != side)
          continue;
        PhAnimationTrack moved = keyed.keys[i];
        if (wayOf(sort, moved.path(), moved.typeName()) == Way::Part) {
          const Span rest = restOf(keyed, side);
          const double by = 1.0 / (rest.second - rest.first);
          change(moved, by, -rest.first * by);
        }
        for (size_t c = 0; c < moved.channels().size(); ++c) {
          std::vector<PhKeyframe> each = moved.channels()[c].keys();
          for (PhKeyframe &key : each)
            key.time = std::max(0.0, key.time - own.after);
          moved.channel(c).setKeys(std::move(each));
        }
        const auto flow = PhFlowingKeys::of(keyed.keys[i]);
        sayHow(moved);
        if (flow)
          PhFlowingKeys::note(moved, flow->begin - own.after,
                              flow->end - own.after, flow->round);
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
  if (outline)
    own.outline = savedOutline(*outline);
  return own;
}

bool hasOutlines(const PhTimeline &timeline, const PhKeyEdits::Keys &keys,
                 const ComponentOf &componentOf, const PhLayer &layer) {
  return likeOutlineOf(layer) ||
         !stillOnesOf(layer, timeline, componentOf).empty() ||
         std::ranges::any_of(
             keyedIn(PhKeyEdits::copy(timeline, keys), componentOf),
             [](const Keyed &keyed) {
               return dynamic_cast<const TextOutline *>(keyed.component) &&
                      !isAside(*keyed.component);
             });
}

std::vector<PhLayer *> layersFor(const Own &own, PhObject &object) {
  const auto isText = [](const PhTimelineTrack &track) {
    return track.target.starts_with("text ") ||
           track.target.starts_with("outline ");
  };
  const auto isOfText = [](const Own::Modifier &modifier) {
    return modifier.target.starts_with("outline ");
  };
  std::vector<PhLayer *> layers;
  if (!std::ranges::all_of(own.keys.tracks(), isText))
    layers = PhShapeMotions::shapesOf(object);
  if (own.outline.isObject() ||
      std::ranges::any_of(own.keys.tracks(), isText) ||
      std::ranges::any_of(own.modifiers, isOfText))
    if (auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object)))
      collectTexts(*layer, layers);
  return layers;
}

bool takes(const Own &own, PhObject &object) {
  bool any = false;
  const auto outline = outlinedAs(own);
  for (const PhLayer *layer : layersFor(own, object)) {
    // Its keys are for one it gets.
    if (const auto *text = layer->getEnabledComponent<Text>();
        outline && text && lacksOutline(*text))
      for (const PhTimelineTrack &track : own.keys.tracks())
        if (track.target.starts_with("text "))
          for (const PhTimelineClip &clip : track.clips)
            any =
                any || std::ranges::any_of(clip.animation.tracks(), isOfOutline,
                                           &PhAnimationTrack::path);
    eachFor(own, *layer, hasWidth,
            [&](auto &, const auto &, const auto &, bool) { any = true; });
    for (const Own::Modifier &modifier : own.modifiers) {
      PhLayerComponent *component = modifierOf(*layer, own, modifier);
      const auto made = component ? nullptr : givenTo(*layer, modifier);
      if (component ? !component->isLockedInHierarchy() : made != nullptr)
        eachKeyed(own, modifier, component ? *component : *made,
                  [&](const auto &, bool) { any = true; });
    }
  }
  return any;
}

bool hasAll(const Own &own, PhObject &object) {
  const auto layers = layersFor(own, object);
  const auto outline = outlinedAs(own);
  return !layers.empty() &&
         std::ranges::all_of(layers, [&](const PhLayer *layer) {
           const auto *text = layer->getEnabledComponent<Text>();
           return !(outline && text && lacksOutline(*text)) &&
                  std::ranges::all_of(
                      own.modifiers, [&](const Own::Modifier &modifier) {
                        return modifierOf(*layer, own, modifier) != nullptr;
                      });
         });
}

void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &own, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, PhMotionSteps::Making &making) {
  const auto putOn = [&](PhLayer &layer, double after) {
    const double side = sideOf(layer);
    const double larger =
        own.side > 1e-3 && side > 1e-3 ? side / own.side : 1.0;
    const auto *text = layer.getComponent<Text>();
    Putting putting{timeline,
                    owner,
                    time,
                    time + own.after + after,
                    larger,
                    text && text->fontSize() > 0 && own.fontSize > 1e-3
                        ? text->fontSize() / own.fontSize
                        : larger,
                    placed,
                    making,
                    PhTimelineOwner::canPreview(owner)};
    if (const auto outline = outlinedAs(own))
      if (auto *its = layer.getEnabledComponent<Text>())
        putting.outline(*its, *outline);
    bool isReached = true;
    // Or it is given one by what else the motion does.
    const auto hasLine = [&](PhObject &component) {
      return hasWidth(component) ||
             putting.keyedAt(component, "lineWidth", time).has_value();
    };
    eachFor(own, layer, hasLine,
            [&](PhComponent &component, const std::string &target,
                const PhAnimationTrack &property, bool comes) {
              if (const auto *gradient =
                      putting.prepared(component, own, target, property.path());
                  gradient && gradient->isKept)
                return;
              const auto like = outlineOf(own, target);
              isReached = putting.key(component, property, comes, {0.0, 1.0},
                                      like.get()) &&
                          isReached;
            });
    for (const Own::Modifier &modifier : own.modifiers)
      isReached = putting.key(layer, own, modifier) && isReached;
    if (!isReached)
      PH_LOG_WARN("{}: the animation clip does not reach all of its Shape",
                  layer.name());
  };
  PhShapeMotions::eachOf(object, layersFor(own, object), done, putOn);
  PhFlowingKeys::fit(timeline, &placed);
}

} // namespace PhShapeLooks
