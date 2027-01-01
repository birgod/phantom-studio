#include "timeline/PhOwnMotions.hpp"

#include "timeline/PhKeyables.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace PhOwnMotions {

namespace {

constexpr const char *kName = "name";
constexpr const char *kMotion = "motion";
constexpr const char *kParts = "parts";
constexpr const char *kComponent = "component";
constexpr const char *kOf = "of";
constexpr const char *kLayers = "layers";
constexpr const char *kRooted = "rooted";
constexpr const char *kDrawing = "drawing";
constexpr const char *kLooks = "looks";
constexpr const char *kTexts = "texts";
constexpr const char *kSide = "side";
constexpr const char *kFontSize = "fontSize";
constexpr const char *kModifiers = "modifiers";
constexpr const char *kPaints = "paints";
constexpr const char *kOutline = "outline";
constexpr const char *kTarget = "target";
constexpr const char *kKeys = "keys";
constexpr const char *kAfter = "after";
constexpr const char *kComes = "comes";
constexpr const char *kLineOnlyThere = "lineOnlyThere";
constexpr const char *kHasFill = "hasFill";
constexpr const char *kExtension = ".motion";

fs::path folder() { return PhFilePath::userRoot() / "motions"; }

// What a file may be called on every system.
std::string fileName(const std::string &name) {
  std::string out;
  for (const char c : PhString::trim(name))
    out += std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
                   static_cast<unsigned char>(c) < 32
               ? '_'
               : c;
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  return out;
}

fs::path fileOf(const std::string &name) {
  return folder() / PhFilePath::fromUtf8(fileName(name) + kExtension);
}

PhArchive savedKeys(PhTimeline keys) {
  return PhReflectionArchive::save(&keys,
                                   PhTypeRegistry::getType<PhTimeline>());
}
bool readKeys(PhTimeline &keys, const PhArchive *saved) {
  return saved && saved->isObject() &&
         PhReflectionArchive::load(&keys, PhTypeRegistry::getType<PhTimeline>(),
                                   *saved);
}

// Whether it is a file here, and nothing elsewhere that somebody names.
bool isHere(const fs::path &file) {
  std::error_code none;
  return file.extension() == kExtension &&
         file.parent_path().lexically_normal() == folder().lexically_normal() &&
         fs::is_regular_file(file, none);
}

// Each property of copied keys.
template <typename F> void eachOf(PhTimeline &copied, F &&f) {
  auto tracks = copied.tracks();
  for (PhTimelineTrack &track : tracks)
    for (PhTimelineClip &clip : track.clips) {
      auto properties = clip.animation.tracks();
      std::erase_if(properties,
                    [&](PhAnimationTrack &property) { return !f(property); });
      clip.animation.setTracks(std::move(properties));
    }
  copied.setTracks(std::move(tracks));
}

// The number of keys, and whether those are of what the property is by itself
// and of no motion that is known.
bool isOpen(const PhAnimationTrack &property) {
  return property.replaced().empty() && PhMotionPresets::isByRest(property) &&
         property.endTime() > 1e-3 + (property.channels().empty()
                                          ? 0.0
                                          : property.channels()[0].startTime());
}

// Which part a track is of, from 0 on; nothing of the thing itself.
std::optional<size_t> partOf(const PhTimelineTrack &track) {
  const std::string &target = track.target;
  size_t number = 0;
  std::from_chars(target.data(), target.data() + target.size(), number);
  return target.empty() ? std::nullopt : std::optional(number - 1);
}

// Takes out what of a track the object has nothing for.
void takeOut(PhTimelineTrack &track, PhObject &object) {
  for (PhTimelineClip &clip : track.clips) {
    auto properties = clip.animation.tracks();
    std::erase_if(properties, [&](const PhAnimationTrack &property) {
      const auto keyable = PhKeyables::keyableAt(object, property.path());
      return !keyable || keyable->first != property.typeName();
    });
    clip.animation.setTracks(std::move(properties));
  }
}
bool hasKeys(const PhTimelineTrack &track) {
  return std::ranges::any_of(track.clips, [](const PhTimelineClip &clip) {
    return !clip.animation.tracks().empty();
  });
}

// And not only how something is.
bool isMoving(const std::optional<PhShapeLooks::Own> &looks) {
  return looks && std::ranges::any_of(looks->keys.tracks(), hasKeys);
}

// The tracks of the thing itself that it has something for.
PhTimeline ownKeysFor(const Motion &motion, PhObject &object) {
  auto tracks = motion.keys.tracks();
  std::erase_if(tracks, [&](PhTimelineTrack &track) {
    if (partOf(track))
      return true;
    takeOut(track, object);
    return !hasKeys(track);
  });
  PhTimeline own;
  own.setTracks(std::move(tracks));
  return own;
}

} // namespace

namespace {

// ── Nodes ────────────────────────────────────────────────────────────────────

// Where it is in its tree, for those further up to come first.
std::vector<size_t> placeIn(const PhSceneNode &node) {
  std::vector<size_t> place;
  for (const PhSceneNode *each = &node;
       const PhSceneNode *parent = each->parentNode(); each = parent) {
    size_t i = 0;
    while (i < parent->childCount() && parent->childNode(i) != each)
      ++i;
    place.push_back(i);
  }
  std::ranges::reverse(place);
  return place;
}
bool isUnder(const PhSceneNode &node, const PhSceneNode &other) {
  const PhSceneNode *above = node.parentNode();
  while (above && above != &other)
    above = above->parentNode();
  return above;
}

// The texts under a node, from the top, but for what of it is none of its own.
std::vector<PhLayer *>
textsUnder(const PhSceneNode &node,
           const std::function<bool(const PhSceneNode &)> &isOfAnother) {
  std::vector<PhLayer *> texts;
  const auto collect = [&](const auto &self, const PhSceneNode &under) -> void {
    for (PhSceneNode *child : under.childNodes()) {
      if (!child->isActive() || isOfAnother(*child))
        continue;
      if (auto *layer = dynamic_cast<PhLayer *>(child);
          layer && layer->getEnabledComponent<PhTextLayerComponent>())
        texts.push_back(layer);
      self(self, *child);
    }
  };
  collect(collect, node);
  return texts;
}

// What a motion made of keys is by, for one node.
struct OfNode {
  PhObject *node;
  PhKeyEdits::Keys all;
  PhKeyEdits::Keys own; // those of the node itself
};
PhShapeMotions::ComponentOf componentsOf(const ObjectOf &objectOf) {
  return [&objectOf](const std::string &target) {
    return dynamic_cast<PhComponent *>(objectOf(target));
  };
}
std::vector<OfNode> byNode(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const ObjectOf &objectOf) {
  std::vector<OfNode> all;
  for (const PhKeyEdits::Key &key : keys) {
    if (key.track < 0 || key.track >= std::ssize(timeline.tracks()))
      continue;
    PhObject *object =
        objectOf(timeline.tracks()[static_cast<size_t>(key.track)].target);
    PhObject *node = object ? PhTimelineOwner::nodeOf(object) : nullptr;
    if (!node)
      continue;
    auto it = std::ranges::find(all, node, &OfNode::node);
    if (it == all.end())
      it = all.insert(it, {node, {}, {}});
    it->all.push_back(key);
    if (object == node)
      it->own.push_back(key);
  }
  std::ranges::stable_sort(all, {}, [](const OfNode &each) {
    const auto *node = dynamic_cast<const PhSceneNode *>(each.node);
    return node ? placeIn(*node) : std::vector<size_t>();
  });
  return all;
}

// `said` is which of the two it is when somebody said so.
std::optional<Motion> madeOfOne(const PhTimeline &timeline,
                                const PhKeyEdits::Keys &keys, bool comesTo,
                                std::optional<bool> said,
                                const PhShapeMotions::ComponentOf &componentOf,
                                const PhLayer *outlined = nullptr) {
  Motion motion;
  const PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  std::map<PhComponent *, size_t> numbers;
  std::vector<PhTimelineTrack> tracks;
  for (PhTimelineTrack track : copied.tracks()) {
    PhComponent *component = componentOf ? componentOf(track.target) : nullptr;
    std::string target;
    if (component) {
      if (!numbers.contains(component)) {
        auto part = PhOwnParts::partOf(*component, track.name);
        if (!part)
          continue;
        motion.parts.push_back(std::move(*part));
        numbers[component] = motion.parts.size();
      }
      target = std::to_string(numbers[component]);
    }
    for (PhTimelineClip &clip : track.clips) {
      auto properties = clip.animation.tracks();
      std::erase_if(properties, [&](PhAnimationTrack &property) {
        if (component) {
          property.setReplaced({});
          return property.empty();
        }
        // A single key says how the thing is by itself, as it is anyway.
        return property.replaced().empty() &&
               PhMotionPresets::isByRest(property) &&
               !PhMotionPresets::makeOwn(property, comesTo);
      });
      clip.animation.setTracks(std::move(properties));
    }
    if (!hasKeys(track))
      continue;
    // Of whatever it is put on.
    track.name.clear();
    track.target = std::move(target);
    tracks.push_back(std::move(track));
  }
  motion.drawing = PhShapeMotions::made(timeline, keys, comesTo, componentOf);
  motion.looks =
      PhShapeLooks::made(timeline, keys, said, componentOf, outlined);
  if (tracks.empty() && !motion.drawing && !isMoving(motion.looks))
    return std::nullopt;
  motion.keys.setTracks(std::move(tracks));
  return motion;
}

} // namespace

std::optional<Motion> made(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           std::optional<bool> comesTo,
                           const ObjectOf &objectOf, bool withOutlines) {
  if (!objectOf)
    return madeOfOne(timeline, keys, comesTo.value_or(false), comesTo, {});
  const auto componentOf = componentsOf(objectOf);
  Motion several;
  std::vector<const PhSceneNode *> nodes;
  for (const OfNode &each : byNode(timeline, keys, objectOf)) {
    auto one = madeOfOne(
        timeline, each.all,
        comesTo ? *comesTo
                : PhOwnMotions::comesTo(timeline, each.own,
                                        PhMotionPresets::subjectOf(*each.node)),
        comesTo, componentOf,
        withOutlines ? dynamic_cast<const PhLayer *>(each.node) : nullptr);
    if (!one)
      continue;
    const auto *node = dynamic_cast<const PhSceneNode *>(each.node);
    one->name = node ? node->name() : std::string();
    one->after = PhKeyEdits::beginOf(timeline, each.all);
    several.layers.push_back(std::move(*one));
    nodes.push_back(node);
  }
  if (nodes.empty())
    return std::nullopt;
  for (size_t i = 0; withOutlines && i < nodes.size(); ++i) {
    if (!nodes[i])
      continue;
    auto &texts = several.layers[i].texts;
    for (const PhLayer *text : textsUnder(*nodes[i], [&](const auto &node) {
           return std::ranges::find(nodes, &node) != nodes.end();
         }))
      texts.push_back({text->name(), PhShapeLooks::made(timeline, {}, {},
                                                        componentOf, text)});
    if (std::ranges::none_of(texts, [](const Motion::Text &text) {
          return text.looks.has_value();
        }))
      texts.clear();
  }
  if (nodes.size() == 1) {
    Motion one = std::move(several.layers[0]);
    one.name.clear();
    one.after = 0.0;
    return one;
  }
  const double first =
      std::ranges::min_element(several.layers, {}, &Motion::after)->after;
  for (Motion &layer : several.layers)
    layer.after -= first;
  several.isRooted = std::ranges::all_of(
      nodes | std::views::drop(1), [&](const PhSceneNode *node) {
        return node && nodes[0] && isUnder(*node, *nodes[0]);
      });
  return several;
}

bool hasOutlines(const PhTimeline &timeline, const PhKeyEdits::Keys &keys,
                 const ObjectOf &objectOf) {
  const auto componentOf = componentsOf(objectOf);
  return std::ranges::any_of(
      byNode(timeline, keys, objectOf), [&](const OfNode &each) {
        const auto *layer = dynamic_cast<const PhLayer *>(each.node);
        const auto *node = dynamic_cast<const PhSceneNode *>(each.node);
        return (layer && PhShapeLooks::hasOutlines(timeline, each.all,
                                                   componentOf, *layer)) ||
               (node &&
                std::ranges::any_of(
                    textsUnder(*node, [](const auto &) { return false; }),
                    [&](const PhLayer *text) {
                      return PhShapeLooks::hasOutlines(timeline, {},
                                                       componentOf, *text);
                    }));
      });
}

// ── What it goes on ──────────────────────────────────────────────────────────

namespace {

bool takesAny(const Motion &motion, PhObject &object) {
  return std::ranges::any_of(motion.parts,
                             [&](const PhOwnParts::Part &part) {
                               return PhOwnParts::fits(part, object);
                             }) ||
         (motion.drawing && !PhShapeMotions::shapesOf(object).empty()) ||
         (motion.looks && PhShapeLooks::takes(*motion.looks, object)) ||
         !ownKeysFor(motion, object).tracks().empty();
}

size_t countOf(const PhTimeline &keys) {
  size_t count = 0;
  for (const PhTimelineTrack &track : keys.tracks())
    if (!partOf(track))
      for (const PhTimelineClip &clip : track.clips)
        count += clip.animation.tracks().size();
  return count;
}
// Whether the object has all that it moves, or is given that.
bool takesAll(const Motion &motion, PhObject &object, bool isGiven) {
  // A shape is drawn, and not those under a layer.
  const auto isOnly = [&](const std::vector<PhLayer *> &layers) {
    return layers.size() == 1 && static_cast<PhObject *>(layers[0]) == &object;
  };
  return std::ranges::all_of(motion.parts,
                             [&](const PhOwnParts::Part &part) {
                               return PhOwnParts::fits(part, object);
                             }) &&
         (!motion.drawing || isOnly(PhShapeMotions::shapesOf(object))) &&
         (!motion.looks ||
          (isOnly(PhShapeLooks::layersFor(*motion.looks, object)) &&
           (!isMoving(motion.looks) ||
            PhShapeLooks::takes(*motion.looks, object)) &&
           (isGiven || PhShapeLooks::hasAll(*motion.looks, object)))) &&
         countOf(ownKeysFor(motion, object)) == countOf(motion.keys);
}

// Those under a node that one can see and pick, each before what is under it.
void collect(PhSceneNode &node, std::vector<PhSceneNode *> &nodes) {
  for (PhSceneNode *child : node.childNodes()) {
    if (!child->isActive() || child->hasFlag(PhNodeFlag::HiddenInHierarchy) ||
        child->hasFlag(PhNodeFlag::NotSelectable) ||
        child->hasFlag(PhNodeFlag::OfPrefab))
      continue;
    nodes.push_back(child);
    collect(*child, nodes);
  }
}

} // namespace

std::vector<PhObject *> assigned(const Motion &motion,
                                 const std::vector<PhObject *> &objects) {
  const std::vector<Motion> &layers = motion.layers;
  std::vector<PhObject *> on(layers.size());
  std::vector<PhSceneNode *> nodes;
  for (PhObject *object : objects)
    if (auto *node = dynamic_cast<PhSceneNode *>(object);
        node && std::ranges::find(nodes, node) == nodes.end())
      nodes.push_back(node);
  std::ranges::sort(nodes, {},
                    [](const PhSceneNode *node) { return placeIn(*node); });
  // What all others are under goes as that did.
  if (motion.isRooted && !nodes.empty() && !nodes[0]->isLockedInHierarchy() &&
      std::ranges::all_of(
          nodes | std::views::drop(1),
          [&](const PhSceneNode *node) { return isUnder(*node, *nodes[0]); }) &&
      takesAny(layers[0], *nodes[0]))
    on[0] = nodes[0];
  // Anything else that has others under it stands for those.
  std::set<const PhSceneNode *> around;
  if (nodes.size() < layers.size()) {
    std::vector<PhSceneNode *> all;
    for (PhSceneNode *node : nodes) {
      if (std::ranges::find(all, node) != all.end())
        continue;
      if (node->childCount() > 0)
        around.insert(node);
      all.push_back(node);
      collect(*node, all);
    }
    nodes = std::move(all);
  }
  std::erase_if(nodes, [](const PhSceneNode *node) {
    return node->isLockedInHierarchy();
  });

  const auto assign = [&](size_t i, auto &&fits) {
    if (on[i])
      return;
    for (PhSceneNode *node : nodes)
      if (std::ranges::find(on, node) == on.end() && fits(*node)) {
        on[i] = node;
        return;
      }
  };
  for (size_t i = 0; i < layers.size(); ++i)
    assign(i, [&](PhSceneNode &node) {
      return node.name() == layers[i].name && takesAny(layers[i], node);
    });
  // Those that go on few things before those that go on any.
  for (const bool isOfFew : {true, false})
    for (const bool isGiven : {false, true})
      for (size_t i = 0; i < layers.size(); ++i)
        if (isOfFew ==
            (!layers[i].parts.empty() || layers[i].drawing || layers[i].looks))
          assign(i, [&](PhSceneNode &node) {
            return !around.contains(&node) &&
                   takesAll(layers[i], node, isGiven);
          });
  for (size_t i = 0; i < layers.size(); ++i)
    assign(i, [&](PhSceneNode &node) {
      return !around.contains(&node) && takesAny(layers[i], node);
    });
  return on;
}

std::vector<PhObject *> choices(const Motion &layer,
                                const std::vector<PhObject *> &objects) {
  std::vector<PhSceneNode *> nodes;
  for (PhObject *object : objects)
    if (auto *node = dynamic_cast<PhSceneNode *>(object)) {
      nodes.push_back(node);
      collect(*node, nodes);
    }
  std::ranges::sort(nodes, {},
                    [](const PhSceneNode *node) { return placeIn(*node); });
  const auto same = std::ranges::unique(nodes);
  nodes.erase(same.begin(), same.end());
  std::vector<PhObject *> found;
  for (PhSceneNode *node : nodes)
    if (!node->isLockedInHierarchy() && takesAny(layer, *node))
      found.push_back(node);
  return found;
}

std::vector<std::string> movedBy(const Motion &layer) {
  std::vector<std::string> all;
  const auto add = [&](const std::string &what) {
    if (!what.empty() && std::ranges::find(all, what) == all.end())
      all.push_back(what);
  };
  const auto addPaths = [&](const PhTimelineTrack &track) {
    for (const PhTimelineClip &clip : track.clips)
      for (const PhAnimationTrack &property : clip.animation.tracks())
        add(property.path());
  };
  for (const PhTimelineTrack &track : layer.keys.tracks())
    if (!partOf(track))
      addPaths(track);
  for (const PhOwnParts::Part &part : layer.parts) {
    std::string type = part.component.value("__type", "");
    if (const size_t end = type.find("LayerComponent");
        end != std::string::npos)
      type.resize(end);
    add(part.name.empty() ? type : part.name);
  }
  if (layer.drawing)
    for (const PhTimelineTrack &track : layer.drawing->keys.tracks())
      addPaths(track);
  if (layer.looks)
    for (const PhTimelineTrack &track : layer.looks->keys.tracks()) {
      const auto &modifiers = layer.looks->modifiers;
      const auto its = std::ranges::find(modifiers, track.target,
                                         &PhShapeLooks::Own::Modifier::target);
      // A Text Outline is called what sort of one it is, and a line that.
      const std::string sort = track.target.substr(0, track.target.find(' '));
      if (its != modifiers.end())
        add(sort == "outline" && its->component.value("style", "Line") != "Line"
                ? its->component.value("style", sort)
                : sort);
      else
        addPaths(track);
    }
  return all;
}

bool takes(const Motion &motion, const std::vector<PhObject *> &objects) {
  if (motion.layers.empty())
    return std::ranges::any_of(objects, [&](PhObject *object) {
      return object && takesAny(motion, *object);
    });
  const auto on = assigned(motion, objects);
  return std::ranges::count(on, nullptr) + 2 <= std::ssize(on);
}

namespace {

// Which of the texts under `node` looks as which of the motion: one that is
// called the same, or else the next one, and the last one for all that are more
// than those.
std::vector<std::pair<PhLayer *, const Motion::Text *>>
textsFor(const Motion &motion, PhSceneNode &node,
         const std::function<bool(const PhSceneNode &)> &isOfAnother) {
  std::vector<std::pair<PhLayer *, const Motion::Text *>> found;
  if (motion.texts.empty())
    return found;
  for (PhLayer *text : textsUnder(node, isOfAnother))
    found.emplace_back(text, nullptr);
  if (found.empty()) {
    // A text by itself is as the first one of them that is anything.
    const auto its =
        std::ranges::find_if(motion.texts, [](const Motion::Text &text) {
          return text.looks.has_value();
        });
    if (auto *layer = dynamic_cast<PhLayer *>(&node);
        layer && !motion.looks && its != motion.texts.end() &&
        layer->getEnabledComponent<PhTextLayerComponent>())
      found.emplace_back(layer, &*its);
    return found;
  }
  std::vector<const Motion::Text *> left;
  for (const Motion::Text &text : motion.texts) {
    const auto its = std::ranges::find_if(found, [&](const auto &each) {
      return !each.second && each.first->name() == text.name;
    });
    if (its == found.end())
      left.push_back(&text);
    else
      its->second = &text;
  }
  auto next = left.begin();
  for (auto &[text, as] : found)
    if (!as)
      as = next != left.end() ? *next++ : &motion.texts.back();
  return found;
}

// What goes on what, and how much later than the playhead it begins.
struct Target {
  PhObject *object;
  const Motion *motion;
  double after;
};

PhMotionSteps::Placed putOn(PhScene &scene, PhObject *owner,
                            const std::vector<Target> &targets, int track,
                            double time, const std::string &name) {
  PhMotionSteps::Placed result;
  if (!owner)
    return result;
  // Where it is only shown, over what the scene is, that stays as it is.
  const bool isOnlyShown = PhTimelineOwner::canPreview(owner);
  PhMotionSteps::Making making;

  // `after` is how much later than the playhead it begins.
  const auto putOwn = [&](PhTimeline &timeline, PhObject &object,
                          const Motion &motion, double after, int track) {
    const auto keys = PhKeyEdits::paste(
        timeline, ownKeysFor(motion, object), time + after,
        [&](PhTimeline &to, const PhTimelineTrack &from) {
          const int on = track >= 0
                             ? track
                             : PhTimelineOwner::trackFor(
                                   to, owner, object,
                                   from.clips[0].animation.tracks()[0].path());
          // One whose turn is yet to come waits as it begins.
          if (on >= 0 && after > 0.0) {
            auto tracks = to.tracks();
            PhTimelineTrack &its = tracks[static_cast<size_t>(on)];
            if (!its.clips.empty() && its.clipForKey(time) < 0) {
              its.clipToKeyAt(time);
              to.setTracks(std::move(tracks));
            }
          }
          return on;
        },
        [&](const std::string &) {
          return PhMotionPresets::subjectOf(object);
        });
    std::set<std::pair<int, std::string>> keyed;
    for (const PhKeyEdits::Key &key : keys)
      keyed.insert({key.track, key.path});
    for (const auto &[on, path] : keyed)
      if (!isOnlyShown)
        if (auto value = PhMotionSteps::valueAt(timeline, on, path, time))
          making.settings.push_back(
              {PhRef<PhObject>(&object), path, std::move(*value)});
    result.keys.insert(result.keys.end(), keys.begin(), keys.end());
  };

  const auto putParts = [&](PhTimeline &timeline, PhSceneNode &node,
                            const Motion &motion, double after) {
    std::vector<PhComponent *> done;
    for (size_t i = 0; i < motion.parts.size(); ++i) {
      std::vector<PhAnimationTrack> keys;
      for (const PhTimelineTrack &from : motion.keys.tracks())
        if (partOf(from) == i)
          for (const PhTimelineClip &clip : from.clips)
            keys.insert(keys.end(), clip.animation.tracks().begin(),
                        clip.animation.tracks().end());
      auto moving =
          PhOwnParts::movingFor(motion.parts[i], node, std::move(keys));
      if (!moving)
        continue;
      moving->after += after;
      if (!isOnlyShown)
        for (const PhAnimationTrack &property : moving->keys)
          moving->component->setProperty(property.path(), property.sample(0.0));
      if (!moving->path.empty()) {
        moving->beside = done;
        if (PhComponent *mover = making.put(scene, owner, timeline, node,
                                            *moving, time, result.keys))
          done.push_back(mover);
        continue;
      }
      // Nothing is known of what else it does: it is beside all there is.
      if (moving->isOnlyOne &&
          std::ranges::any_of(node.nodeComponents(), [&](PhComponent *each) {
            return moving->keyed(*each).has_value();
          })) {
        PH_LOG_WARN(
            "{} has a {} already", node.name(),
            PhTimelineOwner::componentName(*moving->component).toStdString());
        continue;
      }
      const int on = making.add(timeline, owner, node, moving->component,
                                moving->keys[0].path());
      if (on < 0) {
        PH_LOG_WARN("{}: {} cannot be animated there", node.name(),
                    moving->component->typeName());
        continue;
      }
      done.push_back(moving->component.get());
      PhTimeline copied;
      copied.addTrack(PhTimelineTrackKind::Animation, "")
          .clips.emplace_back()
          .animation.setTracks(moving->keys);
      const auto pasted = PhKeyEdits::paste(
          timeline, copied, time + moving->after,
          [on](PhTimeline &, PhTimelineTrack &) { return on; });
      result.keys.insert(result.keys.end(), pasted.begin(), pasted.end());
    }
  };

  std::vector<PhLayer *> drawn, looking;
  const auto putAll = [&](PhTimeline &timeline, PhObject &object,
                          const Motion &motion, double after, int track) {
    putOwn(timeline, object, motion, after, track);
    auto *node = dynamic_cast<PhSceneNode *>(&object);
    if (node && !node->isLockedInHierarchy())
      putParts(timeline, *node, motion, after);
    if (motion.drawing) {
      PhShapeMotions::Own drawing = *motion.drawing;
      drawing.after += after;
      PhShapeMotions::put(timeline, owner, object, drawing, time, drawn,
                          result.keys, making.settings);
    }
    if (motion.looks) {
      PhShapeLooks::Own looks = *motion.looks;
      looks.after += after;
      PhShapeLooks::put(timeline, owner, object, looks, time, looking,
                        result.keys, making);
    }
    if (node)
      for (const auto &[text, as] :
           textsFor(motion, *node, [&](const PhSceneNode &each) {
             return std::ranges::any_of(targets, [&](const Target &target) {
               return target.object == &each;
             });
           }))
        // That of a prefab is as that has it.
        if (as->looks && !text->hasFlag(PhNodeFlag::OfPrefab))
          PhShapeLooks::put(timeline, owner, *text, *as->looks, time, looking,
                            result.keys, making);
  };

  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        for (const Target &target : targets)
          putAll(timeline, *target.object, *target.motion, target.after, track);
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace

PhMotionSteps::Placed placed(PhScene &scene, PhObject *owner,
                             const std::vector<std::string> &objectIds,
                             const Motion &motion, int track, double time,
                             const std::string &name) {
  std::vector<PhObject *> objects;
  for (const std::string &id : objectIds)
    if (PhObject *object = scene.findObjectById(id);
        object && std::ranges::find(objects, object) == objects.end())
      objects.push_back(object);
  std::vector<Target> targets;
  if (motion.layers.empty()) {
    for (PhObject *object : objects)
      targets.push_back({object, &motion, 0.0});
    return putOn(scene, owner, targets, track, time, name);
  }
  const auto on = assigned(motion, objects);
  for (size_t i = 0; i < on.size(); ++i)
    if (on[i])
      targets.push_back({on[i], &motion.layers[i], motion.layers[i].after});
  if (targets.size() < on.size())
    PH_LOG_WARN("{} of the {} layers of the motion have nothing they could go "
                "on",
                on.size() - targets.size(), on.size());
  return putOn(scene, owner, targets, -1, time, name);
}

PhMotionSteps::Placed placedOn(PhScene &scene, PhObject *owner,
                               const std::vector<std::string> &objectIds,
                               const Motion &motion, double time,
                               const std::string &name) {
  std::vector<Target> targets;
  for (size_t i = 0; i < std::min(objectIds.size(), motion.layers.size()); ++i)
    if (PhObject *object = scene.findObjectById(objectIds[i]))
      targets.push_back({object, &motion.layers[i], motion.layers[i].after});
  return putOn(scene, owner, targets, -1, time, name);
}

bool hasSides(const PhTimeline &timeline, const PhKeyEdits::Keys &keys) {
  PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  bool any = false;
  eachOf(copied, [&](const PhAnimationTrack &property) {
    any = any || isOpen(property);
    return true;
  });
  return any;
}

bool comesTo(const PhTimeline &timeline, const PhKeyEdits::Keys &keys,
             const PhMotionPresets::Subject &subject) {
  constexpr int kCertain = 100;
  PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  int sides = 0;
  eachOf(copied, [&](const PhAnimationTrack &property) {
    if (!isOpen(property)) {
      // One that is known says it for all.
      for (const PhReplacedKeys &what : property.replaced())
        if (const auto *preset = PhMotionPresets::find(what.by))
          sides += preset->kind == PhMotionPresets::Kind::In    ? 1
                   : preset->kind == PhMotionPresets::Kind::Out ? -1
                                                                : 0;
      return true;
    }
    for (const auto *value : {&subject.opacity, &subject.position,
                              &subject.scale, &subject.rotation}) {
      if (!*value || (*value)->path != property.path())
        continue;
      const auto &own =
          (*value)->own.empty() ? (*value)->numbers : (*value)->own;
      if (own.size() != property.channels().size())
        continue;
      // Nothing is by itself not to be seen.
      if (value == &subject.opacity || value == &subject.scale) {
        const auto isNothing = [&](double time) {
          return std::ranges::all_of(
              property.channels(), [&](const PhAnimationChannel &channel) {
                return std::abs(channel.evaluate(time)) < 1e-3;
              });
        };
        const bool first = isNothing(property.channels()[0].startTime());
        const bool last = isNothing(property.endTime());
        if (first != last)
          sides += first ? kCertain : -kCertain;
      }
      const auto isAt = [&](double time) {
        for (size_t c = 0; c < own.size(); ++c)
          if (std::abs(property.channels()[c].evaluate(time) - own[c]) >
              1e-3 * std::max(1.0, std::abs(own[c])))
            return false;
        return true;
      };
      sides += static_cast<int>(isAt(property.endTime())) -
               static_cast<int>(isAt(0.0));
    }
    return true;
  });
  return sides > 0;
}

std::vector<Saved> all() {
  std::vector<Saved> found;
  std::error_code none;
  for (fs::directory_iterator it(folder(), none), end; !none && it != end;
       it.increment(none)) {
    if (!isHere(it->path()))
      continue;
    const std::string id = PhFilePath::toUtf8(it->path());
    const auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
    if (document && document->isObject() &&
        (document->find(kMotion) || document->find(kLayers)))
      found.push_back(
          {id, document->value(kName, PhFilePath::toUtf8(it->path().stem()))});
  }
  std::ranges::sort(found, [](const Saved &a, const Saved &b) {
    const std::string one = PhString::toLower(a.name),
                      other = PhString::toLower(b.name);
    return std::tie(one, a.id) < std::tie(other, b.id);
  });
  return found;
}

bool has(const std::string &name) {
  return !fileName(name).empty() && isHere(fileOf(name));
}

namespace {

// What a file has of how something looks.
PhArchive savedOf(const PhShapeLooks::Own &own) {
  PhArchive saved = PhArchive::object({{kAfter, own.after},
                                       {kSide, own.side},
                                       {kFontSize, own.fontSize},
                                       {kKeys, savedKeys(own.keys)}});
  for (const PhShapeLooks::Own::Modifier &modifier : own.modifiers)
    saved[kModifiers].push(PhArchive::object(
        {{kTarget, modifier.target}, {kComponent, modifier.component}}));
  for (const PhShapeLooks::Own::Paint &paint : own.paints)
    saved[kPaints].push(PhArchive::object(
        {{kTarget, paint.target}, {kComponent, paint.component}}));
  if (own.outline.isObject())
    saved[kOutline] = own.outline;
  return saved;
}
std::optional<PhShapeLooks::Own> looksFrom(const PhArchive *looks) {
  if (!looks || !looks->isObject())
    return std::nullopt;
  PhShapeLooks::Own own;
  own.after = looks->value(kAfter, 0.0);
  own.side = looks->value(kSide, 0.0);
  own.fontSize = looks->value(kFontSize, 0.0);
  if (const PhArchive *all = looks->find(kModifiers); all && all->isArray())
    for (const PhArchive &modifier : all->elements())
      own.modifiers.push_back(
          {modifier.value(kTarget, ""),
           modifier.value(kComponent, PhArchive::object())});
  if (const PhArchive *all = looks->find(kPaints); all && all->isArray())
    for (const PhArchive &paint : all->elements())
      own.paints.push_back({paint.value(kTarget, ""),
                            paint.value(kComponent, PhArchive::object())});
  if (const PhArchive *outline = looks->find(kOutline);
      outline && outline->isObject())
    own.outline = *outline;
  const bool isAny = readKeys(own.keys, looks->find(kKeys)) &&
                     own.after >= 0.0 &&
                     (std::ranges::any_of(own.keys.tracks(), hasKeys) ||
                      !own.modifiers.empty() || own.outline.isObject());
  return isAny ? std::optional(std::move(own)) : std::nullopt;
}

// And of one layer.
PhArchive savedOf(const Motion &motion) {
  PhArchive saved = PhArchive::object();
  saved[kMotion] = savedKeys(motion.keys);
  for (const PhOwnParts::Part &part : motion.parts)
    saved[kParts].push(PhArchive::object(
        {{kName, part.name}, {kComponent, part.component}, {kOf, part.of}}));
  if (const auto &own = motion.drawing)
    saved[kDrawing] = PhArchive::object({{kAfter, own->after},
                                         {kComes, own->comes},
                                         {kLineOnlyThere, own->isLineOnlyThere},
                                         {kHasFill, own->hasFill},
                                         {kKeys, savedKeys(own->keys)}});
  if (motion.looks)
    saved[kLooks] = savedOf(*motion.looks);
  for (const Motion::Text &text : motion.texts) {
    PhArchive its = PhArchive::object({{kName, text.name}});
    if (text.looks)
      its[kLooks] = savedOf(*text.looks);
    saved[kTexts].push(std::move(its));
  }
  return saved;
}
std::optional<Motion> motionFrom(const PhArchive &saved) {
  Motion motion;
  if (!readKeys(motion.keys, saved.find(kMotion)))
    return std::nullopt;
  if (const PhArchive *parts = saved.find(kParts); parts && parts->isArray())
    for (const PhArchive &part : parts->elements())
      motion.parts.push_back({part.value(kName, ""),
                              part.value(kComponent, PhArchive::object()),
                              part.value(kOf, PhArchive::object())});
  if (const PhArchive *drawing = saved.find(kDrawing);
      drawing && drawing->isObject()) {
    PhShapeMotions::Own own;
    own.after = drawing->value(kAfter, 0.0);
    own.comes = drawing->value(kComes, true);
    own.isLineOnlyThere = drawing->value(kLineOnlyThere, false);
    own.hasFill = drawing->value(kHasFill, false);
    if (readKeys(own.keys, drawing->find(kKeys)) && own.after >= 0.0 &&
        std::ranges::any_of(own.keys.tracks(), hasKeys))
      motion.drawing = std::move(own);
  }
  motion.looks = looksFrom(saved.find(kLooks));
  if (const PhArchive *texts = saved.find(kTexts); texts && texts->isArray())
    for (const PhArchive &text : texts->elements())
      if (text.isObject())
        motion.texts.push_back(
            {text.value(kName, ""), looksFrom(text.find(kLooks))});
  auto tracks = motion.keys.tracks();
  std::erase_if(tracks, [&](const PhTimelineTrack &track) {
    const auto part = partOf(track);
    return !hasKeys(track) || (part && *part >= motion.parts.size());
  });
  if (tracks.empty() && !motion.drawing && !isMoving(motion.looks))
    return std::nullopt;
  motion.keys.setTracks(std::move(tracks));
  return motion;
}

} // namespace
std::optional<Motion> read(const std::string &id) {
  if (!isHere(PhFilePath::fromUtf8(id)))
    return std::nullopt;
  const auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
  if (!document || !document->isObject())
    return std::nullopt;
  const PhArchive *layers = document->find(kLayers);
  if (!layers)
    return motionFrom(*document);
  Motion several;
  several.isRooted = document->value(kRooted, false);
  if (layers->isArray())
    for (const PhArchive &layer : layers->elements())
      if (auto one = layer.isObject() ? motionFrom(layer) : std::nullopt) {
        one->name = layer.value(kName, "");
        one->after = layer.value(kAfter, 0.0);
        if (one->after >= 0.0)
          several.layers.push_back(std::move(*one));
      }
  // Without the first of them the others are under none.
  if (layers->size() != several.layers.size())
    several.isRooted = false;
  if (several.layers.size() < 2)
    return several.layers.empty() ? std::nullopt
                                  : std::optional(several.layers[0]);
  return several;
}
std::string save(const Motion &motion, const std::string &name,
                 std::string &error) {
  if (fileName(name).empty()) {
    error = "A motion needs a name";
    return {};
  }
  const fs::path file = fileOf(name);
  const std::string id = PhFilePath::toUtf8(file);
  std::error_code failed;
  fs::create_directories(folder(), failed);
  if (fs::exists(file, failed) && !PhFile::moveToTrash(id)) {
    error = "The motion " + name + " there is could not be moved to the trash";
    return {};
  }
  PhArchive document =
      motion.layers.empty() ? savedOf(motion) : PhArchive::object();
  document[kName] = PhString::trim(name);
  if (!motion.layers.empty())
    document[kRooted] = motion.isRooted;
  for (const Motion &layer : motion.layers) {
    PhArchive saved = savedOf(layer);
    saved[kName] = layer.name;
    saved[kAfter] = layer.after;
    document[kLayers].push(std::move(saved));
  }
  if (!PhArchiveFile::write(id, std::move(document), PhArchive::Format::TOML)) {
    error = id + " could not be written";
    return {};
  }
  return id;
}

bool remove(const std::string &id) {
  return isHere(PhFilePath::fromUtf8(id)) && PhFile::moveToTrash(id);
}

} // namespace PhOwnMotions
