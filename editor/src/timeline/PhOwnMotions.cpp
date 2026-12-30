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
#include <serialization/PhArchiveFile.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <map>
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
constexpr const char *kDrawing = "drawing";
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

std::optional<Motion> made(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys, bool comesTo,
                           const ComponentOf &componentOf) {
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
  if (tracks.empty() && !motion.drawing)
    return std::nullopt;
  motion.keys.setTracks(std::move(tracks));
  return motion;
}

bool takes(const Motion &motion, PhObject &object) {
  return std::ranges::any_of(motion.parts,
                             [&](const PhOwnParts::Part &part) {
                               return PhOwnParts::fits(part, object);
                             }) ||
         (motion.drawing && !PhShapeMotions::shapesOf(object).empty()) ||
         !ownKeysFor(motion, object).tracks().empty();
}

PhMotionSteps::Placed placed(PhScene &scene, PhObject *owner,
                             const std::vector<std::string> &objectIds,
                             const Motion &motion, int track, double time,
                             const std::string &name) {
  PhMotionSteps::Placed result;
  if (!owner)
    return result;
  // Where it is only shown, over what the scene is, that stays as it is.
  const bool isOnlyShown = PhTimelineOwner::canPreview(owner);
  PhMotionSteps::Making making;

  const auto putOwn = [&](PhTimeline &timeline, PhObject &object) {
    const auto keys = PhKeyEdits::paste(
        timeline, ownKeysFor(motion, object), time,
        [&](PhTimeline &to, const PhTimelineTrack &from) {
          return track >= 0 ? track
                            : PhTimelineOwner::trackFor(
                                  to, owner, object,
                                  from.clips[0].animation.tracks()[0].path());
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

  const auto putParts = [&](PhTimeline &timeline, PhSceneNode &node) {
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

  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        std::set<PhObject *> done;
        std::vector<PhLayer *> drawn;
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          if (!object || !done.insert(object).second)
            continue;
          putOwn(timeline, *object);
          auto *node = dynamic_cast<PhSceneNode *>(object);
          if (node && !node->isLockedInHierarchy())
            putParts(timeline, *node);
          if (motion.drawing)
            PhShapeMotions::put(timeline, owner, *object, *motion.drawing, time,
                                drawn, result.keys, making.settings);
        }
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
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
    if (document && document->isObject() && document->find(kMotion))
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

std::optional<Motion> read(const std::string &id) {
  if (!isHere(PhFilePath::fromUtf8(id)))
    return std::nullopt;
  const auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
  Motion motion;
  if (!document || !document->isObject() ||
      !readKeys(motion.keys, document->find(kMotion)))
    return std::nullopt;
  if (const PhArchive *parts = document->find(kParts);
      parts && parts->isArray())
    for (const PhArchive &part : parts->elements())
      motion.parts.push_back({part.value(kName, ""),
                              part.value(kComponent, PhArchive::object()),
                              part.value(kOf, PhArchive::object())});
  if (const PhArchive *drawing = document->find(kDrawing);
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
  auto tracks = motion.keys.tracks();
  std::erase_if(tracks, [&](const PhTimelineTrack &track) {
    const auto part = partOf(track);
    return !hasKeys(track) || (part && *part >= motion.parts.size());
  });
  if (tracks.empty() && !motion.drawing)
    return std::nullopt;
  motion.keys.setTracks(std::move(tracks));
  return motion;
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
  PhArchive document = PhArchive::object();
  document[kName] = PhString::trim(name);
  document[kMotion] = savedKeys(motion.keys);
  for (const PhOwnParts::Part &part : motion.parts)
    document[kParts].push(PhArchive::object(
        {{kName, part.name}, {kComponent, part.component}, {kOf, part.of}}));
  if (const auto &own = motion.drawing)
    document[kDrawing] =
        PhArchive::object({{kAfter, own->after},
                           {kComes, own->comes},
                           {kLineOnlyThere, own->isLineOnlyThere},
                           {kHasFill, own->hasFill},
                           {kKeys, savedKeys(own->keys)}});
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
