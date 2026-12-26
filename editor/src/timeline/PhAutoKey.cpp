#include "timeline/PhAutoKey.hpp"

#include "timeline/PhClipTimeline.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <command/PhCommandGroup.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhNode.hpp>
#include <core/PhObject.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace {

// Edits one after the other that are one step have one of these too.
constexpr uint64_t kMergeKey = 1;

PhScene *sceneOf(PhObject &object) {
  const auto *node =
      dynamic_cast<const PhSceneNode *>(PhTimelineOwner::nodeOf(&object));
  return node ? node->scene() : nullptr;
}

// The owner aimed at where it can take keys of `object`; null otherwise.
PhObject *ownerFor(const PhAutoKey::Aim &aim, PhObject &object) {
  PhScene *scene = sceneOf(object);
  if (!scene || scene->id() != aim.sceneId)
    return nullptr;
  PhObject *owner = scene->findObjectById(aim.ownerId);
  if (!owner || !PhTimelineOwner::hasShown(owner) ||
      PhTimelineOwner::playingOf(owner) ||
      !PhTimelineOwner::reaches(*scene, owner, object))
    return nullptr;
  const auto clip = PhTimelineOwner::clipOf(owner);
  return clip && PhTimelineOwner::isImported(*clip) ? nullptr : owner;
}

bool hasKeys(const PhTimelineTrack &track, const std::string &path) {
  return std::ranges::any_of(track.clips, [&](const PhTimelineClip &clip) {
    return std::ranges::any_of(
        clip.animation.tracks(),
        [&](const PhAnimationTrack &keys) { return keys.path() == path; });
  });
}

// Of the tracks for `object` the one that has keys at `path`, or else the
// first; -1 when there is none.
int trackOf(const PhTimeline &timeline, const PhObject &object,
            const std::string &path) {
  int found = -1;
  const auto &tracks = timeline.tracks();
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (tracks[i].kind != PhTimelineTrackKind::Animation ||
        tracks[i].target != object.id())
      continue;
    if (hasKeys(tracks[i], path))
      return static_cast<int>(i);
    if (found < 0)
      found = static_cast<int>(i);
  }
  return found;
}

// Something is switched off to see the rest, more often than to have it go:
// that is keyed by hand first.
bool isSwitch(const std::string &path) {
  return path == "active" || path == "enabled";
}

bool keyChange(PhTimeline &timeline, PhObject *owner, PhObject &object,
               const PhKeyables::Change &change, double time) {
  const auto *host = dynamic_cast<const PhAnimationHost *>(owner);
  int track = host ? PhClipTimeline::objectTrack(timeline, *host, object)
                   : trackOf(timeline, object, change.path);
  const auto at = [&](int i) -> const PhTimelineTrack & {
    return timeline.tracks()[static_cast<size_t>(i)];
  };
  const bool isKeyed = track >= 0 && hasKeys(at(track), change.path);
  if (!isKeyed && isSwitch(change.path))
    return false;
  if (track < 0 && host)
    return false;
  if (track < 0) {
    timeline
        .addTrack(PhTimelineTrackKind::Animation,
                  PhTimelineOwner::targetName(&object).toStdString())
        .target = object.id();
    track = static_cast<int>(timeline.tracks().size()) - 1;
  }
  if (!PhTimelineEdits::addKey(timeline, track, time, change.path,
                               change.typeName, change.now))
    return false;
  if (isKeyed || !change.before.isValid())
    return true;
  const int clip = PhTimelineEdits::clipForKey(timeline, track, time);
  if (const double start =
          clip < 0 ? time : at(track).clips[static_cast<size_t>(clip)].start;
      start < time)
    PhTimelineEdits::addKey(timeline, track, start, change.path,
                            change.typeName, change.before);
  return true;
}

} // namespace

void PhAutoKey::aimAt(std::optional<Aim> aim) {
  std::lock_guard lock(_mutex);
  _aim = std::move(aim);
}

std::optional<PhAutoKey::Aim> PhAutoKey::aim() const {
  std::lock_guard lock(_mutex);
  return _aim;
}

bool PhAutoKey::follows(PhObject &object, std::string_view property) {
  const auto at = aim();
  return at && ownerFor(*at, object) &&
         PhKeyables::keyableAt(object, std::string(property)).has_value();
}

std::unique_ptr<PhCommand> PhAutoKey::after(const PhCommand &done) {
  const auto at = aim();
  if (!at)
    return nullptr;
  struct Edited {
    PhObject *object;
    std::string property;
    PhVariant before;
  };
  std::vector<Edited> all;
  PhObject *owner = nullptr;
  done.forEachEdit([&](PhObject &object, const std::string &property,
                       const PhVariant &before) {
    // Of one that was set twice, what it was at first.
    if (std::ranges::any_of(all, [&](const Edited &edit) {
          return edit.object == &object && edit.property == property;
        }))
      return;
    if (PhObject *its = ownerFor(*at, object)) {
      owner = its;
      all.push_back({&object, property, before});
    }
  });
  if (!owner)
    return nullptr;

  auto edits = PhTimelineOwner::edited(
      *sceneOf(*all.front().object), owner,
      [&](PhScene &, PhTimeline &timeline) {
        bool any = false;
        for (const Edited &edit : all)
          for (const PhKeyables::Change &change :
               PhKeyables::changesOf(*edit.object, edit.property, edit.before))
            any |= keyChange(timeline, owner, *edit.object, change, at->time);
        return any;
      });
  auto keys = std::make_unique<PhCommandGroup>("Auto Key");
  std::unique_ptr<PhCommand> only;
  for (PhScenePropertyEdit &edit : edits) {
    PhObject *target = edit.target.get();
    if (const auto *node = dynamic_cast<const PhNode *>(target);
        !target || (node && node->isPropertyLocked(edit.name)))
      continue;
    auto command = std::make_unique<PhSetPropertyCommand>(
        target, std::move(edit.name), std::move(edit.value), kMergeKey);
    if (edits.size() == 1)
      only = std::move(command);
    else
      keys->add(std::move(command));
  }
  if (only || keys->isEmpty())
    return only;
  return keys;
}
