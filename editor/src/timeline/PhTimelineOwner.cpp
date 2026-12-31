#include "timeline/PhTimelineOwner.hpp"

#include "timeline/PhClipTimeline.hpp"
#include "timeline/PhFlowingKeys.hpp"
#include <animation/PhAnimationClip.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <graph/nodes/animation/PhAnimationNode.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/PhTimelineHost.hpp>

#include <algorithm>
#include <utility>

namespace PhTimelineOwner {

namespace {

// Whether a Timeline has a track for a node, or for something on it.
bool animates(PhScene &scene, PhObject *timeline, const PhObject *node) {
  return std::ranges::any_of(
      timelineOf(timeline).tracks(), [&](const PhTimelineTrack &track) {
        return track.kind == PhTimelineTrackKind::Animation &&
               !track.target.empty() &&
               nodeOf(scene.findObjectById(track.target)) == node;
      });
}

// Of a component; a graph's Animation node only gives out values.
PhScene *sceneOf(PhObject *owner) {
  const auto *component = dynamic_cast<const PhComponent *>(owner);
  const PhSceneNode *node = component ? component->ownerNode() : nullptr;
  return node ? node->scene() : nullptr;
}

} // namespace

bool isTimeline(PhObject *obj) { return PhTimelineHost::of(obj) != nullptr; }

bool playsClips(PhObject *obj) {
  return dynamic_cast<PhAnimationHost *>(obj) ||
         dynamic_cast<PhAnimationNode *>(obj);
}

std::shared_ptr<PhAnimationClipResource> clipOf(PhObject *obj) {
  if (auto *host = dynamic_cast<PhAnimationHost *>(obj)) {
    if (auto clip = std::dynamic_pointer_cast<PhAnimationClipResource>(
            host->current() ? host->current() : host->clip().shared()))
      return clip;
    const auto all = clipsOf(*host);
    return all.empty() ? nullptr : all.front();
  }
  if (auto *node = dynamic_cast<PhAnimationNode *>(obj))
    return node->clip().shared();
  return nullptr;
}

std::vector<std::shared_ptr<PhAnimationClipResource>>
clipsOf(const PhAnimationHost &host) {
  std::vector<std::shared_ptr<PhAnimationClipResource>> all;
  const auto add = [&](std::shared_ptr<PhAnimationClipResource> clip) {
    if (clip && std::ranges::find(all, clip) == all.end())
      all.push_back(std::move(clip));
  };
  for (const auto &each : host.playableClips())
    if (const auto *space =
            dynamic_cast<const PhBlendSpaceResource *>(each.get()))
      for (const PhBlendSpacePoint &point : space->points())
        add(point.clip.shared());
    else
      add(std::dynamic_pointer_cast<PhAnimationClipResource>(each));
  return all;
}

std::shared_ptr<PhTimelineResource> timelineAssetOf(PhObject *obj) {
  if (auto *timeline = PhTimelineHost::of(obj))
    return timeline->timelineResource().shared();
  return nullptr;
}

bool isImported(const PhAnimationClipResource &clip) {
  return PhResourceContainer::ownerOf(clip) != nullptr;
}

PhObject *nodeOf(PhObject *obj) {
  if (auto *component = dynamic_cast<PhComponent *>(obj))
    if (PhSceneNode *node = component->ownerNode())
      return node;
  return obj;
}

PhTimeline timelineOf(PhObject *owner) {
  if (const auto asset = timelineAssetOf(owner))
    return *asset->timeline();
  if (auto *timeline = PhTimelineHost::of(owner))
    return timeline->player().activeTimeline();
  if (const auto clip = clipOf(owner))
    return PhClipTimeline::of(*clip->clip(),
                              dynamic_cast<PhAnimationHost *>(owner));
  return {};
}

bool canPreview(PhObject *owner) {
  const PhScene *scene = sceneOf(owner);
  return scene && scene->sceneState() == PhScene::SceneState::Stopped;
}

PhAnimationPreview *previewOf(PhObject *owner) {
  const PhScene *scene = sceneOf(owner);
  return scene && scene->animationPreview().isShowing() &&
                 scene->animationPreview().shown() == owner
             ? &scene->animationPreview()
             : nullptr;
}

void endPreview(PhScene &scene) {
  if (auto *timeline = PhTimelineHost::of(scene.animationPreview().shown()))
    timeline->pause();
  scene.animationPreview().end();
}

void scrub(PhObject *owner, double time) {
  if (auto *timeline = PhTimelineHost::of(owner)) {
    timeline->setTime(time);
    timeline->evaluateNow();
  } else if (auto *host = dynamic_cast<PhAnimationHost *>(owner)) {
    // Of a blend space the clip whose keys are shown.
    if (const auto clip = clipOf(owner);
        clip != host->current() && !host->playing())
      host->show(clip);
    // Standing still, the scene is not to become what the clip has.
    if (canPreview(owner)) {
      sceneOf(owner)->animationPreview().show(*host, time);
      return;
    }
    host->setTime(time);
    host->evaluateNow();
  }
}

bool playingOf(PhObject *owner) {
  if (auto *timeline = PhTimelineHost::of(owner))
    return timeline->playing();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->playing();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->running();
  return false;
}

bool recordingOf(PhObject *owner) {
  const auto *timeline = PhTimelineHost::of(owner);
  return timeline && timeline->recording();
}

double timeOf(PhObject *owner) {
  if (auto *timeline = PhTimelineHost::of(owner))
    return timeline->time();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->time();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->time();
  return 0.0;
}

bool loopOf(PhObject *owner) {
  if (auto *timeline = PhTimelineHost::of(owner))
    return timeline->loop();
  const auto clip = clipOf(owner);
  return clip && clip->loop();
}

QString displayName(PhObject *obj) {
  const PhObject *named = nodeOf(obj);
  const std::string &name = named->name();
  return QString::fromStdString(name.empty() ? named->id() : name);
}

QString componentName(const PhObject &component) {
  QString type = QString::fromStdString(component.typeName());
  for (const char *suffix : {"Component3d", "Component2d", "LayerComponent"})
    if (type.endsWith(QLatin1String(suffix)))
      type.chop(static_cast<int>(qstrlen(suffix)));
  return type;
}

QString targetName(PhObject *obj) {
  return dynamic_cast<PhComponent *>(obj)
             ? displayName(obj) + QStringLiteral(" › ") + componentName(*obj)
             : displayName(obj);
}
bool hasShown(PhObject *owner) { return isTimeline(owner) || clipOf(owner); }

namespace {

// That behind one of what is selected; `shownId` is what was shown until then.
PhObject *ownerOf(PhScene &scene, const std::string &objectId,
                  const std::string &shownId) {
  PhObject *obj = scene.findObjectById(objectId);
  if (!obj || isTimeline(obj) || playsClips(obj))
    return obj;
  auto *selectedNode = dynamic_cast<PhSceneNode *>(nodeOf(obj));
  if (!selectedNode)
    return nullptr;
  for (PhComponent *component : selectedNode->nodeComponents())
    if (isTimeline(component))
      return component;
  PhObject *shown = scene.findObjectById(shownId);
  if (!isTimeline(shown) || !animates(scene, shown, selectedNode))
    shown = nullptr;
  // What is recorded is taken hold of while it is.
  if (shown && recordingOf(shown))
    return shown;
  for (PhSceneNode *node = selectedNode; node; node = node->parentNode())
    for (PhComponent *component : node->nodeComponents())
      if (playsClips(component))
        return component;
  if (shown)
    return shown;
  for (PhObject *each : scene.collectObjects())
    if (isTimeline(each) && animates(scene, each, selectedNode))
      return each;
  return nullptr;
}

} // namespace

PhObject *findOwner(PhScene &scene, const Selected &selected) {
  PhObject *owner = ownerOf(scene, selected.objectId, selected.ownerId);
  for (size_t i = 0; !owner && i < selected.otherIds.size(); ++i)
    owner = ownerOf(scene, selected.otherIds[i], selected.ownerId);
  return owner;
}

int trackOf(const PhTimeline &timeline, const PhObject &object,
            const std::string &path) {
  int found = -1;
  const auto &tracks = timeline.tracks();
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (tracks[i].kind != PhTimelineTrackKind::Animation ||
        tracks[i].target != object.id())
      continue;
    if (tracks[i].keys(path))
      return static_cast<int>(i);
    if (found < 0)
      found = static_cast<int>(i);
  }
  return found;
}

int trackFor(PhTimeline &timeline, PhObject *owner, PhObject &object,
             const std::string &path) {
  if (const auto *host = dynamic_cast<const PhAnimationHost *>(owner))
    return PhClipTimeline::objectTrack(timeline, *host, object);
  if (!isTimeline(owner))
    return -1;
  if (const int track = trackOf(timeline, object, path); track >= 0)
    return track;
  timeline
      .addTrack(PhTimelineTrackKind::Animation,
                targetName(&object).toStdString())
      .target = object.id();
  return static_cast<int>(timeline.tracks().size()) - 1;
}

bool reaches(PhScene &scene, PhObject *owner, PhObject &object) {
  if (owner == &object)
    return false;
  if (const auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->pathOf(object).has_value();
  const PhObject *node = nodeOf(&object);
  return isTimeline(owner) &&
         (nodeOf(owner) == node || animates(scene, owner, node));
}

std::vector<PhScenePropertyEdit> edited(PhScene &scene, PhObject *owner,
                                        const Edit &edit) {
  if (isTimeline(owner)) {
    const auto asset = timelineAssetOf(owner);
    PhObject *held = asset ? asset.get() : owner;
    const auto now = held->getProperty("timeline").getAs<PhTimeline>();
    if (!now)
      return {};
    PhTimeline timeline = *now;
    if (!edit(scene, timeline))
      return {};
    PhFlowingKeys::fit(timeline);
    return {{PhRef<PhObject>(held), "timeline",
             PhVariant(std::make_shared<PhTimeline>(std::move(timeline)))}};
  }

  const auto clip = clipOf(owner);
  if (!clip || isImported(*clip))
    return {};
  const auto now = clip->clip();
  const auto *host = dynamic_cast<PhAnimationHost *>(owner);
  PhTimeline timeline = PhClipTimeline::toEdit(*now, host);
  if (!edit(scene, timeline))
    return {};
  // All of its tracks are as long as the clip, which a key past its end made
  // longer.
  double length = timeline.duration();
  if (length > 0.0 && length == now->duration())
    for (const PhTimelineTrack &track : timeline.tracks())
      for (const PhTimelineClip &each : track.clips)
        length = std::max(length, each.animation.effectiveDuration());
  auto tracks = timeline.tracks();
  for (PhTimelineTrack &track : tracks)
    for (PhTimelineClip &each : track.clips)
      each.animation.setDuration(length);
  timeline.setTracks(std::move(tracks));
  const bool flows = PhFlowingKeys::fit(timeline);
  const auto keyed = PhClipTimeline::edited(*now, host, scene, timeline);
  if (!keyed)
    return {};
  const PhRef<PhObject> target(clip.get());
  std::vector<PhScenePropertyEdit> edits;
  if (keyed->duration() != now->duration())
    edits.push_back({target, "duration", PhVariant(keyed->duration())});
  // Its length alone was edited.
  if (timeline.duration() != now->duration() && !flows)
    return edits;
  edits.push_back({target, "tracks",
                   PhVariant(std::make_shared<std::vector<PhAnimationTrack>>(
                       keyed->tracks()))});
  return edits;
}

} // namespace PhTimelineOwner
