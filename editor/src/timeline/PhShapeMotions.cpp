#include "timeline/PhShapeMotions.hpp"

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
// The shapes under one object begin so many seconds after one another, and the
// last of them no later than this.
constexpr double kAfter = 0.08;
constexpr double kLatest = 1.2;
// More than this are no picture anybody draws, and each gets a track.
constexpr size_t kMostShapes = 300;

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
    if (!child || !child->isActive())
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

struct Drawing {
  PhTimeline &timeline;
  PhObject *owner;
  const Motion &motion;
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
    const Keyed now = keyed(component, "lineWidth");
    if (!now.keys.empty() && now.keys.back().second <= 0.0)
      return 0.0;
    return restOf(component, "lineWidth");
  }

  bool key(PhObject &component, const std::string &path, Kind kind,
           Steps steps) {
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
    const auto keys = PhMotionPresets::put(
        timeline, track, at,
        {motion.id,
         motion.name,
         kind,
         motion.seconds,
         {{PhMotionPresets::Of::Progress, std::move(steps)}}},
        subject);
    placed.insert(placed.end(), keys.begin(), keys.end());
    if (!isOnlyShown)
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, playhead))
        settings.push_back(
            {PhRef<PhObject>(&component), path, std::move(*value)});
    return !keys.empty();
  }

  void keyLine(PhObject &component) {
    const double start = restOf(component, "lineStart");
    const double end = restOf(component, "lineEnd");
    const auto key = [&](const char *path, const Motion::Way &way,
                         double rest) {
      const auto where = [&](double part) {
        return start + (end - start) * part;
      };
      if (way.from != way.to) {
        this->key(
            component, path, motion.kind,
            {{0.0, where(way.from), motion.easing}, {1.0, where(way.to)}});
        return;
      }
      // It stays as it is, but where another motion had it or has it now.
      const Keyed keys = keyed(component, path);
      const auto now = PhMotionSteps::valueAt(timeline, keys.track, path, at);
      if ((now && std::abs(now->toDouble() - rest) > 1e-4) ||
          keys.isUnderWay(at))
        this->key(component, path, Kind::In, {{0.0, rest}});
    };
    key("lineStart", motion.start, start);
    key("lineEnd", motion.end, end);
  }

  void draw(PhLayer &layer) {
    std::vector<Part> parts = partsOf(layer);
    std::erase_if(parts, [](const Part &part) {
      return part.component->isLockedInHierarchy();
    });
    const Part *own = nullptr;
    const Part *filled = nullptr;
    std::vector<PhObject *> lines;
    for (const Part &part : parts) {
      if (dynamic_cast<Shape *>(part.component))
        own = &part;
      if (part.isLine && widthOf(*part.component) > 0.0)
        lines.push_back(part.component);
      if (part.isFill && (!filled || &part == own))
        filled = &part;
    }
    const bool isOutlined = lines.empty();
    if (!own || (isOutlined && !filled))
      return;

    const bool comes = motion.kind == Kind::In;
    if (isOutlined) {
      PhObject &shape = *own->component;
      const Keyed before = keyed(shape, "lineWidth");
      double width = 0.0;
      for (const auto &[time, value] : before.keys)
        width = std::max(width, value);
      const bool isNew = !(width > 0.0);
      if (isNew)
        width = usualWidth(layer);
      if (!key(shape, "lineWidth", motion.kind,
               comes ? Steps{{0.0, width, Linear},
                             {kFillComes, width, EaseOutQuad},
                             {1.0, 0.0}}
                     : Steps{{0.0, 0.0, EaseOutQuad},
                             {kLineIsThere, width, EaseInCubic},
                             {1.0, 0.0}})) {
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
    for (PhObject *line : lines)
      keyLine(*line);
    for (const Part &part : parts) {
      if (!part.isFill)
        continue;
      const double opacity = restOf(*part.component, "fillOpacity");
      if (opacity > 0.0)
        key(*part.component, "fillOpacity", motion.kind,
            comes ? Steps{{0.0, 0.0, Linear},
                          {kFillComes, 0.0, EaseOutQuad},
                          {1.0, opacity}}
                  : Steps{{0.0, opacity, EaseInQuad}, {kFillGoes, 0.0}});
    }
  }
};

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
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          if (!object)
            continue;
          std::vector<PhLayer *> shapes = shapesOf(*object);
          std::erase_if(shapes, [&](const PhLayer *layer) {
            return layer->isLockedInHierarchy() ||
                   std::ranges::find(done, layer) != done.end();
          });
          if (shapes.size() > kMostShapes) {
            PH_LOG_WARN("{}: there are {} shapes under it, and no more than {} "
                        "are drawn at once",
                        PhTimelineOwner::displayName(object).toStdString(),
                        shapes.size(), kMostShapes);
            continue;
          }
          const double after =
              shapes.size() > 1
                  ? std::min(kAfter,
                             kLatest / static_cast<double>(shapes.size() - 1))
                  : 0.0;
          for (size_t i = 0; i < shapes.size(); ++i)
            Drawing{timeline,
                    owner,
                    motion,
                    time,
                    time + static_cast<double>(i) * after,
                    result.keys,
                    settings,
                    PhTimelineOwner::canPreview(owner)}
                .draw(*shapes[i]);
          done.insert(done.end(), shapes.begin(), shapes.end());
        }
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

} // namespace PhShapeMotions
