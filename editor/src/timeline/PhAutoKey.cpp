#include "timeline/PhAutoKey.hpp"

#include "timeline/PhClipTimeline.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhPreviewValues.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandGroup.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhNode.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/PhTimelineHost.hpp>

#include <algorithm>
#include <set>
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

int trackOf(PhTimeline &timeline, PhObject *owner, const PhObject &object,
            const std::string &path) {
  const auto *host = dynamic_cast<const PhAnimationHost *>(owner);
  return host ? PhClipTimeline::objectTrack(timeline, *host, object)
              : PhTimelineOwner::trackOf(timeline, object, path);
}

bool hasKeys(PhTimeline &timeline, PhObject *owner, const PhObject &object,
             const std::string &path) {
  const int track = trackOf(timeline, owner, object, path);
  return track >= 0 && timeline.tracks()[static_cast<size_t>(track)].keys(path);
}

// The name an edit of `property` is keyed by. A gizmo turns the "rotation",
// which the panel has as "eulerAngles": keys of both would take turns. The one
// that has keys, or else the one of the panel.
std::string keyedAs(PhTimeline &timeline, PhObject *owner,
                    const PhObject &object, const std::string &property) {
  if (!object.typeInfo() || property.find('.') != std::string::npos)
    return property;
  const auto names = PhPreviewValues::namesOf(object, property);
  std::string inPanel = property;
  for (const PhTypeInfo *type : object.typeInfo()->lineage())
    for (const PhPropertyInfo &each : type->properties()) {
      const auto others = PhPreviewValues::namesOf(object, each.name());
      if (!each.meta(PhMeta::EditorVisible) ||
          std::ranges::find_first_of(others, names) == others.end())
        continue;
      if (hasKeys(timeline, owner, object, each.name()))
        return each.name();
      if (!each.meta(PhMeta::SavedAs).empty())
        inPanel = each.name();
    }
  return inPanel;
}

// Something is switched off to see the rest, more often than to have it go:
// that is keyed by hand first.
bool isSwitch(const std::string &path) {
  return path == "active" || path == "enabled";
}

bool keyChange(PhTimeline &timeline, PhObject *owner, PhObject &object,
               const PhKeyables::Change &change, double time) {
  int track = trackOf(timeline, owner, object, change.path);
  const auto at = [&](int i) -> const PhTimelineTrack & {
    return timeline.tracks()[static_cast<size_t>(i)];
  };
  const bool isKeyed = track >= 0 && at(track).keys(change.path);
  if (!isKeyed && isSwitch(change.path))
    return false;
  if (track < 0)
    track = PhTimelineOwner::trackFor(timeline, owner, object, change.path);
  if (track < 0)
    return false;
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

bool isRecorded(PhObject &object, const std::string &property) {
  if (!PhAnimationPreview::over(object))
    return false;
  const auto all = sceneOf(object)->collectObjects();
  return std::ranges::any_of(all, [&](PhObject *each) {
    const auto *timeline = PhTimelineHost::of(each);
    return timeline && timeline->player().isRecorded(object, property);
  });
}

// What is recorded is keys once that is over, and the scene has its own.
std::unique_ptr<PhCommand> keepOwnOfRecorded(const PhCommand &done) {
  auto keep = std::make_unique<PhCommandGroup>("Record");
  std::set<std::pair<PhObject *, std::string>> seen;
  done.forEachEdit([&](PhObject &object, const std::string &property,
                       const PhVariant &, const PhVariant &own) {
    // Of one that was set twice, what it was at first.
    if (isRecorded(object, property) && seen.emplace(&object, property).second)
      keep->add(PhAnimationPreview::keepOwnCommand(object, property, own));
  });
  if (keep->isEmpty())
    return nullptr;
  return keep;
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
  if (auto keep = keepOwnOfRecorded(done))
    return keep;
  const auto at = aim();
  if (!at)
    return nullptr;
  struct Edited {
    PhObject *object;
    std::string property;
    PhVariant before;
    PhVariant own;
    bool isKeyed = false;
  };
  std::vector<Edited> all;
  PhObject *owner = nullptr;
  done.forEachEdit([&](PhObject &object, const std::string &property,
                       const PhVariant &before, const PhVariant &own) {
    // Of one that was set twice, what it was at first.
    if (std::ranges::any_of(all, [&](const Edited &edit) {
          return edit.object == &object && edit.property == property;
        }))
      return;
    if (PhObject *its = ownerFor(*at, object)) {
      owner = its;
      all.push_back({&object, property, before, own});
    }
  });
  if (!owner)
    return nullptr;

  auto edits = PhTimelineOwner::edited(
      *sceneOf(*all.front().object), owner,
      [&](PhScene &, PhTimeline &timeline) {
        bool any = false;
        for (Edited &edit : all) {
          PhObject &object = *edit.object;
          const std::string as =
              keyedAs(timeline, owner, object, edit.property);
          const PhVariant before =
              as == edit.property ? edit.before
                                  : PhPreviewValues::readAs(
                                        object, edit.property, edit.before, as);
          const auto changes = PhKeyables::changesOf(object, as, before);
          const auto keyed =
              std::ranges::count_if(changes, [&](const auto &change) {
                return keyChange(timeline, owner, object, change, at->time);
              });
          edit.isKeyed = keyed > 0 && keyed == std::ssize(changes);
          any |= keyed > 0;
        }
        return any;
      });
  auto keys = std::make_unique<PhCommandGroup>("Auto Key");
  std::unique_ptr<PhCommand> only;
  // Of what is only shown, the clip was changed and not the scene.
  const bool isShown = PhAnimationPreview::over(*all.front().object);
  for (PhScenePropertyEdit &edit : edits) {
    PhObject *target = edit.target.get();
    if (const auto *node = dynamic_cast<const PhNode *>(target);
        !target || (node && node->isPropertyLocked(edit.name)))
      continue;
    auto command = std::make_unique<PhSetPropertyCommand>(
        target, std::move(edit.name), std::move(edit.value), kMergeKey);
    if (edits.size() == 1 && !isShown)
      only = std::move(command);
    else
      keys->add(std::move(command));
  }
  if (only || keys->isEmpty())
    return only;
  if (isShown)
    for (Edited &edit : all)
      if (edit.isKeyed)
        keys->add(PhAnimationPreview::keepOwnCommand(
            *edit.object, std::move(edit.property), std::move(edit.own)));
  return keys;
}
