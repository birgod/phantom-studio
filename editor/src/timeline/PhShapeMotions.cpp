#include "timeline/PhShapeMotions.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <core/PhLog.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

namespace PhShapeMotions {

namespace {

using enum PhTweenEasing;
using Shape = PhShapeLayerComponent;
using Steps = std::vector<PhMotionPresets::Step>;

// Of the seconds a motion takes: when a fill that comes in begins to, and when
// one that goes out is gone.
constexpr double kFillComes = 0.6;
constexpr double kFillGoes = 0.5;
// When a line that is only there for the motion is as wide as it gets.
constexpr double kLineIsThere = 0.3;
// What is too short to be seen.
constexpr double kInstant = 1e-3;
// The shapes under one object begin so many seconds after one another, and the
// last of them no later than this.
constexpr double kAfter = 0.08;
constexpr double kLatest = 1.2;
// More than this are no picture anybody draws, and each gets a track.
constexpr size_t kMostShapes = 300;

constexpr const char *kLine = "line";
constexpr const char *kFill = "fill";
constexpr const char *kStart = "lineStart";
constexpr const char *kEnd = "lineEnd";
constexpr const char *kWidth = "lineWidth";
constexpr const char *kOpacity = "fillOpacity";

const std::vector<Motion> &motions() {
  static const std::vector<Motion> all = {
      {.id = "drawOn",
       .name = "Draw On",
       .kind = Kind::In,
       .seconds = 1.2,
       .easing = EaseOutCubic,
       .start = {0.0, 0.0},
       .end = {0.0, 1.0}},
      {.id = "drawOnMiddle",
       .name = "Draw On from the Middle",
       .kind = Kind::In,
       .seconds = 1.2,
       .easing = EaseOutCubic,
       .start = {0.5, 0.0},
       .end = {0.5, 1.0}},
      {.id = "drawOff",
       .name = "Draw Off",
       .kind = Kind::Out,
       .seconds = 1.0,
       .easing = EaseInCubic,
       .start = {0.0, 1.0},
       .end = {1.0, 1.0}},
      {.id = "drawBack",
       .name = "Draw Back",
       .kind = Kind::Out,
       .seconds = 1.0,
       .easing = EaseInCubic,
       .start = {0.0, 0.0},
       .end = {1.0, 0.0}},
      {.id = "drawOffMiddle",
       .name = "Draw Off to the Middle",
       .kind = Kind::Out,
       .seconds = 1.0,
       .easing = EaseInCubic,
       .start = {0.0, 0.5},
       .end = {1.0, 0.5}},
  };
  return all;
}

// Of a fill, all in one.
PhColor colorOf(const auto &fill) {
  return fill.hasGradient() ? fill.fillGradient().color(0.5f)
                            : fill.fillColor();
}

// The Shape of a layer, or one of the fills and lines beside it.
struct Part {
  PhLayerComponent *component;
  bool isFill, isLine; // whether it can be one
  PhColor color;       // of the fill
};

std::vector<Part> partsOf(const PhLayer &layer) {
  std::vector<Part> parts;
  const auto *own = layer.getEnabledComponent<Shape>();
  if (!own)
    return parts;
  // An open path has no inside.
  const bool hasInside = own->kind() != Shape::Kind::Path || own->closed();
  for (PhLayerComponent *component : layer.allComponents()) {
    if (!component || !component->isEnabled())
      continue;
    if (component == own)
      parts.push_back({component, hasInside && own->fill() != Shape::Fill::None,
                       true, colorOf(*own)});
    else if (const auto *fill =
                 dynamic_cast<PhShapeFillLayerComponent *>(component))
      parts.push_back({component,
                       hasInside && fill->fill() != Shape::Fill::None, false,
                       colorOf(*fill)});
    else if (const auto *line =
                 dynamic_cast<PhShapeLineLayerComponent *>(component))
      parts.push_back(
          {component, false, line->paint() != Shape::Fill::None, {}});
  }
  return parts;
}

void collect(PhLayer &layer, std::vector<PhLayer *> &shapes) {
  for (PhLayer *child : layer.children()) {
    // What a prefab shows is made anew, and nothing added to it stays.
    if (!child || !child->isActive() || child->hasFlag(PhNodeFlag::OfPrefab))
      continue;
    if (hasAnyToDraw(*child))
      shapes.push_back(child);
    collect(*child, shapes);
  }
}

// A line one can see being drawn, in pixels of the layer.
double usualWidth(const PhLayer &layer) {
  double pixels = 3.0;
  for (const PhLayer *above = &layer; above; above = above->parent())
    if (above->getComponent<PhCanvasLayerComponent>()) {
      const PhVector2f &size = above->size();
      pixels = std::max(std::min(size.x(), size.y()) / 360.0, 1.0);
      break;
    }
  // As wide on each, however large that is shown; one that is popping in is of
  // no size as yet.
  const PhMatrix4f world = layer.worldMatrix();
  const double scale = std::sqrt(std::abs(
      static_cast<double>(world(0, 0)) * static_cast<double>(world(1, 1)) -
      static_cast<double>(world(0, 1)) * static_cast<double>(world(1, 0))));
  const double width = scale > 1e-3 ? pixels / scale : pixels;
  return std::max(std::round(width * 10.0) / 10.0, 0.1);
}

// ── One layer ────────────────────────────────────────────────────────────────

// The keys of one path of a component, over all the clips of its track.
struct Keyed {
  int track = -1;
  std::vector<std::pair<double, double>> keys; // times on the timeline, values

  // Whether it is on its way from one value to another, or begins to be.
  bool isUnderWay(double time) const {
    for (size_t i = 1; i < keys.size(); ++i)
      if (keys[i - 1].first < time + 1e-6 && keys[i].first > time + 1e-6)
        return keys[i - 1].second != keys[i].second;
    return false;
  }
};

// Of a line that is only there for the motion.
Steps widthSteps(double width, bool comes) {
  if (comes)
    return {{0.0, width, Linear}, {kFillComes, width, EaseOutQuad}, {1.0, 0.0}};
  return {
      {0.0, 0.0, EaseOutQuad}, {kLineIsThere, width, EaseInCubic}, {1.0, 0.0}};
}
Steps opacitySteps(double opacity, bool comes) {
  if (comes)
    return {{0.0, 0.0, Linear}, {kFillComes, 0.0, EaseOutQuad}, {1.0, opacity}};
  return {{0.0, opacity, EaseInQuad}, {kFillGoes, 0.0}};
}

// The lines or the fills of one somebody made.
std::vector<const PhTimelineTrack *> tracksOf(const Own &own,
                                              const char *target) {
  std::vector<const PhTimelineTrack *> tracks;
  for (const PhTimelineTrack &track : own.keys.tracks())
    if (track.target == target && !track.clips.empty())
      tracks.push_back(&track);
  return tracks;
}
// That of number `i`, or the last one there is.
const PhAnimationClip &nthOf(const std::vector<const PhTimelineTrack *> &tracks,
                             size_t i) {
  return tracks[std::min(i, tracks.size() - 1)]->clips[0].animation;
}
const PhAnimationTrack *keysIn(const PhAnimationClip &animation,
                               const char *path) {
  const PhAnimationTrack *property = animation.findTrack(path);
  return property && property->channels().size() == 1 &&
                 !property->channels()[0].empty()
             ? property
             : nullptr;
}

// Either one of those there are, or one that somebody made.
struct Drawing {
  PhTimeline &timeline;
  PhObject *owner;
  const Motion *motion;
  const Own *own;
  Kind kind;
  double seconds;
  double playhead, at;
  PhKeyEdits::Keys &placed;
  std::vector<PhScenePropertyEdit> &settings;
  bool isOnlyShown;

  Keyed keyed(PhObject &component, const std::string &path) const {
    Keyed all;
    // Looking for it makes one where there is none.
    std::optional<PhTimeline> looked;
    if (PhTimelineOwner::isTimeline(owner))
      all.track = PhTimelineOwner::trackOf(timeline, component, path);
    else
      all.track = PhTimelineOwner::trackFor(looked.emplace(timeline), owner,
                                            component, path);
    const auto &tracks = timeline.tracks();
    if (all.track < 0 || all.track >= std::ssize(tracks))
      return {};
    for (const PhTimelineClip &clip :
         tracks[static_cast<size_t>(all.track)].clips) {
      const PhAnimationTrack *property = clip.animation.findTrack(path);
      if (!property || property->channels().empty())
        continue;
      const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
      for (const PhKeyframe &key : property->channels()[0].keys())
        all.keys.emplace_back(clip.start + (key.time - clip.from) / scale,
                              key.value);
    }
    std::ranges::stable_sort(all.keys, {}, &std::pair<double, double>::first);
    return all;
  }

  // How it is when no motion has it.
  double restOf(PhObject &component, const std::string &path) const {
    const Keyed now = keyed(component, path);
    if (now.keys.empty())
      return component.getProperty(path).toDouble();
    if (const auto value =
            PhMotionSteps::valueAt(timeline, now.track, path, at))
      return PhMotionPresets::restOf(timeline, now.track, path, at,
                                     value->toDouble());
    const auto &[first, value] = now.keys.front();
    return PhMotionPresets::restOf(timeline, now.track, path, first, value);
  }
  // A line that is only there while it is drawn is of no width after that.
  double widthOf(PhObject &component) const {
    const Keyed now = keyed(component, kWidth);
    if (!now.keys.empty() && now.keys.back().second <= 0.0)
      return 0.0;
    return restOf(component, kWidth);
  }

  bool key(PhObject &component, const std::string &path, Kind kind, Steps steps,
           const std::vector<PhAnimationTrack> &all = {}) {
    const double seconds =
        all.empty() ? this->seconds : all[0].channels()[0].endTime();
    const int track =
        PhTimelineOwner::trackFor(timeline, owner, component, path);
    if (track < 0)
      return false;
    // One whose turn is yet to come waits as it begins.
    if (at > playhead) {
      auto tracks = timeline.tracks();
      tracks[static_cast<size_t>(track)].clipToKeyAt(playhead);
      timeline.setTracks(std::move(tracks));
    }
    PhMotionPresets::Subject subject;
    subject.progress = {path, "float", {steps.front().amount}};
    auto keys = PhMotionPresets::put(
        timeline, track, at,
        {"",
         "",
         kind,
         seconds,
         {{PhMotionPresets::Of::Progress, std::move(steps)}}},
        subject);
    if (!all.empty() && keys.size() > 1)
      keys = PhMotionSteps::fill(timeline, keys, path, seconds, all);
    placed.insert(placed.end(), keys.begin(), keys.end());
    if (!isOnlyShown)
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, playhead))
        settings.push_back(
            {PhRef<PhObject>(&component), path, std::move(*value)});
    return !keys.empty();
  }

  // The keys of one that somebody made, `by` as much and `more`.
  bool key(PhObject &component, const PhAnimationTrack &saved, double by,
           double more = 0.0) {
    std::vector<PhKeyframe> keys = saved.channels()[0].keys();
    for (PhKeyframe &key : keys) {
      key.value = more + key.value * by;
      key.inTangent *= by;
      key.outTangent *= by;
    }
    if (!(keys.back().time > kInstant))
      return key(component, saved.path(), Kind::In, {{0.0, keys[0].value}});
    const Steps ends{{0.0, keys.front().value}, {1.0, keys.back().value}};
    PhAnimationTrack all(saved.path(), saved.typeName());
    all.channel(0).setKeys(std::move(keys));
    return key(component, saved.path(), kind, ends, {all});
  }

  // It stays as it is, but where another motion had it or has it now.
  void stay(PhObject &component, const char *path, double rest) {
    const Keyed keys = keyed(component, path);
    const auto now = PhMotionSteps::valueAt(timeline, keys.track, path, at);
    if ((now && std::abs(now->toDouble() - rest) > 1e-4) || keys.isUnderWay(at))
      key(component, path, Kind::In, {{0.0, rest}});
  }

  void keyLine(PhObject &component, const PhAnimationClip &saved) {
    const double start = restOf(component, kStart);
    const double end = restOf(component, kEnd);
    const auto *starts = keysIn(saved, kStart), *ends = keysIn(saved, kEnd);
    if (!starts && !ends)
      return;
    if (starts)
      key(component, *starts, end - start, start);
    else
      stay(component, kStart, start);
    if (ends)
      key(component, *ends, end - start, start);
    else
      stay(component, kEnd, end);
  }

  void keyLine(PhObject &component) {
    const double start = restOf(component, kStart);
    const double end = restOf(component, kEnd);
    const auto key = [&](const char *path, const Motion::Way &way,
                         double rest) {
      const auto where = [&](double part) {
        return start + (end - start) * part;
      };
      if (way.from != way.to) {
        this->key(
            component, path, kind,
            {{0.0, where(way.from), motion->easing}, {1.0, where(way.to)}});
        return;
      }
      stay(component, path, rest);
    };
    key(kStart, motion->start, start);
    key(kEnd, motion->end, end);
  }

  void draw(PhLayer &layer) {
    std::vector<Part> parts = partsOf(layer);
    std::erase_if(parts, [](const Part &part) {
      return part.component->isLockedInHierarchy();
    });
    const Part *itself = nullptr;
    const Part *filled = nullptr;
    std::vector<PhObject *> lines;
    for (const Part &part : parts) {
      if (dynamic_cast<Shape *>(part.component))
        itself = &part;
      if (part.isLine && widthOf(*part.component) > 0.0)
        lines.push_back(part.component);
      if (part.isFill && (!filled || &part == itself))
        filled = &part;
    }
    const bool isOutlined = lines.empty();
    if (!itself || (isOutlined && !filled))
      return;

    const bool comes = kind == Kind::In;
    const auto savedLines =
        own ? tracksOf(*own, kLine) : std::vector<const PhTimelineTrack *>();
    const auto savedFills =
        own ? tracksOf(*own, kFill) : std::vector<const PhTimelineTrack *>();
    // Whether there is anything of a line that has to be there for it.
    const bool isDrawn =
        !own || (!savedLines.empty() && (keysIn(nthOf(savedLines, 0), kStart) ||
                                         keysIn(nthOf(savedLines, 0), kEnd)));
    if (isOutlined && isDrawn) {
      PhObject &shape = *itself->component;
      const Keyed before = keyed(shape, kWidth);
      double width = 0.0;
      for (const auto &[time, value] : before.keys)
        width = std::max(width, value);
      const bool isNew = !(width > 0.0);
      if (isNew)
        width = usualWidth(layer);
      const PhAnimationTrack *widths =
          own && own->isLineOnlyThere ? keysIn(nthOf(savedLines, 0), kWidth)
                                      : nullptr;
      if (!(widths ? key(shape, *widths, width)
                   : key(shape, kWidth, kind, widthSteps(width, comes)))) {
        PH_LOG_WARN("{}: the animation clip does not reach its Shape",
                    layer.name());
        return;
      }
      // Once it has been drawn that is its own to change.
      if (isNew)
        settings.push_back(
            {PhRef<PhObject>(&shape), "lineColor",
             PhVariant(std::make_shared<PhColor>(filled->color))});
      lines.push_back(&shape);
    }
    for (size_t i = 0; i < lines.size(); ++i) {
      if (!own) {
        keyLine(*lines[i]);
        continue;
      }
      if (savedLines.empty())
        break;
      const PhAnimationClip &saved = nthOf(savedLines, i);
      keyLine(*lines[i], saved);
      if (const PhAnimationTrack *widths = keysIn(saved, kWidth);
          widths && !isOutlined && !own->isLineOnlyThere)
        key(*lines[i], *widths, widthOf(*lines[i]));
    }
    size_t fills = 0;
    for (const Part &part : parts) {
      if (!part.isFill)
        continue;
      if (!savedFills.empty()) {
        if (const PhAnimationTrack *opacities =
                keysIn(nthOf(savedFills, fills++), kOpacity))
          key(*part.component, *opacities, restOf(*part.component, kOpacity));
        continue;
      }
      // It says nothing of one, unless it was there and stayed as it was.
      if (own && (own->hasFill || !isDrawn))
        break;
      const double opacity = restOf(*part.component, kOpacity);
      if (opacity > 0.0)
        key(*part.component, kOpacity, kind, opacitySteps(opacity, comes));
    }
  }
};

// ── From keys ────────────────────────────────────────────────────────────────

// A line or a fill, or both, and those keys that are of drawing it.
struct Drawn {
  PhComponent *component;
  std::vector<PhAnimationTrack> keys;
};

// All of a layer in the order they are drawn in, by the time of the motion.
std::vector<Drawn> drawnBy(const PhTimeline &copied,
                           const ComponentOf &componentOf) {
  std::vector<Drawn> all;
  for (const PhTimelineTrack &track : copied.tracks()) {
    PhComponent *component = componentOf ? componentOf(track.target) : nullptr;
    if (!component || !dynamic_cast<PhLayer *>(component->ownerNode()))
      continue;
    for (const PhTimelineClip &clip : track.clips)
      for (const PhAnimationTrack &property : clip.animation.tracks()) {
        if (!isDrawing(*component, property.path()) ||
            !keysIn(clip.animation, property.path().c_str()))
          continue;
        auto it = std::ranges::find(all, component, &Drawn::component);
        if (it == all.end())
          it = all.insert(it, {component, {}});
        const auto same = std::ranges::find(it->keys, property.path(),
                                            &PhAnimationTrack::path);
        if (same == it->keys.end())
          it->keys.push_back(property);
        else
          for (const PhKeyframe &key : property.channels()[0].keys())
            same->channel(0).insertKey(key);
      }
  }
  std::ranges::stable_sort(all, {}, [](const Drawn &drawn) {
    const auto components =
        static_cast<PhLayer *>(drawn.component->ownerNode())->allComponents();
    return std::ranges::find(components, drawn.component) - components.begin();
  });
  return all;
}

// What there is of a shape at a time of the motion, by the keys of it and by
// all others.
struct Look {
  const PhTimeline &timeline;
  const ComponentOf &componentOf;
  double begin; // of the motion, on the timeline

  static const PhAnimationChannel *keysOf(const Drawn &drawn,
                                          const char *path) {
    const auto it =
        std::ranges::find_if(drawn.keys, [&](const PhAnimationTrack &each) {
          return each.path() == path;
        });
    return it == drawn.keys.end() ? nullptr : &it->channels()[0];
  }

  double valueOf(const Drawn &drawn, const char *path, double time) const {
    if (const PhAnimationChannel *keys = keysOf(drawn, path))
      return keys->evaluate(time);
    const auto &tracks = timeline.tracks();
    for (size_t t = 0; t < tracks.size(); ++t)
      if (componentOf(tracks[t].target) == drawn.component)
        if (const auto value = PhMotionSteps::valueAt(
                timeline, static_cast<int>(t), path, begin + time))
          return value->toDouble();
    return drawn.component->getProperty(path).toDouble();
  }

  // How much is seen of it, 0 for nothing.
  double seenOf(const Drawn &drawn, double time) const {
    double seen = 0.0;
    const auto parts =
        partsOf(*static_cast<PhLayer *>(drawn.component->ownerNode()));
    const auto part =
        std::ranges::find(parts, drawn.component, &Part::component);
    if (part == parts.end())
      return seen;
    if (part->isLine && valueOf(drawn, kWidth, time) > 1e-4)
      seen +=
          std::abs(valueOf(drawn, kEnd, time) - valueOf(drawn, kStart, time));
    if (part->isFill)
      seen += std::max(valueOf(drawn, kOpacity, time), 0.0);
    return seen;
  }
};

// When the first key is, and the last.
std::pair<double, double> spanOf(const std::vector<Drawn> &all) {
  std::pair<double, double> span{std::numeric_limits<double>::infinity(), 0.0};
  for (const Drawn &drawn : all)
    for (const PhAnimationTrack &property : drawn.keys) {
      span.first = std::min(span.first, property.channels()[0].startTime());
      span.second = std::max(span.second, property.channels()[0].endTime());
    }
  return span;
}

Side sideOf(const std::vector<Drawn> &all, const Look &look) {
  const auto [from, to] = spanOf(all);
  double first = 0.0, last = 0.0;
  for (const Drawn &drawn : all) {
    first += look.seenOf(drawn, from);
    last += look.seenOf(drawn, to);
  }
  constexpr double kNothing = 1e-4;
  return {(first < kNothing) != (last < kNothing), last >= first};
}

} // namespace

std::span<const Motion> all() { return motions(); }

const Motion *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      motions(), [&](const Motion &motion) { return motion.id == id; });
  return it == motions().end() ? nullptr : &*it;
}

bool hasAnyToDraw(const PhLayer &layer) {
  // One that is a part of another shape is drawn by that, and one that a text
  // goes along may be there for nothing else.
  if (!layer.getEnabledComponent<PhRendererLayerComponent>() ||
      PhShapeMergeLayerComponent::takes(layer))
    return false;
  return std::ranges::any_of(partsOf(layer), [](const Part &part) {
    return part.isFill ||
           (part.isLine &&
            part.component->getProperty("lineWidth").toFloat() > 0.0f);
  });
}

std::vector<PhLayer *> shapesOf(PhObject &object) {
  std::vector<PhLayer *> shapes;
  auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
  if (!layer)
    return shapes;
  if (hasAnyToDraw(*layer))
    shapes.push_back(layer);
  else if (!layer->getEnabledComponent<Shape>())
    collect(*layer, shapes);
  return shapes;
}

void eachShape(PhObject &object, std::vector<PhLayer *> &done,
               const std::function<void(PhLayer &, double)> &draw) {
  eachOf(object, shapesOf(object), done, draw);
}

void eachOf(PhObject &object, std::vector<PhLayer *> shapes,
            std::vector<PhLayer *> &done,
            const std::function<void(PhLayer &, double)> &draw) {
  std::erase_if(shapes, [&](const PhLayer *layer) {
    return layer->isLockedInHierarchy() ||
           std::ranges::find(done, layer) != done.end();
  });
  if (shapes.size() > kMostShapes) {
    PH_LOG_WARN("{}: there are {} shapes under it, and no more than {} are "
                "drawn at once",
                PhTimelineOwner::displayName(&object).toStdString(),
                shapes.size(), kMostShapes);
    return;
  }
  const double after =
      shapes.size() > 1
          ? std::min(kAfter, kLatest / static_cast<double>(shapes.size() - 1))
          : 0.0;
  for (size_t i = 0; i < shapes.size(); ++i)
    draw(*shapes[i], static_cast<double>(i) * after);
  done.insert(done.end(), shapes.begin(), shapes.end());
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, const Motion &motion,
              double time, const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  time = std::max(time, 0.0);
  std::vector<PhScenePropertyEdit> settings;
  std::vector<PhLayer *> done;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        for (const std::string &id : objectIds)
          if (PhObject *object = scene.findObjectById(id))
            eachShape(*object, done, [&](PhLayer &layer, double after) {
              Drawing{timeline,
                      owner,
                      &motion,
                      nullptr,
                      motion.kind,
                      motion.seconds,
                      time,
                      time + after,
                      result.keys,
                      settings,
                      PhTimelineOwner::canPreview(owner)}
                  .draw(layer);
            });
        return !result.keys.empty();
      });
  if (!edits.empty())
    edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                 std::make_move_iterator(settings.end()));
  result.step = PhMotionSteps::stepOf(name, {}, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

// ── One that somebody made ───────────────────────────────────────────────────

bool isDrawing(const PhObject &object, const std::string &path) {
  const bool isShape = dynamic_cast<const Shape *>(&object);
  if (path == kOpacity)
    return isShape || dynamic_cast<const PhShapeFillLayerComponent *>(&object);
  return (path == kStart || path == kEnd || path == kWidth) &&
         (isShape || dynamic_cast<const PhShapeLineLayerComponent *>(&object));
}

std::optional<Side> sideOf(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const ComponentOf &componentOf) {
  const auto all = drawnBy(PhKeyEdits::copy(timeline, keys), componentOf);
  if (all.empty())
    return std::nullopt;
  return sideOf(
      all, Look{timeline, componentOf, PhKeyEdits::beginOf(timeline, keys)});
}

std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, bool comes,
                        const ComponentOf &componentOf) {
  auto all = drawnBy(PhKeyEdits::copy(timeline, keys), componentOf);
  const auto [from, to] = spanOf(all);
  if (all.empty() || !(to - from > kInstant))
    return std::nullopt;
  const Look look{timeline, componentOf, PhKeyEdits::beginOf(timeline, keys)};
  Own own;
  own.after = from;
  const Side side = sideOf(all, look);
  own.comes = side.isKnown ? side.comes : comes;
  // How the shape is by itself.
  const double rest = own.comes ? to : from;
  own.hasFill = std::ranges::any_of(
      partsOf(*static_cast<PhLayer *>(all[0].component->ownerNode())),
      &Part::isFill);

  const auto add = [&](PhTimelineTrack &track, const Drawn &drawn,
                       const char *path, double less, double by) {
    const PhAnimationChannel *keyed = Look::keysOf(drawn, path);
    if (!keyed)
      return;
    PhAnimationChannel channel = *keyed;
    PhKeyCuts::sayHow(channel);
    std::vector<PhKeyframe> made = channel.keys();
    for (PhKeyframe &key : made) {
      key.time -= from;
      key.value = (key.value - less) / by;
      key.inTangent /= by;
      key.outTangent /= by;
    }
    // Until its first key it is as at that.
    if (made.front().time > kInstant) {
      PhKeyframe first(0.0, made.front().value, PhKeyInterp::Eased);
      first.ease.easing = Linear;
      made.insert(made.begin(), first);
    }
    made.front().time = 0.0;
    track.clips[0]
        .animation.track(path, "float")
        .channel(0)
        .setKeys(std::move(made));
  };
  // The most a property is keyed to be, or the least.
  const auto most = [](const PhAnimationChannel *keyed, double otherwise,
                       double sign) {
    if (!keyed)
      return otherwise;
    double found = keyed->keys().front().value;
    for (const PhKeyframe &key : keyed->keys())
      if ((key.value - found) * sign > 0.0)
        found = key.value;
    return found;
  };
  for (const Drawn &drawn : all) {
    const PhAnimationChannel *starts = Look::keysOf(drawn, kStart);
    const PhAnimationChannel *ends = Look::keysOf(drawn, kEnd);
    const PhAnimationChannel *widths = Look::keysOf(drawn, kWidth);
    const PhAnimationChannel *opacities = Look::keysOf(drawn, kOpacity);
    if (starts || ends || widths) {
      PhTimelineTrack &track =
          own.keys.addTrack(PhTimelineTrackKind::Animation, "");
      track.target = kLine;
      track.clips.emplace_back();
      double start = look.valueOf(drawn, kStart, rest);
      double end = look.valueOf(drawn, kEnd, rest);
      // It is not there then, as one that came and went again.
      if (!(std::abs(end - start) > 1e-4)) {
        start = most(starts, 0.0, -1.0);
        end = most(ends, 1.0, 1.0);
        if (!(std::abs(end - start) > 1e-4))
          start = 0.0, end = 1.0;
      }
      add(track, drawn, kStart, start, end - start);
      add(track, drawn, kEnd, start, end - start);
      double width = look.valueOf(drawn, kWidth, rest);
      if (widths && !(width > 1e-4)) {
        own.isLineOnlyThere = true;
        width = most(widths, 0.0, 1.0);
      }
      if (width > 1e-4)
        add(track, drawn, kWidth, 0.0, width);
    }
    if (opacities) {
      PhTimelineTrack &track =
          own.keys.addTrack(PhTimelineTrackKind::Animation, "");
      track.target = kFill;
      track.clips.emplace_back();
      const double opacity = look.valueOf(drawn, kOpacity, rest);
      const double whole = opacity > 1e-4 ? opacity : most(opacities, 0.0, 1.0);
      add(track, drawn, kOpacity, 0.0, whole > 1e-4 ? whole : 1.0);
    }
  }
  return own;
}

void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &motion, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, std::vector<PhScenePropertyEdit> &settings) {
  double seconds = 0.0;
  for (const PhTimelineTrack &track : motion.keys.tracks())
    for (const PhTimelineClip &clip : track.clips)
      for (const PhAnimationTrack &property : clip.animation.tracks())
        seconds = std::max(seconds, property.endTime());
  if (!(seconds > kInstant))
    return;
  eachShape(object, done, [&](PhLayer &layer, double after) {
    Drawing{timeline,
            owner,
            nullptr,
            &motion,
            motion.comes ? Kind::In : Kind::Out,
            seconds,
            time,
            time + motion.after + after,
            placed,
            settings,
            PhTimelineOwner::canPreview(owner)}
        .draw(layer);
  });
}
} // namespace PhShapeMotions
