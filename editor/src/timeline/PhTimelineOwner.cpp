#include "timeline/PhTimelineOwner.hpp"

#include "timeline/PhClipTimeline.hpp"
#include <animation/PhAnimationClip.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <graph/nodes/animation/PhAnimationNode.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <algorithm>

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

bool isTimeline(PhObject *obj) {
  return dynamic_cast<PhTimelineComponent3d *>(obj) ||
         dynamic_cast<PhTimelineLayerComponent *>(obj);
}

bool playsClips(PhObject *obj) {
  return dynamic_cast<PhAnimationHost *>(obj) ||
         dynamic_cast<PhAnimationNode *>(obj);
}

std::shared_ptr<PhAnimationClipResource> clipOf(PhObject *obj) {
  if (auto *host = dynamic_cast<PhAnimationHost *>(obj))
    return host->current() ? host->current() : host->clip().shared();
  if (auto *node = dynamic_cast<PhAnimationNode *>(obj))
    return node->clip().shared();
  return nullptr;
}

std::shared_ptr<PhTimelineResource> timelineAssetOf(PhObject *obj) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(obj))
    return c3->timelineResource().shared();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(obj))
    return c2->timelineResource().shared();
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
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->player().activeTimeline();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->player().activeTimeline();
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
  PhObject *shown = scene.animationPreview().shown();
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(shown))
    c3->pause();
  else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(shown))
    c2->pause();
  scene.animationPreview().end();
}

void scrub(PhObject *owner, double time) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner)) {
    c3->setTime(time);
    c3->evaluateNow();
  } else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner)) {
    c2->setTime(time);
    c2->evaluateNow();
  } else if (auto *host = dynamic_cast<PhAnimationHost *>(owner)) {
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
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->playing();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->playing();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->playing();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->running();
  return false;
}

bool recordingOf(PhObject *owner) {
  return isTimeline(owner) && owner->getProperty("recording").toBool();
}

double timeOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->time();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->time();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->time();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->time();
  return 0.0;
}

bool loopOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->loop();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->loop();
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
  for (PhSceneNode *node = selectedNode; node; node = node->parentNode())
    for (PhComponent *component : node->nodeComponents())
      if (playsClips(component))
        return component;
  if (PhObject *shown = scene.findObjectById(shownId);
      isTimeline(shown) && animates(scene, shown, selectedNode))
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
  const auto keyed = PhClipTimeline::edited(*now, host, scene, timeline);
  if (!keyed)
    return {};
  const PhRef<PhObject> target(clip.get());
  std::vector<PhScenePropertyEdit> edits;
  if (keyed->duration() != now->duration())
    edits.push_back({target, "duration", PhVariant(keyed->duration())});
  // Its length alone was edited.
  if (timeline.duration() != now->duration())
    return edits;
  edits.push_back({target, "tracks",
                   PhVariant(std::make_shared<std::vector<PhAnimationTrack>>(
                       keyed->tracks()))});
  return edits;
}

} // namespace PhTimelineOwner
