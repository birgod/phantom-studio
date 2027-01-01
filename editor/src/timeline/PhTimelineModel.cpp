#include "timeline/PhTimelineModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhNewAsset.hpp"
#include "core/PhTimecode.hpp"
#include "property/PhReflectedProperties.hpp"
#include "timeline/PhAutoKey.hpp"
#include "timeline/PhClipTimeline.hpp"
#include "timeline/PhFlowingKeys.hpp"
#include "timeline/PhGradientMotions.hpp"
#include "timeline/PhKeyables.hpp"
#include "timeline/PhMorphMotions.hpp"
#include "timeline/PhMotionLayersDialog.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhOwnMotions.hpp"
#include "timeline/PhPartMotions.hpp"
#include "timeline/PhSaveMotionDialog.hpp"
#include "timeline/PhShadowMotions.hpp"
#include "timeline/PhShapeLooks.hpp"
#include "timeline/PhShapeMotions.hpp"
#include "timeline/PhShineMotions.hpp"
#include "timeline/PhTextMotions.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include "timeline/PhWipeMotions.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationBinding.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <core/PhTransport.hpp>
#include <math/PhTween.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <scene/3d/components/PhAudioSourceComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhComponentCatalog.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSceneTransport.hpp>
#include <scene/PhTimelineHost.hpp>
#include <scene/composite/components/PhAudioPlayerLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>

#include <QClipboard>
#include <QCursor>
#include <QGuiApplication>
#include <QIcon>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QVariantMap>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

using namespace PhKeyables;
using namespace PhTimelineOwner;

namespace {

// An Activation clip added without a length gets this much, so it shows as a
// block that can be stretched rather than a sliver that runs on forever. An
// empty Animation clip made from a lane's menu is as long.
constexpr double kDefaultActivationLength = 5.0;
// Points of a curve per clip, for the graph view.
constexpr int kCurveSamples = 96;
constexpr int kEaseSamples = 32;
// Two key times this close are one key.
constexpr double kKeyEpsilon = 1e-6;

// Keys as the panel says them.
PhKeyEdits::Keys keysOf(const QVariantList &keys) {
  PhKeyEdits::Keys out;
  for (const QVariant &each : keys) {
    const QVariantMap key = each.toMap();
    out.push_back({key["track"].toInt(), key["clip"].toInt(),
                   key["path"].toString().toStdString(),
                   key["local"].toDouble()});
  }
  return out;
}

std::optional<PhTimeline> copiedKeys() {
  const auto *clipboard = QGuiApplication::clipboard();
  return clipboard ? PhKeyEdits::fromText(clipboard->text().toStdString())
                   : std::nullopt;
}

template <typename F> void transportOf(PhObject *owner, F &&f) {
  if (auto *timeline = PhTimelineHost::of(owner))
    f(*timeline);
  else if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    f(*host);
}

QString kindName(PhTimelineTrackKind kind) {
  switch (kind) {
  case PhTimelineTrackKind::Animation:
    return QStringLiteral("Animation");
  case PhTimelineTrackKind::Audio:
    return QStringLiteral("Audio");
  case PhTimelineTrackKind::Media:
    return QStringLiteral("Media");
  case PhTimelineTrackKind::Activation:
    return QStringLiteral("Activation");
  case PhTimelineTrackKind::Marker:
    return QStringLiteral("Marker");
  case PhTimelineTrackKind::Music:
    return QStringLiteral("Music");
  case PhTimelineTrackKind::Timeline:
    return QStringLiteral("Timeline");
  case PhTimelineTrackKind::Scene:
    return QStringLiteral("Scene");
  case PhTimelineTrackKind::AnimationClips:
    return QStringLiteral("Animation Clips");
  }
  return {};
}

// Which candidate list a track kind picks its clips from; empty when its clips
// point at no object (Animation embeds its keys and names its object on the
// track, a Marker is a name) or at what the track's own target has.
QString candidateKey(PhTimelineTrackKind kind) {
  switch (kind) {
  case PhTimelineTrackKind::Audio:
    return QStringLiteral("audio");
  case PhTimelineTrackKind::Media:
    return QStringLiteral("media");
  case PhTimelineTrackKind::Activation:
    return QStringLiteral("nodes");
  case PhTimelineTrackKind::Timeline:
    return QStringLiteral("timelines");
  case PhTimelineTrackKind::Scene:
    return QStringLiteral("scenes");
  default:
    return {};
  }
}

// Not the user's: editor gizmos, helpers the hierarchy hides, what a prefab
// shows.
bool isEditorObject(PhObject *obj) {
  if (auto *node = dynamic_cast<PhSceneNode *>(obj))
    return node->hasFlag(PhNodeFlag::EditorOnly) || !phIsListed(*node);
  if (auto *component = dynamic_cast<PhComponent *>(obj))
    return !phIsListed(*component) || !component->ownerNode() ||
           isEditorObject(component->ownerNode());
  return false;
}

// How long a player plays: its transport's word once it has opened its source,
// else what the component says.
double playerLength(PhObject *obj) {
  if (PhTransport *t = phFindTransport(obj))
    if (const double d = t->duration(); d > 0.0)
      return d;
  if (propertyOf(*obj, "duration")) {
    const PhVariant v = obj->getProperty("duration");
    if (v.isValid())
      return std::max(v.toReal(), 0.0);
  }
  return 0.0;
}

// What an Animation track animates: an object of the scene, or a Variables
// asset (one it names is open, as the player has it).
PhObject *targetOf(PhScene &scene, const std::string &id) {
  if (id.empty())
    return nullptr;
  if (PhObject *obj = scene.findObjectById(id))
    return obj;
  PhAnimationBinding binding("current[]", id);
  binding.resolve(&scene);
  return binding.object();
}

// Which track of `timeline`, what `owner` plays, copied keys go on: `chosen`
// when it is one they can, else the one for what they animate, made when there
// is none. What cannot be keyed there is taken out of them; -1 when that is
// all.
int trackForKeys(PhScene &scene, PhObject *owner, PhTimeline &timeline,
                 PhTimelineTrack &copied, int chosen, const std::string &path) {
  const auto &tracks = timeline.tracks();
  const int count = static_cast<int>(tracks.size());
  int index = -1;
  if (chosen >= 0 && chosen < count &&
      tracks[static_cast<size_t>(chosen)].kind ==
          PhTimelineTrackKind::Animation)
    index = chosen;
  for (int i = 0; i < count && index < 0; ++i)
    if (const auto &each = tracks[static_cast<size_t>(i)];
        each.kind == PhTimelineTrackKind::Animation && !copied.target.empty() &&
        each.target == copied.target)
      index = i;

  PhObject *object =
      targetOf(scene, index < 0 ? copied.target
                                : tracks[static_cast<size_t>(index)].target);
  if (index < 0 && !object)
    return -1;
  PhAnimationClip &keys = copied.clips[0].animation;
  auto properties = keys.tracks();
  if (object)
    std::erase_if(properties, [&](PhAnimationTrack &property) {
      const auto takes = [&](const std::string &at) {
        const auto keyable = keyableAt(*object, at);
        return keyable && keyable->first == property.typeName();
      };
      if (properties.size() == 1 && !path.empty() && takes(path))
        property.setPath(path);
      return !takes(property.path());
    });
  const bool any = !properties.empty();
  keys.setTracks(std::move(properties));
  if (!any || index >= 0)
    return any ? index : -1;

  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return PhClipTimeline::objectTrack(timeline, *host, *object);
  if (!isTimeline(owner))
    return -1;
  timeline.addTrack(PhTimelineTrackKind::Animation, copied.name).target =
      copied.target;
  return count;
}

const PhTimelinePlayer *playerOf(PhObject *obj) {
  const auto *timeline = PhTimelineHost::of(obj);
  return timeline ? &timeline->player() : nullptr;
}

// Whether a clip of `owner`'s timeline can play `obj`: another timeline, that
// does not play this one in its turn.
bool canPlay(PhScene &scene, PhObject *owner, PhObject *obj) {
  const PhTimelinePlayer *mine = playerOf(owner);
  const auto *other =
      dynamic_cast<const PhTimelinePlayer *>(phFindTransport(obj));
  return mine && other && other != mine &&
         !PhTimelinePlayer::conducts(&scene, *other, *mine);
}

// The other scenes that are open and do not play this one in their turn.
QVariantList scenesFor(const PhScene &scene) {
  QVariantList scenes;
  for (const auto &entry : PhSceneBoard::scenes()) {
    if (!entry.player || entry.id == scene.id() ||
        PhSceneBoard::plays(entry.id, scene.id()))
      continue;
    QVariantMap other;
    other["id"] = QString::fromStdString(entry.id);
    other["name"] =
        QString::fromStdString(entry.name.empty() ? entry.id : entry.name);
    other["duration"] = entry.duration;
    scenes.push_back(other);
  }
  return scenes;
}

// Those a node can be given a track on.
QVariantList timelinesIn(PhScene &scene) {
  QVariantList timelines;
  for (PhObject *obj : scene.collectObjects())
    if (obj && isTimeline(obj) && !isEditorObject(obj))
      timelines.push_back(QVariantMap{
          {"id", QString::fromStdString(obj->id())},
          {"name", displayName(obj)},
      });
  return timelines;
}

// Has a Timeline have a track for each of these nodes.
std::vector<PhScenePropertyEdit> tracksFor(PhScene &scene, PhObject *timeline,
                                           const QStringList &objectIds) {
  return edited(scene, timeline, [&](PhScene &, PhTimeline &tl) {
    const size_t before = tl.tracks().size();
    for (const QString &id : objectIds)
      if (PhObject *node = nodeOf(scene.findObjectById(id.toStdString()));
          node && node != nodeOf(timeline))
        trackFor(tl, timeline, *node, {});
    return tl.tracks().size() > before;
  });
}

// `variables` are the project's Variables assets, as the pickers list them.
QVariantMap candidatesOf(PhScene &scene, PhObject *owner,
                         const QVariantList &variables) {
  QVariantList audio, media, nodes, timelines, animations, objects;
  for (PhObject *obj : scene.collectObjects()) {
    if (!obj || isEditorObject(obj))
      continue;
    QVariantMap target;
    target["id"] = QString::fromStdString(obj->id());
    target["name"] = targetName(obj);
    target["duration"] = 0.0;
    objects.push_back(target);

    QVariantMap entry;
    entry["id"] = QString::fromStdString(obj->id());
    entry["name"] = displayName(obj);
    if (dynamic_cast<PhAudioPlayerLayerComponent *>(obj) ||
        dynamic_cast<PhAudioSourceComponent3d *>(obj)) {
      entry["duration"] = playerLength(obj);
      audio.push_back(entry);
    } else if (dynamic_cast<PhMediaPlayerLayerComponent *>(obj) ||
               dynamic_cast<PhLottieLayerComponent *>(obj) ||
               dynamic_cast<PhMediaPlayerComponent3d *>(obj)) {
      entry["duration"] = playerLength(obj);
      media.push_back(entry);
    } else if (isTimeline(obj)) {
      if (canPlay(scene, owner, obj)) {
        entry["duration"] = playerLength(obj);
        timelines.push_back(entry);
      }
    } else if (dynamic_cast<PhAnimationHost *>(obj)) {
      entry["duration"] = 0.0;
      animations.push_back(entry);
    } else if (dynamic_cast<PhSceneNode *>(obj)) {
      // The scene lists no root, so every node here is one a person made.
      entry["duration"] = 0.0;
      nodes.push_back(entry);
    }
  }
  auto byName = [](const QVariant &a, const QVariant &b) {
    return QString::localeAwareCompare(a.toMap()["name"].toString(),
                                       b.toMap()["name"].toString()) < 0;
  };
  std::sort(audio.begin(), audio.end(), byName);
  std::sort(media.begin(), media.end(), byName);
  std::sort(nodes.begin(), nodes.end(), byName);
  std::sort(timelines.begin(), timelines.end(), byName);
  std::sort(animations.begin(), animations.end(), byName);
  QVariantList scenes = scenesFor(scene);
  std::sort(scenes.begin(), scenes.end(), byName);
  for (const QVariant &asset : variables) {
    QVariantMap target = asset.toMap();
    target["duration"] = 0.0;
    objects.push_back(target);
  }
  std::sort(objects.begin(), objects.end(), byName);
  QVariantMap out;
  out["audio"] = audio;
  out["media"] = media;
  out["nodes"] = nodes;
  out["timelines"] = timelines;
  out["animations"] = animations;
  out["scenes"] = scenes;
  out["objects"] = objects;
  return out;
}

// What a channel of a property is called: "x", "r", ... or "value".
QString channelName(const std::string &typeName, int channel) {
  if (auto *adapter = PhAnimationAdapterRegistry::find(typeName))
    if (channel < adapter->channelCount())
      return QString::fromUtf8(adapter->channelName(channel));
  return QStringLiteral("value");
}

// Where between 0 and `span` seconds of the timeline a clip's curve is looked
// at: all along it, and closer where a key eases into the next, which may be a
// short while of a long clip.
std::vector<double> samplesOf(const PhAnimationChannel &channel, double span,
                              double scale) {
  std::vector<double> times;
  for (int i = 0; i <= kCurveSamples; ++i)
    times.push_back(span * i / kCurveSamples);
  const auto &keys = channel.keys();
  for (size_t i = 0; i + 1 < keys.size(); ++i)
    if (keys[i].interp == PhKeyInterp::Eased ||
        keys[i].interp == PhKeyInterp::Handles)
      for (int k = 0; k <= kEaseSamples; ++k)
        times.push_back(std::lerp(keys[i].time, keys[i + 1].time,
                                  static_cast<double>(k) / kEaseSamples) /
                        scale);
  std::sort(times.begin(), times.end());
  return times;
}

// An Animation track's properties, as its rows show them: each path its clips
// key, with its keys in timeline time (one per clip and time, for the row's
// diamonds) and each channel's keys (for the graph view).
// `animatable` has what they are called (animatableOf).
QVariantList propertiesOf(const PhTimelineTrack &track,
                          const QVariantList &animatable) {
  struct Row {
    std::string typeName;
    QVariantList keys;
    std::map<int, QVariantList> channelKeys;
  };
  std::vector<std::string> order;
  std::map<std::string, Row> rows;

  for (size_t ci = 0; ci < track.clips.size(); ++ci) {
    const PhTimelineClip &clip = track.clips[ci];
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    for (const auto &at : clip.animation.tracks()) {
      if (!rows.contains(at.path()))
        order.push_back(at.path());
      Row &row = rows[at.path()];
      row.typeName = at.typeName();
      // Of a whole value the curve is how far it has come along its keys.
      const bool whole = at.adapter()->isWhole();
      std::vector<double> times; // this clip's key times on the row
      for (size_t chi = 0; chi < at.channels().size(); ++chi) {
        const auto &ch = at.channels()[chi];
        for (size_t ki = 0; ki < ch.keys().size(); ++ki) {
          const PhKeyframe &k = ch.keys()[ki];
          QVariantMap km;
          km["clip"] = static_cast<int>(ci);
          km["local"] = k.time;
          km["time"] = clip.start + k.time / scale;
          km["value"] = whole ? static_cast<double>(ki) : k.value;
          km["interp"] = static_cast<int>(k.interp);
          km["easing"] = static_cast<int>(k.ease.easing);
          if (k.interp == PhKeyInterp::Handles) {
            km["leave"] = QPointF(k.ease.leave.x(), k.ease.leave.y());
            km["arrive"] = QPointF(k.ease.arrive.x(), k.ease.arrive.y());
          }
          row.channelKeys[static_cast<int>(chi)].push_back(km);
          if (std::none_of(times.begin(), times.end(), [&](double t) {
                return std::abs(t - k.time) < kKeyEpsilon;
              })) {
            times.push_back(k.time);
            QVariantMap rk;
            rk["clip"] = static_cast<int>(ci);
            rk["local"] = k.time;
            rk["time"] = clip.start + k.time / scale;
            rk["interp"] = static_cast<int>(k.interp);
            rk["easing"] = static_cast<int>(k.ease.easing);
            row.keys.push_back(rk);
          }
        }
      }
    }
  }

  QVariantList out;
  for (const std::string &path : order) {
    const Row &row = rows[path];
    QVariantList channels;
    for (const auto &[index, keys] : row.channelKeys) {
      QVariantMap cm;
      cm["index"] = index;
      cm["name"] = channelName(row.typeName, index);
      const auto *adapter = PhAnimationAdapterRegistry::find(row.typeName);
      cm["whole"] = adapter && adapter->isWhole();
      cm["keys"] = keys;
      channels.push_back(cm);
    }
    QVariantMap pm;
    pm["path"] = QString::fromStdString(path);
    pm["label"] = pm["path"];
    for (const QVariant &offered : animatable)
      if (const QVariantMap m = offered.toMap(); m["path"] == pm["path"])
        pm["label"] = m["label"];
    pm["typeName"] = QString::fromStdString(row.typeName);
    pm["keys"] = row.keys;
    pm["channels"] = channels;
    out.push_back(pm);
  }
  return out;
}

// The curve of a channel along each clip of a track that keys it.
QVariantList curvesAlong(const PhTimelineTrack &track, const std::string &path,
                         size_t channel) {
  QVariantList curves;
  for (const PhTimelineClip &clip : track.clips) {
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    // How far it is drawn: the clip's footprint, or its keys.
    double span = clip.footprint();
    for (const auto &at : clip.animation.tracks())
      span = std::max(span, at.endTime() / scale);
    for (const auto &at : clip.animation.tracks()) {
      if (at.path() != path || channel >= at.channels().size() || span <= 0.0)
        continue;
      const PhAnimationChannel &ch = at.channels()[channel];
      // Of a whole value the curve is how far it has come along its keys.
      const bool whole = at.adapter()->isWhole();
      QVariantList curve;
      for (const double t : samplesOf(ch, span, scale)) {
        const auto place =
            whole ? ch.placeAt(t * scale) : PhAnimationChannel::Place();
        QVariantMap sm;
        sm["time"] = clip.start + t;
        sm["value"] = whole ? static_cast<double>(place.key) + place.progress
                            : ch.evaluate(t * scale);
        curve.push_back(sm);
      }
      curves.push_back(curve);
    }
  }
  return curves;
}

// How much of what a clip plays goes by in a second of the timeline.
double playedPerSecond(PhScene &scene, const PhTimeline &tl,
                       PhTimelineTrackKind kind, const PhTimelineClip &clip) {
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  if (kind != PhTimelineTrackKind::Audio && kind != PhTimelineTrackKind::Media)
    return scale;
  const PhTransport *player = phFindTransport(&scene, clip.reference);
  if (!player)
    return scale;
  // With the music, both of them.
  const double speed = player->tempo() > 0.0 && tl.tempo() > 0.0
                           ? player->rate() * tl.tempo() / player->tempo()
                           : player->speed();
  return std::max(speed, 1e-3) * scale;
}

double lengthOf(PhAnimationResource &clip, const PhAnimationHost &host) {
  if (!clip.isLoaded())
    clip.load();
  return clip.mixAt(host.blendPosition()).length();
}

// What a clip of an Animation Clips track can play, of its target.
QVariantList playableOf(const PhAnimationHost &host) {
  QVariantList out;
  for (const PhAnimationHost::Clip &each : host.playableClips()) {
    QVariantMap entry;
    entry["id"] = QString::fromStdString(each->id());
    entry["name"] = QString::fromStdString(each->name());
    entry["duration"] = lengthOf(*each, host);
    out.push_back(entry);
  }
  return out;
}

// `animatable` is filled with what can be keyed on the target of each.
QVariantList buildTracks(PhScene &scene, PhObject *owner, const PhTimeline &tl,
                         std::vector<QVariantList> &animatable) {
  QVariantList out;
  int trackIndex = 0;
  const auto shownClip = clipOf(owner);
  for (const auto &track : tl.tracks()) {
    const bool pointsAtObject = !candidateKey(track.kind).isEmpty();
    const bool isOfClips = track.kind == PhTimelineTrackKind::AnimationClips;
    PhObject *animated =
        isOfClips ? scene.findObjectById(track.target) : nullptr;
    const PhAnimationHost *playing = PhAnimationHost::of(animated);
    const QVariantList scenes = track.kind == PhTimelineTrackKind::Scene
                                    ? scenesFor(scene)
                                    : QVariantList{};
    QVariantList clips;
    int clipIndex = 0;
    for (const auto &clip : track.clips) {
      if (shownClip && clip.animation.tracks().empty())
        continue;
      QVariantMap cm;
      cm["index"] = clipIndex++;
      cm["start"] = clip.start;
      cm["duration"] = clip.footprint();
      cm["timeScale"] = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
      cm["reference"] = QString::fromStdString(clip.reference);
      if (PhTimelineEdits::hasFrom(track.kind)) {
        cm["from"] = clip.from;
        // How far its front edge can be drawn out.
        cm["room"] = clip.from / playedPerSecond(scene, tl, track.kind, clip);
      } else if (track.kind == PhTimelineTrackKind::Activation) {
        cm["room"] = clip.start;
      }
      // A clip that names an object shows that object's name, and says so
      // when the object is gone; a marker shows its own name.
      QString label;
      bool missing = false;
      if (track.kind == PhTimelineTrackKind::Scene) {
        cm["fadeIn"] = clip.fadeIn;
        cm["fadeOut"] = clip.fadeOut;
        missing = true;
        for (const QVariant &other : scenes)
          if (const QVariantMap m = other.toMap(); m["id"] == cm["reference"]) {
            label = m["name"].toString();
            missing = false;
          }
      } else if (isOfClips) {
        cm["fadeIn"] = clip.fadeIn;
        cm["fadeOut"] = clip.fadeOut;
        const auto its =
            playing ? playing->findPlayable(clip.reference) : nullptr;
        if (its) {
          label = QString::fromStdString(its->name());
          // As the choices have it: it may be named by its name.
          cm["reference"] = QString::fromStdString(its->id());
        }
        missing = !its;
      } else if (pointsAtObject && !clip.reference.empty()) {
        PhObject *obj = scene.findObjectById(clip.reference);
        if (obj)
          label = displayName(obj);
        missing = !obj || (track.kind == PhTimelineTrackKind::Timeline &&
                           !canPlay(scene, owner, obj));
      }
      if (shownClip)
        label = QString::fromStdString(shownClip->name());
      if (label.isEmpty())
        label = clip.reference.empty() ? kindName(track.kind)
                                       : QString::fromStdString(clip.reference);
      if (track.kind == PhTimelineTrackKind::Marker) {
        cm["action"] = static_cast<int>(clip.action);
        cm["jumpTo"] = QString::fromStdString(clip.jumpTo);
        if (clip.action == PhTimelineMarkerAction::Pause) {
          label = QStringLiteral("⏸ ") + label;
        } else if (clip.action == PhTimelineMarkerAction::Jump) {
          missing = !tl.markerTime(clip.jumpTo);
          label += QStringLiteral(" → ") + cm["jumpTo"].toString();
        }
      }
      cm["label"] = label;
      cm["missing"] = missing;
      if (track.kind == PhTimelineTrackKind::Timeline)
        if (PhObject *obj = scene.findObjectById(clip.reference))
          cm["node"] = QString::fromStdString(nodeOf(obj)->id());
      clips.push_back(cm);
    }
    QVariantMap tm;
    animatable.emplace_back();
    tm["index"] = trackIndex++;
    tm["kind"] = static_cast<int>(track.kind);
    tm["kindName"] = kindName(track.kind);
    tm["name"] = QString::fromStdString(track.name);
    tm["muted"] = track.muted;
    tm["record"] = track.record;
    tm["clips"] = clips;
    tm["target"] = QString::fromStdString(track.target);
    if (isOfClips) {
      if (playing) {
        tm["note"] = QStringLiteral("→ ") + displayName(animated);
        tm["candidates"] = playableOf(*playing);
      } else {
        tm["note"] = track.target.empty()
                         ? QObject::tr("No target: drop an Animation here")
                         : QObject::tr("⚠ missing: %1")
                               .arg(QString::fromStdString(track.target));
        tm["noteWarns"] = true;
        tm["targetMissing"] = !track.target.empty();
      }
    } else if (track.kind == PhTimelineTrackKind::Animation) {
      PhObject *target = targetOf(scene, track.target);
      // Under its name, what it animates.
      const bool isOfClip = shownClip != nullptr;
      const bool isOutput = isOfClip && !dynamic_cast<PhAnimationHost *>(owner);
      const QString said =
          QString::fromStdString(isOfClip ? track.name : track.target);
      if (isOutput) {
        tm["name"] = displayName(owner);
        tm["note"] = QObject::tr("Outputs its values to the graph");
      } else if (target) {
        tm["node"] = QString::fromStdString(nodeOf(target)->id());
        tm["note"] =
            isOfClip ? said : QStringLiteral("→ ") + targetName(target);
        if (isOfClip)
          tm["name"] = targetName(target);
      } else {
        tm["note"] = said.isEmpty()
                         ? QObject::tr("No target: drop an object here")
                         : QObject::tr("⚠ missing: %1").arg(said);
        tm["noteWarns"] = true;
        tm["targetMissing"] = !said.isEmpty();
      }
      animatable.back() = PhKeyables::animatableOf(target);
      tm["properties"] = propertiesOf(track, animatable.back());
    }
    out.push_back(tm);
  }
  return out;
}

// What a clip's tracks can be pointed at: `node`, what is on it and under it,
// where a path reaches.
void collectReached(const PhAnimationHost &host, PhSceneNode &node,
                    QVariantList &out) {
  std::vector<PhObject *> objects{&node};
  for (PhComponent *component : node.nodeComponents())
    objects.push_back(component);
  for (PhObject *obj : objects)
    if (!isEditorObject(obj) && host.pathOf(*obj)) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(obj->id());
      entry["name"] = targetName(obj);
      entry["duration"] = 0.0;
      out.push_back(entry);
    }
  for (PhSceneNode *child : node.childNodes())
    collectReached(host, *child, out);
}

// What can be keyed on `obj`, for a menu of it: {name, id, properties}, and a
// `reason` instead of an id when no path of the host's reaches it.
QVariantMap keyableOf(const PhAnimationHost &host, PhObject *obj,
                      const QString &name) {
  QVariantMap out;
  out["name"] = name;
  if (host.pathOf(*obj)) {
    out["id"] = QString::fromStdString(obj->id());
    out["properties"] = animatableOf(obj);
  } else {
    out["reason"] = QObject::tr(
        "Another node beside it has the same name: rename one of them");
  }
  return out;
}

// That of a node, its `parts` (what is on it) and its `children`.
QVariantMap keyableTree(const PhAnimationHost &host, PhSceneNode &node) {
  QVariantMap out = keyableOf(host, &node, displayName(&node));
  if (out.contains("reason"))
    return out;
  QVariantList parts, children;
  for (PhComponent *component : node.nodeComponents())
    if (!isEditorObject(component))
      parts.push_back(keyableOf(host, component, componentName(*component)));
  for (PhSceneNode *child : node.childNodes())
    if (!isEditorObject(child))
      children.push_back(keyableTree(host, *child));
  out["parts"] = parts;
  out["children"] = children;
  return out;
}

// Puts `resource` in the place of `from` wherever `host` has it.
std::vector<PhScenePropertyEdit>
replaceClip(PhAnimationHost &host, PhObject &component,
            const std::shared_ptr<PhAnimationClipResource> &from,
            const std::shared_ptr<PhAnimationClipResource> &resource) {
  std::vector<PhScenePropertyEdit> edits;
  const PhAnimationHost::Clip before = from;
  if (host.clip().shared() == before)
    if (auto edit = phMakeRefEdit(&component, "clip", resource->id(), resource))
      edits.push_back(std::move(*edit));
  auto clips = host.clips();
  if (std::ranges::find(clips, before) != clips.end()) {
    std::ranges::replace(clips, before, PhAnimationHost::Clip(resource));
    edits.push_back({PhRef<PhObject>(&component), "clips",
                     PhVariant(std::make_shared<decltype(clips)>(clips))});
  }
  for (const auto &each : host.playableClips())
    if (auto *space = dynamic_cast<PhBlendSpaceResource *>(each.get())) {
      auto points = space->points();
      for (PhBlendSpacePoint &point : points)
        if (point.clip.shared() == from)
          point.clip = resource;
      if (points != space->points())
        edits.push_back(
            {PhRef<PhObject>(space), "points",
             PhVariant(std::make_shared<decltype(points)>(points))});
    }
  return edits;
}

// An Animation component of the kind that goes on `node`; null for a kind
// without one.
std::shared_ptr<PhComponent> makeAnimation(const PhSceneNode &node) {
  for (const char *type : {"AnimationComponent3d", "AnimationLayerComponent",
                           "AnimationComponent2d"})
    if (auto component = phMakeNodeComponent(type);
        component && node.acceptsComponent(*component))
      return component;
  return nullptr;
}

// The curve of an easing, small, for its row in a menu.
QIcon easingIcon(PhTweenEasing easing, const QPalette &palette) {
  constexpr int kSide = 20, kSharp = 2;
  QPixmap pixmap(kSide * kSharp, kSide * kSharp);
  pixmap.setDevicePixelRatio(kSharp);
  pixmap.fill(Qt::transparent);
  QPolygonF curve;
  for (int x = 1; x <= 2 * kSide - 1; ++x) {
    const double u = (x - 1) / (2.0 * kSide - 2.0);
    // Room above and below for those that go past their ends.
    curve << QPointF(x / 2.0, 15.0 - 10.0 * PhTween::ease(u, easing));
  }
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(palette.color(QPalette::Text), 1.5));
  painter.drawPolyline(curve);
  return QIcon(pixmap);
}

QIcon gradientIcon(const PhGradient &gradient) {
  constexpr int kSide = 16, kSharp = 2;
  QPixmap pixmap(kSide * kSharp, kSide * kSharp);
  pixmap.setDevicePixelRatio(kSharp);
  pixmap.fill(Qt::transparent);
  QLinearGradient colors(1.0, 0.0, kSide - 1.0, 0.0);
  for (const PhGradientStop &stop : gradient.stops())
    colors.setColorAt(
        stop.position,
        QColor::fromRgbF(stop.color.r, stop.color.g, stop.color.b));
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(colors);
  painter.drawRoundedRect(QRectF(1.0, 2.0, kSide - 2.0, kSide - 4.0), 3.0, 3.0);
  return QIcon(pixmap);
}

} // namespace

PhTimelineModel::PhTimelineModel(QObject *parent)
    : QObject(parent), _autoKeys(std::make_shared<PhAutoKey>()) {
  _mover.setTimerType(Qt::PreciseTimer);
  _mover.setInterval(16);
  connect(&_mover, &QTimer::timeout, this, &PhTimelineModel::moveOn);
}

PhTimelineModel::~PhTimelineModel() { setCommandServer(nullptr); }

void PhTimelineModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);
  if (_cs && _cs->follower() == _autoKeys)
    _cs->setFollower(nullptr);
  _cs = cs;
  _historyCallbackId = 0;
  if (!_cs)
    return;
  _cs->setFollower(_autoKeys);
  // The callback comes from whichever thread ran the command; the snapshot is
  // read by a task on the scene's own thread, queued after the change.
  QPointer<PhTimelineModel> guard(this);
  _historyCallbackId =
      _cs->historyChanged().connect([guard](const PhHistoryChangedEvent &now) {
        if (guard)
          QMetaObject::invokeMethod(
              guard,
              [guard, isReplay = now.isReplay]() {
                if (!guard)
                  return;
                // Not after an edit: what was set by hand stays in sight, to
                // be keyed.
                if (isReplay && guard->_snapshot.previewing)
                  guard->showEdited();
                else
                  guard->refresh();
              },
              Qt::QueuedConnection);
      });
}

std::shared_ptr<PhSceneRuntime> PhTimelineModel::runtime() const {
  if (_sceneId.empty())
    return nullptr;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  return ss.findRuntimeForSceneId(_sceneId);
}

void PhTimelineModel::setSelection(
    const PhSelectionModel::Selection &selection) {
  standStill();
  // Within the scene what is shown next ends it (runAndSnapshot).
  if (const auto rt = runtime(); _sceneId != selection.sceneId) {
    if (rt)
      rt->postTask([shownId = _shownId](PhScene &scene) {
        const PhObject *shown = scene.animationPreview().shown();
        if (shown && shown->id() == *shownId)
          endPreview(scene);
      });
    _shownId = std::make_shared<std::string>();
  }
  _sceneId = selection.sceneId;
  _selected.objectId = selection.activeId();
  _picked = selection.objectIds();
  _selected.otherIds = _picked;
  std::erase(_selected.otherIds, _selected.objectId);
  _notice.clear();
  runAndSnapshot({}, [this, objectId = _selected.objectId] {
    if (objectId == _selected.objectId)
      tellSelected();
  });
}

void PhTimelineModel::tellSelected() {
  if (!_snapshot.hasTarget || _selected.objectId.empty())
    return;
  const QString node = nodeIdOf(QString::fromStdString(_selected.objectId));
  QVariantList tracks;
  for (const QVariant &track : std::as_const(_snapshot.tracks))
    if (const QVariantMap t = track.toMap(); t["node"] == node)
      tracks << t["index"];
  // A timeline is selected as it is, with whichever of its tracks.
  if (tracks.isEmpty() &&
      node == nodeIdOf(QString::fromStdString(_snapshot.ownerId)))
    return;
  emit objectSelected(tracks);
}

void PhTimelineModel::publishSnapshot(Snapshot snapshot) {
  // While it plays, and where it paused: a stopped timeline's time is the last
  // scrub, and a snapshot of an earlier one would pull a playhead being
  // dragged back.
  if (snapshot.playing || _snapshot.playing)
    _playhead = snapshot.time;
  // What is the same stays, and what is made of it with it.
  if (snapshot.tracks == _snapshot.tracks)
    snapshot.tracks = _snapshot.tracks;
  else
    ++_tracksRevision;
  if (snapshot.candidates == _snapshot.candidates)
    snapshot.candidates = _snapshot.candidates;
  else
    ++_candidatesRevision;
  _snapshot = std::move(snapshot);
  if (_snapshot.hasTarget)
    _selected.ownerId = _snapshot.ownerId;
  tellPublished();
}

void PhTimelineModel::publishState(const State &state) {
  // Something else is shown now, or is about to be. What is recorded is in the
  // tracks once that has ended.
  if (state.ownerId != _snapshot.ownerId || state.clipId != _snapshot.clipId ||
      state.timelineId != _snapshot.timelineId ||
      state.recording != _snapshot.recording) {
    refresh();
    return;
  }
  if (state.playing || _snapshot.playing)
    _playhead = state.time;
  static_cast<State &>(_snapshot) = state;
  tellPublished();
}

void PhTimelineModel::tellPublished() {
  aimAutoKey();
  emit changed();
  emit playheadChanged();
  // A key at the playhead is of what the clip has there, not of the scene.
  if (_autoKey && _snapshot.canPreview && !_snapshot.previewing &&
      !_snapshot.readOnly)
    showEdited();
}

PhTimelineModel::State PhTimelineModel::stateOf(PhObject *owner) {
  State state;
  if (!owner || !hasShown(owner))
    return state;
  state.ownerId = owner->id();
  if (const auto clip = clipOf(owner))
    state.clipId = QString::fromStdString(clip->id());
  if (const auto asset = timelineAssetOf(owner))
    state.timelineId = asset->id();
  state.time = timeOf(owner);
  state.playing = playingOf(owner);
  state.loop = loopOf(owner);
  state.recording = recordingOf(owner);
  state.canPreview = canPreview(owner);
  state.previewing = previewOf(owner) != nullptr;
  if (const auto *timeline = PhTimelineHost::of(owner)) {
    state.chasing = timeline->player().chasing();
    state.chaseStatus = QString::fromStdString(timeline->chaseStatus());
  }
  return state;
}

void PhTimelineModel::runAndSnapshot(
    std::function<void(PhScene &, PhObject *)> edit,
    std::function<void()> published) {
  auto rt = runtime();
  if (!rt) {
    publishSnapshot({});
    return;
  }
  QPointer<PhTimelineModel> guard(this);
  rt->postTask([guard, selected = _selected, shownId = _shownId,
                edit = std::move(edit), published = std::move(published),
                variables =
                    phRefCandidates("VariablesResource")](PhScene &scene) {
    PhObject *owner = findOwner(scene, selected);
    // Not one a script or an agent has begun, which this panel never showed.
    if (const PhAnimationPreview &preview = scene.animationPreview();
        preview.isShowing() && !previewOf(owner) &&
        (!preview.shown() || preview.shown()->id() == *shownId))
      endPreview(scene);
    if (owner && edit)
      edit(scene, owner);
    *shownId = previewOf(owner) ? owner->id() : std::string();

    Snapshot snapshot;
    static_cast<State &>(snapshot) = stateOf(owner);
    snapshot.hasTarget = owner && hasShown(owner);
    PhObject *picked = scene.findObjectById(selected.objectId);
    if (PhObject *obj = owner    ? owner
                        : picked ? nodeOf(picked)
                                 : nullptr;
        obj && !snapshot.hasTarget) {
      auto *node = dynamic_cast<PhSceneNode *>(obj);
      snapshot.name = displayName(obj);
      snapshot.canAnimate =
          owner || (node && !isEditorObject(node) && makeAnimation(*node));
      if (snapshot.canAnimate && !owner)
        snapshot.timelines = timelinesIn(scene);
    }
    if (snapshot.hasTarget) {
      snapshot.name = displayName(owner);
      auto *host = dynamic_cast<PhAnimationHost *>(owner);
      if (const auto clip = clipOf(owner)) {
        snapshot.showsClip = true;
        snapshot.readOnly = isImported(*clip);
        if (host)
          for (const auto &each : clipsOf(*host)) {
            QVariantMap entry;
            entry["id"] = QString::fromStdString(each->id());
            entry["name"] = QString::fromStdString(each->name());
            snapshot.clips.push_back(entry);
          }
      }
      snapshot.targetable = isTimeline(owner) || host;
      snapshot.timeline = std::make_shared<const PhTimeline>(timelineOf(owner));
      const PhTimeline &tl = *snapshot.timeline;
      snapshot.tracks = buildTracks(scene, owner, tl, snapshot.animatable);
      snapshot.duration = tl.effectiveDuration();
      snapshot.timelineDuration = tl.duration();
      snapshot.clipsEnd = PhTimelineEdits::clipsEnd(tl);
      if (host) {
        QVariantList objects;
        if (PhSceneNode *node = host->animatedNode())
          collectReached(*host, *node, objects);
        snapshot.candidates["objects"] = objects;
      } else if (isTimeline(owner)) {
        snapshot.candidates = candidatesOf(scene, owner, variables);
      }
      snapshot.frameRate = static_cast<int>(tl.frameRate());
      snapshot.tempo = tl.tempo();
      snapshot.beatsPerBar = tl.beatsPerBar();
      snapshot.beatUnit = tl.beatUnit();
      snapshot.firstBar = tl.firstBar();
      if (const auto *timeline = PhTimelineHost::of(owner))
        snapshot.timecodeOffset = timeline->chaseOffset();
    }

    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard, snapshot, published]() {
            if (guard)
              guard->publishSnapshot(snapshot);
            if (guard && published)
              published();
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

void PhTimelineModel::runAndFollow(
    std::function<void(PhScene &, PhObject *)> edit) {
  const auto rt = runtime();
  if (!rt || !_snapshot.hasTarget) {
    runAndSnapshot(std::move(edit));
    return;
  }
  QPointer<PhTimelineModel> guard(this);
  rt->postTask([guard, selected = _selected, shownId = _shownId,
                edit = std::move(edit)](PhScene &scene) {
    PhObject *owner = findOwner(scene, selected);
    if (owner && edit)
      edit(scene, owner);
    // Of another it stays, to be ended by the snapshot that shows this one.
    if (previewOf(owner))
      *shownId = owner->id();
    else if (!scene.animationPreview().isShowing())
      shownId->clear();
    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard, state = stateOf(owner)]() {
            if (guard)
              guard->publishState(state);
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

void PhTimelineModel::refresh() { runAndSnapshot({}); }

QVariantList PhTimelineModel::curvesOf(int track, const QString &path,
                                       int channel) const {
  const auto &timeline = _snapshot.timeline;
  if (!timeline || track < 0 || channel < 0 ||
      track >= static_cast<int>(timeline->tracks().size()))
    return {};
  return curvesAlong(timeline->tracks()[static_cast<size_t>(track)],
                     path.toStdString(), static_cast<size_t>(channel));
}

QVariantList PhTimelineModel::animatableOf(int track) const {
  return track >= 0 && track < static_cast<int>(_snapshot.animatable.size())
             ? _snapshot.animatable[static_cast<size_t>(track)]
             : QVariantList{};
}

void PhTimelineModel::follow() {
  auto rt = runtime();
  if (!rt)
    return;
  if (playing()) {
    runAndFollow({});
    return;
  }
  // Nothing plays in a scene that stands still, and to ask has it drawn again.
  if (!_snapshot.recording &&
      rt->lifecycleSnapshot().sceneState != PhScene::SceneState::Running)
    return;
  QPointer<PhTimelineModel> guard(this);
  rt->postTask([guard, selected = _selected,
                recording = _snapshot.recording](PhScene &scene) {
    PhObject *owner = findOwner(scene, selected);
    if (!owner || (!playingOf(owner) && recordingOf(owner) == recording))
      return;
    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard]() {
            if (guard)
              guard->refresh();
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

QString PhTimelineModel::timecodeAt(double seconds) const {
  const auto rate = static_cast<PhFrameRate>(_snapshot.frameRate);
  const PhTimecode offset = PhTimecode::fromString(
      _snapshot.timecodeOffset.empty() ? "00:00:00:00"
                                       : _snapshot.timecodeOffset,
      rate);
  const PhTimecode start =
      offset.isValid() ? offset : PhTimecode(0, 0, 0, 0, rate);
  const PhTimecode at = PhTimecode::fromSeconds(start.toSeconds() + seconds,
                                                rate, start.dropFrame());
  return QString::fromStdString(at.toString());
}

// Route a copy-edit of what is shown through the command system: the builder
// computes the new timeline on the runtime thread, and the runtime turns the
// old->new change into an undoable command; then re-scrub so the scene reflects
// the edit and refresh the snapshot. A timeline is taken whole, by the asset
// when one plays; a clip takes back its keys and its length.
void PhTimelineModel::postTimelineEdit(
    std::function<bool(PhScene &, PhTimeline &)> edit, After after,
    std::function<void()> published) {
  postEdits(
      [selected = _selected, edit = std::move(edit)](PhScene &scene) {
        return edited(scene, findOwner(scene, selected), edit);
      },
      after, std::move(published));
}

void PhTimelineModel::postEdits(
    std::function<std::vector<PhScenePropertyEdit>(PhScene &)> edits,
    After after, std::function<void()> published) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postPropertyEdits(0, std::move(edits), _cs, true,
                        "Edit " + _snapshot.name.toStdString());
  if (after == After::Show)
    showEdited(std::move(published));
  else
    runAndSnapshot({}, std::move(published));
}

void PhTimelineModel::postKeysEdit(
    std::function<bool(PhScene &, PhTimeline &, PhKeyEdits::Keys &)> edit) {
  // Filled on the scene's thread, and read here once that is done.
  auto placed = std::make_shared<PhKeyEdits::Keys>();
  postTimelineEdit(
      [edit = std::move(edit), placed](PhScene &scene, PhTimeline &tl) {
        if (!edit(scene, tl, *placed))
          return false;
        PhFlowingKeys::fit(tl, placed.get());
        return true;
      },
      After::Show, [this, placed] { tellPlaced(*placed); });
}

void PhTimelineModel::tellPlaced(const PhKeyEdits::Keys &placed) {
  QVariantList keys;
  for (const PhKeyEdits::Key &key : placed)
    keys.push_back(QVariantMap{{"track", key.track},
                               {"clip", key.clip},
                               {"path", QString::fromStdString(key.path)},
                               {"local", key.time}});
  emit keysPlaced(keys);
}

void PhTimelineModel::showEdited(std::function<void()> published) {
  auto rt = runtime();
  if (!rt)
    return;
  rt->postTask([selected = _selected, playhead = _playhead,
                shownId = _shownId](PhScene &scene) {
    if (auto *owner = findOwner(scene, selected)) {
      scrub(owner, playhead);
      *shownId = owner->id();
    }
  });
  runAndSnapshot({}, std::move(published));
}

void PhTimelineModel::setPlayhead(double time) {
  standStill();
  _playhead = std::max(time, 0.0);
  emit playheadChanged();
  runAndFollow(
      [time = _playhead](PhScene &, PhObject *owner) { scrub(owner, time); });
  aimAutoKey();
}

void PhTimelineModel::setAutoKey(bool autoKey) {
  if (_autoKey == autoKey)
    return;
  _autoKey = autoKey;
  aimAutoKey();
  emit changed();
  if (_autoKey && _snapshot.canPreview && !_snapshot.previewing)
    refresh();
}

void PhTimelineModel::setPreviewing(bool on) {
  if (on == _snapshot.previewing || (on && !_snapshot.canPreview))
    return;
  standStill();
  if (!on)
    setAutoKey(false);
  runAndFollow([on, time = _playhead](PhScene &scene, PhObject *owner) {
    if (on)
      scrub(owner, time);
    else if (previewOf(owner))
      endPreview(scene);
  });
}

void PhTimelineModel::aimAutoKey() {
  std::optional<PhAutoKey::Aim> aim;
  if (_autoKey && _snapshot.hasTarget && !_snapshot.readOnly && !playing())
    aim = PhAutoKey::Aim{_sceneId, _snapshot.ownerId, _playhead};
  if (aim == _aim)
    return;
  _aim = aim;
  const auto rt = runtime();
  if (!rt) {
    _autoKeys->aimAt(std::move(aim));
    return;
  }
  // After the edits that are on their way, which were made before this.
  rt->postTask([keys = _autoKeys, aim = std::move(aim)](PhScene &) {
    keys->aimAt(aim);
  });
}

void PhTimelineModel::play() {
  const auto rt = runtime();
  if (rt && _snapshot.showsClip && _snapshot.targetable &&
      rt->lifecycleSnapshot().sceneState == PhScene::SceneState::Stopped) {
    if (_snapshot.duration <= 0.0)
      return;
    if (_playhead >= _snapshot.duration)
      _playhead = 0.0;
    _sinceMove.start();
    _mover.start();
    aimAutoKey();
    emit changed();
    return;
  }
  runAndFollow([](PhScene &scene, PhObject *owner) {
    if (canPreview(owner))
      scene.animationPreview().begin(*owner);
    transportOf(owner, [](auto &t) { t.play(); });
  });
}

void PhTimelineModel::moveOn() {
  const auto rt = runtime();
  if (!rt || _snapshot.duration <= 0.0 ||
      rt->lifecycleSnapshot().sceneState != PhScene::SceneState::Stopped) {
    standStill();
    return;
  }
  if (_movePending->exchange(true))
    return;
  _playhead += static_cast<double>(_sinceMove.nsecsElapsed()) * 1e-9;
  _sinceMove.start();
  if (_playhead >= _snapshot.duration) {
    if (_snapshot.loop) {
      _playhead = std::fmod(_playhead, _snapshot.duration);
    } else {
      _playhead = _snapshot.duration;
      standStill();
    }
  }
  emit playheadChanged();
  rt->postTask([selected = _selected, time = _playhead, shownId = _shownId,
                pending = _movePending](PhScene &scene) {
    if (auto *owner = findOwner(scene, selected)) {
      scrub(owner, time);
      *shownId = owner->id();
    }
    *pending = false;
  });
}

void PhTimelineModel::standStill() {
  if (!_mover.isActive())
    return;
  _mover.stop();
  // A task a closed scene never ran would hold the next one still.
  _movePending = std::make_shared<std::atomic<bool>>(false);
  aimAutoKey();
  emit changed();
}

void PhTimelineModel::pause() {
  if (_mover.isActive()) {
    standStill();
    return;
  }
  runAndFollow([](PhScene &, PhObject *owner) {
    transportOf(owner, [](auto &t) { t.pause(); });
  });
}

void PhTimelineModel::stop() {
  standStill();
  _playhead = 0.0;
  runAndFollow([](PhScene &scene, PhObject *owner) {
    // Stopped, an Animation is back at the clip it is set to, and the panel
    // stays at the one it shows.
    const auto shown = clipOf(owner);
    transportOf(owner, [](auto &t) { t.stop(); });
    if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
      host->show(shown);
    if (previewOf(owner))
      endPreview(scene);
    else if (!canPreview(owner))
      scrub(owner, 0.0);
  });
}

void PhTimelineModel::setRecording(bool recording) {
  runAndSnapshot([recording](PhScene &, PhObject *owner) {
    if (auto *timeline = PhTimelineHost::of(owner))
      timeline->setRecording(recording);
  });
}

void PhTimelineModel::addTrack(PhTimelineTrackKind kind, const QString &name,
                               const QString &target) {
  const std::string n = name.toStdString();
  const std::string of = target.toStdString();
  postTimelineEdit([kind, n, of](PhScene &, PhTimeline &tl) {
    tl.addTrack(kind, n).target = of;
    return true;
  });
}

void PhTimelineModel::addTracksFor(const QStringList &objectIds) {
  postEdits(
      [selected = _selected, objectIds](PhScene &scene) {
        return tracksFor(scene, findOwner(scene, selected), objectIds);
      },
      After::Keep);
}

void PhTimelineModel::animateOn(const QString &timelineId) {
  QStringList objectIds;
  for (const std::string &id : _picked)
    objectIds << QString::fromStdString(id);
  _selected.ownerId = timelineId.toStdString();
  postEdits(
      [timelineId = _selected.ownerId, objectIds](PhScene &scene) {
        return tracksFor(scene, scene.findObjectById(timelineId), objectIds);
      },
      After::Keep);
}

void PhTimelineModel::setTrackMuted(int track, bool muted) {
  postTimelineEdit([track, muted](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()) ||
        tracks[static_cast<size_t>(track)].muted == muted)
      return false;
    tracks[static_cast<size_t>(track)].muted = muted;
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::setTrackRecord(int track, bool record) {
  postTimelineEdit([track, record](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setTrackRecord(tl, track, record);
  });
}

void PhTimelineModel::renameTrack(int track, const QString &name) {
  const std::string n = name.trimmed().toStdString();
  postTimelineEdit([track, n](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::renameTrack(tl, track, n);
  });
}

void PhTimelineModel::deleteTrack(int track) {
  postTimelineEdit([track](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::deleteTrack(tl, track);
  });
}

void PhTimelineModel::moveTrack(int track, int to) {
  postTimelineEdit([track, to](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::moveTrack(tl, track, to);
  });
}

void PhTimelineModel::addClip(int track, double start, double duration,
                              const QString &reference) {
  const std::string ref = reference.toStdString();
  postTimelineEdit(
      [track, start, duration, ref](PhScene &scene, PhTimeline &tl) {
        auto tracks = tl.tracks();
        if (track < 0 || track >= static_cast<int>(tracks.size()))
          return false;
        auto &target = tracks[static_cast<size_t>(track)];
        PhTimelineClip clip;
        clip.start = std::max(start, 0.0);
        clip.duration = duration;
        clip.reference = ref;
        if (clip.duration <= 0.0) {
          // Unsized: as long as the player it starts plays, read on the scene's
          // own thread where the player lives.
          clip.duration = 0.0;
          if (target.kind == PhTimelineTrackKind::Audio ||
              target.kind == PhTimelineTrackKind::Media ||
              target.kind == PhTimelineTrackKind::Timeline) {
            if (PhObject *obj = scene.findObjectById(ref))
              clip.duration = playerLength(obj);
            // One with nothing in it yet is as good as an empty clip.
            if (clip.duration <= 0.0 &&
                target.kind == PhTimelineTrackKind::Timeline)
              clip.duration = kDefaultActivationLength;
          } else if (target.kind == PhTimelineTrackKind::Scene) {
            clip.duration = kDefaultActivationLength;
            for (const auto &entry : PhSceneBoard::scenes())
              if (entry.id == ref && entry.duration > 0.0)
                clip.duration = entry.duration;
          } else if (target.kind == PhTimelineTrackKind::AnimationClips) {
            const auto *host =
                PhAnimationHost::of(scene.findObjectById(target.target));
            const auto its = host ? host->findPlayable(ref) : nullptr;
            clip.duration = its ? lengthOf(*its, *host) : 0.0;
            // A pose has no length.
            if (clip.duration <= 0.0)
              clip.duration = kDefaultActivationLength;
          } else if (target.kind == PhTimelineTrackKind::Activation ||
                     target.kind == PhTimelineTrackKind::Music ||
                     target.kind == PhTimelineTrackKind::Animation) {
            clip.duration = kDefaultActivationLength;
          }
        }
        target.clips.push_back(std::move(clip));
        tl.setTracks(std::move(tracks));
        return true;
      });
}

void PhTimelineModel::setClip(int track, int clip, double start,
                              double duration, const QString &reference) {
  const std::string ref = reference.toStdString();
  postTimelineEdit(
      [track, clip, start, duration, ref](PhScene &, PhTimeline &tl) {
        return PhTimelineEdits::setClip(tl, track, clip, start, duration, ref);
      });
}

void PhTimelineModel::setClipSpeed(int track, int clip, double speed) {
  postTimelineEdit([track, clip, speed](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipSpeed(tl, track, clip, speed);
  });
}

void PhTimelineModel::setClipFades(int track, int clip, double fadeIn,
                                   double fadeOut) {
  postTimelineEdit([=](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipFades(tl, track, clip, fadeIn, fadeOut);
  });
}

void PhTimelineModel::openTimelineOf(int track, int clip) {
  const QString node =
      trackAt(track)["clips"].toList().value(clip).toMap()["node"].toString();
  if (!node.isEmpty())
    emit nodeRequested(node, QString::fromStdString(_sceneId));
}

void PhTimelineModel::setMarkerAction(int track, int clip, int action,
                                      const QString &jumpTo) {
  const auto wanted = static_cast<PhTimelineMarkerAction>(action);
  const std::string target = jumpTo.toStdString();
  postTimelineEdit([track, clip, wanted, target](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setMarkerAction(tl, track, clip, wanted, target);
  });
}

void PhTimelineModel::moveClip(int track, int clip, double newStart) {
  postTimelineEdit([track, clip, newStart](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return false;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return false;
    clips[static_cast<size_t>(clip)].start = newStart < 0.0 ? 0.0 : newStart;
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::trimClip(int track, int clip, double newStart) {
  postTimelineEdit([track, clip, newStart](PhScene &scene, PhTimeline &tl) {
    if (track < 0 || track >= static_cast<int>(tl.tracks().size()))
      return false;
    const PhTimelineTrack &t = tl.tracks()[static_cast<size_t>(track)];
    if (clip < 0 || clip >= static_cast<int>(t.clips.size()))
      return false;
    const double perSecond =
        playedPerSecond(scene, tl, t.kind, t.clips[static_cast<size_t>(clip)]);
    return PhTimelineEdits::trimClip(tl, track, clip, newStart, perSecond);
  });
}

void PhTimelineModel::setClipFrom(int track, int clip, double from) {
  postTimelineEdit([track, clip, from](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipFrom(tl, track, clip, from);
  });
}

void PhTimelineModel::duplicateClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::duplicateClip(tl, track, clip);
  });
}

void PhTimelineModel::packClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::packClip(tl, track, clip);
  });
}

void PhTimelineModel::deleteClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return false;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return false;
    clips.erase(clips.begin() + clip);
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::setTimelineDuration(double duration) {
  duration = std::max(duration, 0.0);
  postTimelineEdit([duration](PhScene &, PhTimeline &tl) {
    if (tl.duration() == duration)
      return false;
    tl.setDuration(duration);
    return true;
  });
}

void PhTimelineModel::setBeats(double tempo, int beatsPerBar, int beatUnit,
                               double firstBar) {
  postTimelineEdit([=](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setBeats(tl, tempo, beatsPerBar, beatUnit,
                                     firstBar);
  });
}

void PhTimelineModel::takeBeatsFromClock() {
  auto *audio = PhEditor::engine().findSubsystem<PhAudioServer>();
  if (!audio)
    return;
  const PhMusicalClock &clock = audio->music();
  postTimelineEdit([tempo = clock.tempo(), beats = clock.beatsPerBar(),
                    unit = clock.beatUnit()](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setBeats(tl, tempo, beats, unit, tl.firstBar());
  });
}

void PhTimelineModel::fitDurationToClips() {
  postTimelineEdit([ofClip = _snapshot.showsClip](PhScene &, PhTimeline &tl) {
    const double end =
        ofClip ? PhTimelineEdits::keysEnd(tl) : PhTimelineEdits::clipsEnd(tl);
    if (end <= 0.0 || tl.duration() == end)
      return false;
    tl.setDuration(end);
    return true;
  });
}

// ── Animation tracks ────────────────────────────────────────────────────────

void PhTimelineModel::setTrackTarget(int track, const QString &objectId) {
  const std::string id = objectId.toStdString();
  postTimelineEdit([track, id](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setTrackTarget(tl, track, id);
  });
}

void PhTimelineModel::addKey(int track, const QString &path) {
  const std::string p = path.toStdString();
  const double time = _playhead;
  // Of several that were changed, the others are still to be keyed.
  postTimelineEdit(
      [track, p, time](PhScene &scene, PhTimeline &tl) {
        // The value to key is the target's, as it is now -- read here, on the
        // scene's thread, where the object lives.
        if (track < 0 || track >= static_cast<int>(tl.tracks().size()))
          return false;
        PhObject *obj =
            targetOf(scene, tl.tracks()[static_cast<size_t>(track)].target);
        const auto keyable = obj ? keyableAt(*obj, p) : std::nullopt;
        return keyable &&
               PhTimelineEdits::addKey(tl, track, time, p, keyable->first,
                                       keyable->second);
      },
      After::Keep);
  emit trackExpandRequested(track);
}

void PhTimelineModel::moveKeys(const QVariantList &keys, double by,
                               const QVariantMap &up) {
  postKeysEdit(
      [moved = keysOf(keys), by, up](PhScene &, PhTimeline &tl,
                                     PhKeyEdits::Keys &placed) mutable {
        bool changed =
            !up.isEmpty() &&
            PhKeyEdits::raise(tl, moved, up["track"].toInt(),
                              up["path"].toString().toStdString(),
                              up["channel"].toUInt(), up["by"].toDouble());
        changed |= PhKeyEdits::move(tl, moved, by);
        placed = moved;
        return changed;
      });
}

void PhTimelineModel::stretchKeys(const QVariantList &keys, double about,
                                  double by) {
  postKeysEdit(
      [stretched = keysOf(keys), about, by](PhScene &, PhTimeline &tl,
                                            PhKeyEdits::Keys &placed) mutable {
        const bool changed = PhKeyEdits::stretch(tl, stretched, about, by);
        placed = stretched;
        return changed;
      });
}

void PhTimelineModel::staggerKeys(const QVariantList &keys, double step,
                                  bool upwards) {
  postKeysEdit(
      [staggered = keysOf(keys), step,
       upwards](PhScene &, PhTimeline &tl, PhKeyEdits::Keys &placed) mutable {
        const bool changed = PhKeyEdits::stagger(tl, staggered, step, upwards);
        placed = staggered;
        return changed;
      });
}

void PhTimelineModel::deleteKeys(const QVariantList &keys) {
  postTimelineEdit([keys = keysOf(keys)](PhScene &, PhTimeline &tl) {
    return PhKeyEdits::remove(tl, keys);
  });
}

void PhTimelineModel::copyKeys(const QVariantList &keys) {
  auto rt = runtime();
  std::string text;
  if (rt)
    rt->runTaskSync([&](PhScene &scene) {
      if (PhObject *owner = findOwner(scene, _selected))
        text = PhKeyEdits::toText(
            PhKeyEdits::copy(timelineOf(owner), keysOf(keys)));
    });
  if (auto *clipboard = QGuiApplication::clipboard();
      clipboard && !text.empty())
    clipboard->setText(QString::fromStdString(text));
}

bool PhTimelineModel::pasteKeys(int track, const QString &path) {
  auto copied = copiedKeys();
  if (!copied || !_snapshot.hasTarget || _snapshot.readOnly)
    return false;
  postKeysEdit([copied = std::move(*copied), track, path = path.toStdString(),
                time = _playhead, selected = _selected](
                   PhScene &scene, PhTimeline &tl, PhKeyEdits::Keys &placed) {
    placed = PhKeyEdits::paste(
        tl, copied, time,
        [&](PhTimeline &to, PhTimelineTrack &from) {
          const bool one = copied.tracks().size() == 1;
          return trackForKeys(scene, findOwner(scene, selected), to, from,
                              one ? track : -1, one ? path : std::string{});
        },
        [&](const std::string &target) {
          PhObject *object = targetOf(scene, target);
          return object ? PhMotionPresets::subjectOf(*object)
                        : PhMotionPresets::Subject{};
        });
    return !placed.empty();
  });
  return true;
}

void PhTimelineModel::moveChannelKey(int track, int clip, const QString &path,
                                     int channel, double from, double to,
                                     double value) {
  const std::string p = path.toStdString();
  postTimelineEdit(
      [track, clip, p, channel, from, to, value](PhScene &, PhTimeline &tl) {
        return PhTimelineEdits::moveChannelKey(tl, track, clip, p, channel,
                                               from, to, value);
      });
}

void PhTimelineModel::setKeyHandles(int track, int clip, const QString &path,
                                    int channel, double time, QPointF leave,
                                    QPointF arrive) {
  const std::string p = path.toStdString();
  const auto handle = [](QPointF at) {
    return PhVector2f(static_cast<float>(at.x()), static_cast<float>(at.y()));
  };
  postTimelineEdit([track, clip, p, channel, time, leave = handle(leave),
                    arrive = handle(arrive)](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setKeyHandles(tl, track, clip, p, channel, time,
                                          leave, arrive);
  });
}

void PhTimelineModel::removeProperty(int track, const QString &path) {
  const std::string p = path.toStdString();
  postTimelineEdit([track, p](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::removeProperty(tl, track, p);
  });
}

QStringList PhTimelineModel::motionTargets(int track) const {
  QStringList ids;
  auto rt = runtime();
  if (!rt || !_snapshot.hasTarget || _snapshot.readOnly)
    return ids;
  const QString animated = trackAt(track)["target"].toString();
  rt->runTaskSync([&](PhScene &scene) {
    const PhObject *own = nodeOf(findOwner(scene, _selected));
    const bool isOne = _selected.otherIds.empty();
    if (isOne && !animated.isEmpty()) {
      ids << animated;
      return;
    }
    for (const std::string &id : _picked)
      if (PhObject *obj = scene.findObjectById(id))
        if (obj = nodeOf(obj); isOne || obj != own)
          ids << QString::fromStdString(obj->id());
  });
  for (QString &id : ids)
    id = nodeIdOf(id);
  ids.removeDuplicates();
  return ids;
}

QString PhTimelineModel::nodeIdOf(const QString &objectId) const {
  QString id = objectId;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      if (PhObject *obj = scene.findObjectById(objectId.toStdString()))
        id = QString::fromStdString(nodeOf(obj)->id());
    });
  return id;
}

void PhTimelineModel::putMotion(const QString &motion,
                                const QStringList &objectIds, int track) {
  const auto *preset = PhMotionPresets::find(motion.toStdString());
  if (!preset || _snapshot.readOnly)
    return;
  auto placed = std::make_shared<PhKeyEdits::Keys>();
  postEdits(
      [preset, objectIds, track, time = _playhead, selected = _selected,
       placed](PhScene &scene) {
        PhObject *owner = findOwner(scene, selected);
        std::vector<PhScenePropertyEdit> shown;
        auto edits = edited(scene, owner, [&](PhScene &, PhTimeline &tl) {
          for (const QString &id : objectIds) {
            PhObject *obj = scene.findObjectById(id.toStdString());
            if (!obj)
              continue;
            const auto subject = PhMotionPresets::subjectOf(*obj);
            if (!PhMotionPresets::takes(subject, *preset))
              continue;
            const int on =
                track >= 0
                    ? track
                    : trackFor(tl, owner, *obj,
                               PhMotionPresets::pathOf(subject, *preset));
            const auto keys =
                PhMotionPresets::put(tl, on, time, *preset, subject);
            if (keys.empty())
              continue;
            placed->insert(placed->end(), keys.begin(), keys.end());
            for (auto &sample : tl.sampleTrack(static_cast<size_t>(on), time))
              if (std::ranges::find(keys, sample.path,
                                    &PhKeyEdits::Key::path) != keys.end())
                shown.push_back({PhRef<PhObject>(obj), sample.path,
                                 std::move(sample.value)});
          }
          return !placed->empty();
        });
        // What it looks like as it begins is a part of the step: with the keys
        // undone it is to be seen again. Not where that is only shown, over
        // what the scene is.
        if (!edits.empty() && !canPreview(owner))
          edits.insert(edits.end(), std::make_move_iterator(shown.begin()),
                       std::make_move_iterator(shown.end()));
        return edits;
      },
      After::Show, [this, placed] { tellPlaced(*placed); });
}

namespace {

// Those of a motion somebody makes: of nodes, and of what is on them that such
// a motion has. None when any is of something else.
struct KeysOfNode {
  PhObject *node;
  PhKeyEdits::Keys all;
  PhKeyEdits::Keys own; // of the node itself
};
std::vector<KeysOfNode> keysByNode(PhScene &scene, const PhTimeline &timeline,
                                   const PhKeyEdits::Keys &keys) {
  std::vector<KeysOfNode> found;
  for (const PhKeyEdits::Key &key : keys) {
    if (key.track < 0 ||
        key.track >= static_cast<int>(timeline.tracks().size()))
      return {};
    PhObject *object = targetOf(
        scene, timeline.tracks()[static_cast<size_t>(key.track)].target);
    PhObject *node = object ? nodeOf(object) : nullptr;
    if (!node || (node != object && !PhOwnParts::isOne(*object) &&
                  !PhShapeMotions::isDrawing(*object, key.path) &&
                  !PhShapeLooks::isLook(*object, key.path)))
      return {};
    auto it = std::ranges::find(found, node, &KeysOfNode::node);
    if (it == found.end())
      it = found.insert(it, {node, {}, {}});
    it->all.push_back(key);
    if (node == object)
      it->own.push_back(key);
  }
  return found;
}
} // namespace

void PhTimelineModel::putOwnMotion(const QString &motion,
                                   const QStringList &objectIds, int track) {
  auto read = PhOwnMotions::read(motion.toStdString());
  if (!read) {
    PH_LOG_ERROR("{} is no motion", motion.toStdString());
    return;
  }
  putPlaced(objectIds, [motion = std::move(*read),
                        track](PhScene &scene, PhObject *owner, const auto &ids,
                               double time, const std::string &name) {
    return PhOwnMotions::placed(scene, owner, ids, motion, track, time, name);
  });
}

QVariantList
PhTimelineModel::ownMotionLayers(const QString &motion,
                                 const QStringList &objectIds) const {
  QVariantList layers;
  const auto read = PhOwnMotions::read(motion.toStdString());
  auto rt = runtime();
  if (!read || !rt)
    return layers;
  rt->runTaskSync([&](PhScene &scene) {
    std::vector<PhObject *> objects;
    for (const QString &id : objectIds)
      if (PhObject *obj = scene.findObjectById(id.toStdString()))
        objects.push_back(obj);
    const auto on = PhOwnMotions::assigned(*read, objects);
    for (size_t i = 0; i < on.size(); ++i) {
      const PhOwnMotions::Motion &layer = read->layers[i];
      QVariantList choices;
      for (PhObject *each : PhOwnMotions::choices(layer, objects)) {
        // Several may be called the same.
        const auto *node = dynamic_cast<PhSceneNode *>(each);
        const PhSceneNode *parent = node ? node->parentNode() : nullptr;
        QString name = PhTimelineOwner::displayName(each);
        if (parent && parent->parentNode())
          name =
              tr("%1 in %2").arg(name, QString::fromStdString(parent->name()));
        choices.push_back(QVariantMap{
            {"id", QString::fromStdString(each->id())}, {"name", name}});
      }
      QStringList what;
      for (const std::string &each : PhOwnMotions::movedBy(layer))
        what.push_back(phHumanizeName(QString::fromStdString(each)));
      if (constexpr qsizetype kMost = 3; what.size() > kMost) {
        what.resize(kMost);
        what.push_back(QStringLiteral("…"));
      }
      layers.push_back(QVariantMap{
          {"name", QString::fromStdString(layer.name)},
          {"what", what.join(", ")},
          {"on", on[i] ? QString::fromStdString(on[i]->id()) : QString()},
          {"choices", choices}});
    }
  });
  return layers;
}

void PhTimelineModel::putOwnMotionLayers(const QString &motion,
                                         const QStringList &on) {
  auto read = PhOwnMotions::read(motion.toStdString());
  if (!read) {
    PH_LOG_ERROR("{} is no motion", motion.toStdString());
    return;
  }
  putPlaced(on, [motion = std::move(*read)](PhScene &scene, PhObject *owner,
                                            const auto &ids, double time,
                                            const std::string &name) {
    return PhOwnMotions::placedOn(scene, owner, ids, motion, time, name);
  });
}

void PhTimelineModel::askForLayers(const QString &motion, const QString &name,
                                   const QStringList &objectIds, bool isAsked) {
  std::vector<PhMotionLayersDialog::Layer> layers;
  for (const QVariant &each : ownMotionLayers(motion, objectIds)) {
    const QVariantMap map = each.toMap();
    auto &layer = layers.emplace_back();
    layer.name = map["name"].toString();
    layer.what = map["what"].toString();
    layer.on = map["on"].toString();
    for (const QVariant &choice : map["choices"].toList())
      layer.choices.emplace_back(choice.toMap()["id"].toString(),
                                 choice.toMap()["name"].toString());
  }
  if (!isAsked && std::ranges::none_of(layers, [](const auto &layer) {
        return layer.on.isEmpty();
      })) {
    putOwnMotion(motion, objectIds);
    return;
  }
  PhMotionLayersDialog dialog(name, layers,
                              qobject_cast<QWidget *>(QObject::parent()));
  if (dialog.exec() == QDialog::Accepted)
    putOwnMotionLayers(motion, dialog.objectIds());
}

bool PhTimelineModel::saveMotion(const QVariantList &keys, const QString &name,
                                 bool comesTo, bool withOutlines) {
  return saveKeys(keys, name, comesTo, withOutlines);
}
bool PhTimelineModel::saveMotion(const QVariantList &keys,
                                 const QString &name) {
  return saveKeys(keys, name, std::nullopt, false);
}

bool PhTimelineModel::saveKeys(const QVariantList &keys, const QString &name,
                               std::optional<bool> comesTo, bool withOutlines) {
  std::optional<PhOwnMotions::Motion> motion;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      PhObject *owner = findOwner(scene, _selected);
      const PhTimeline timeline = owner ? timelineOf(owner) : PhTimeline();
      if (!keysByNode(scene, timeline, keysOf(keys)).empty())
        motion = PhOwnMotions::made(
            timeline, keysOf(keys), comesTo,
            [&](const std::string &target) { return targetOf(scene, target); },
            withOutlines);
    });
  std::string error = "The keys are no motion of objects";
  if (motion && !PhOwnMotions::save(*motion, name.toStdString(), error).empty())
    return true;
  PH_LOG_ERROR("{}", error);
  return false;
}

void PhTimelineModel::askToSaveMotion(const QVariantList &keys) {
  bool hasSides = false, hasOutlines = false;
  std::optional<bool> comesTo;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      PhObject *owner = findOwner(scene, _selected);
      const PhTimeline timeline = owner ? timelineOf(owner) : PhTimeline();
      const auto nodes = keysByNode(scene, timeline, keysOf(keys));
      hasOutlines = PhOwnMotions::hasOutlines(
          timeline, keysOf(keys),
          [&](const std::string &target) { return targetOf(scene, target); });
      for (const auto &[node, all, own] : nodes) {
        const bool isOpen = PhOwnMotions::hasSides(timeline, own);
        const auto componentOf = [&](const std::string &target) {
          return dynamic_cast<PhComponent *>(targetOf(scene, target));
        };
        const auto drawing = PhShapeMotions::sideOf(timeline, all, componentOf);
        const auto looks = PhShapeLooks::sideOf(timeline, all, componentOf);
        hasSides = hasSides || isOpen || (drawing && !drawing->isKnown) ||
                   (looks && !looks->isKnown);
        // What moves by itself is likely to go where the lines do.
        if (nodes.size() == 1)
          comesTo = drawing && !isOpen ? drawing->comes
                    : looks && own.empty()
                        ? looks->comes
                        : PhOwnMotions::comesTo(
                              timeline, own, PhMotionPresets::subjectOf(*node));
      }
    });
  auto *parent = qobject_cast<QWidget *>(QObject::parent());
  PhSaveMotionDialog dialog(hasSides, comesTo, hasOutlines, parent);
  if (dialog.exec() == QDialog::Accepted &&
      !saveKeys(keys, dialog.name(), dialog.comesTo(), dialog.withOutlines()))
    QMessageBox::warning(parent, tr("Save as Motion"),
                         tr("%1 could not be saved").arg(dialog.name()));
}

void PhTimelineModel::addOwnMotionActions(QMenu &menu,
                                          const QStringList &objectIds,
                                          int track) {
  QMenu *own = menu.addMenu(tr("My Motions"));
  const auto all = PhOwnMotions::all();
  if (all.empty()) {
    own->addAction(tr("Select keys and choose Save as Motion in their menu"))
        ->setEnabled(false);
    return;
  }
  std::set<std::string> fitting, layered;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      std::vector<PhObject *> objects;
      for (const QString &id : objectIds)
        if (PhObject *obj = scene.findObjectById(id.toStdString()))
          objects.push_back(obj);
      for (const auto &motion : all)
        if (const auto read = PhOwnMotions::read(motion.id);
            read && PhOwnMotions::takes(*read, objects)) {
          fitting.insert(motion.id);
          if (!read->layers.empty())
            layered.insert(motion.id);
        }
    });
  // A name is no mnemonic.
  const auto shown = [](const std::string &name) {
    return QString::fromStdString(name).replace('&', "&&");
  };
  for (const auto &motion : all)
    own->addAction(shown(motion.name), this,
                   [this, objectIds, track,
                    id = QString::fromStdString(motion.id),
                    name = QString::fromStdString(motion.name),
                    isLayered = layered.contains(motion.id)] {
                     if (isLayered)
                       askForLayers(id, name, objectIds, false);
                     else
                       putOwnMotion(id, objectIds, track);
                   })
        ->setEnabled(fitting.contains(motion.id));
  own->addSeparator();
  if (!layered.empty()) {
    QMenu *choose = own->addMenu(tr("Choose Layers"));
    for (const auto &motion : all)
      if (layered.contains(motion.id))
        choose->addAction(shown(motion.name) + "...", this,
                          [this, objectIds,
                           id = QString::fromStdString(motion.id),
                           name = QString::fromStdString(motion.name)] {
                            askForLayers(id, name, objectIds, true);
                          });
  }
  QMenu *del = own->addMenu(tr("Delete"));
  for (const auto &motion : all)
    del->addAction(shown(motion.name), this, [this, motion] {
      if (QMessageBox::question(
              qobject_cast<QWidget *>(QObject::parent()), tr("Delete Motion"),
              tr("Move \"%1\" to the trash? What it was put on keeps its keys.")
                  .arg(QString::fromStdString(motion.name))) !=
          QMessageBox::Yes)
        return;
      if (!PhOwnMotions::remove(motion.id))
        PH_LOG_ERROR("{} could not be moved to the trash", motion.id);
    });
}

namespace {

// `track` when that is one, else those that animate the object.
std::vector<int> tracksOf(const PhTimeline &timeline, const std::string &object,
                          int track) {
  if (track >= 0)
    return {track};
  std::vector<int> all;
  for (size_t i = 0; i < timeline.tracks().size(); ++i)
    if (const PhTimelineTrack &each = timeline.tracks()[i];
        each.kind == PhTimelineTrackKind::Animation && each.target == object)
      all.push_back(static_cast<int>(i));
  return all;
}

} // namespace

void PhTimelineModel::takeOffMotion(const QString &motion,
                                    const QStringList &objectIds, int track) {
  const auto *preset = PhMotionPresets::find(motion.toStdString());
  if (!preset || _snapshot.readOnly)
    return;
  postEdits(
      [preset, objectIds, track, time = _playhead,
       selected = _selected](PhScene &scene) {
        PhObject *owner = findOwner(scene, selected);
        std::vector<PhScenePropertyEdit> left;
        auto edits = edited(scene, owner, [&](PhScene &, PhTimeline &tl) {
          bool any = false;
          for (const QString &id : objectIds) {
            PhObject *obj = scene.findObjectById(id.toStdString());
            if (!obj)
              continue;
            for (const int on : tracksOf(tl, obj->id(), track)) {
              auto off = PhMotionPresets::takeOff(tl, on, time, *preset);
              if (!off)
                continue;
              any = true;
              for (auto &each : *off)
                left.push_back({PhRef<PhObject>(obj), std::move(each.path),
                                std::move(each.value)});
            }
          }
          return any;
        });
        // Where keys set it for good, nothing else has it as it was.
        if (!edits.empty() && !canPreview(owner))
          edits.insert(edits.end(), std::make_move_iterator(left.begin()),
                       std::make_move_iterator(left.end()));
        return edits;
      },
      After::Show);
}

namespace {

constexpr std::pair<const char *, PhTextMotions::Animator::Unit> kTextUnits[] =
    {{"letters", PhTextMotions::Animator::Unit::Letters},
     {"words", PhTextMotions::Animator::Unit::Words},
     {"lines", PhTextMotions::Animator::Unit::Lines}};

} // namespace

void PhTimelineModel::putPlaced(
    const QStringList &objectIds,
    std::function<PhMotionSteps::Placed(PhScene &, PhObject *owner,
                                        const std::vector<std::string> &,
                                        double, std::string)>
        make) {
  auto rt = runtime();
  if (!rt || !_cs || _snapshot.readOnly)
    return;
  std::vector<std::string> ids;
  for (const QString &id : objectIds)
    ids.push_back(id.toStdString());
  auto keys = std::make_shared<PhKeyEdits::Keys>();
  rt->postTask([make = std::move(make), ids = std::move(ids), keys,
                time = _playhead, selected = _selected, cs = _cs,
                name = "Edit " + _snapshot.name.toStdString()](PhScene &scene) {
    auto placed = make(scene, findOwner(scene, selected), ids, time, name);
    *keys = std::move(placed.keys);
    if (placed.step)
      cs->execute(std::move(placed.step));
  });
  showEdited([this, keys] { tellPlaced(*keys); });
}

void PhTimelineModel::putTextMotion(const QString &motion, const QString &unit,
                                    const QStringList &objectIds) {
  const auto *found = PhTextMotions::find(motion.toStdString());
  const auto *of = std::ranges::find_if(
      kTextUnits, [&](const auto &each) { return unit == each.first; });
  if (found && of != std::end(kTextUnits))
    putPlaced(objectIds, [found, by = of->second](
                             PhScene &scene, PhObject *owner, const auto &ids,
                             double time, const std::string &name) {
      return PhTextMotions::placed(scene, owner, ids, *found, by, time, name);
    });
}

void PhTimelineModel::putCountUp(int number, const QStringList &objectIds) {
  putPlaced(objectIds, [number](PhScene &scene, PhObject *owner,
                                const auto &ids, double time,
                                const std::string &name) {
    return PhTextMotions::countedUp(scene, owner, ids, number, time, name);
  });
}

void PhTimelineModel::putShapeMotion(const QString &motion,
                                     const QStringList &objectIds) {
  if (const auto *found = PhShapeMotions::find(motion.toStdString()))
    putPlaced(objectIds, [found](PhScene &scene, PhObject *owner,
                                 const auto &ids, double time,
                                 const std::string &name) {
      return PhShapeMotions::placed(scene, owner, ids, *found, time, name);
    });
}

void PhTimelineModel::putWipeMotion(const QString &motion,
                                    const QStringList &objectIds) {
  if (const auto *found = PhWipeMotions::find(motion.toStdString()))
    putPlaced(objectIds, [found](PhScene &scene, PhObject *owner,
                                 const auto &ids, double time,
                                 const std::string &name) {
      return PhWipeMotions::placed(scene, owner, ids, *found, time, name);
    });
}

void PhTimelineModel::putMorph(const QString &into,
                               const QStringList &objectIds) {
  putPlaced(objectIds, [into = into.toStdString()](
                           PhScene &scene, PhObject *owner, const auto &ids,
                           double time, const std::string &name) {
    return PhMorphMotions::placed(scene, owner, ids, into, time, name);
  });
}

void PhTimelineModel::putShine(const QStringList &objectIds) {
  putPlaced(objectIds, [](PhScene &scene, PhObject *owner, const auto &ids,
                          double time, const std::string &name) {
    return PhShineMotions::placed(scene, owner, ids, time, name);
  });
}

void PhTimelineModel::putShadowMotion(const QString &motion,
                                      const QStringList &objectIds) {
  if (const auto *found = PhShadowMotions::find(motion.toStdString()))
    putPlaced(objectIds, [found](PhScene &scene, PhObject *owner,
                                 const auto &ids, double time,
                                 const std::string &name) {
      return PhShadowMotions::placed(scene, owner, ids, *found, time, name);
    });
}

void PhTimelineModel::putPartMotion(const QString &motion,
                                    const QStringList &objectIds) {
  if (const auto *found = PhPartMotions::find(motion.toStdString()))
    putPlaced(objectIds, [found](PhScene &scene, PhObject *owner,
                                 const auto &ids, double time,
                                 const std::string &name) {
      return PhPartMotions::placed(scene, owner, ids, *found, time, name);
    });
}

void PhTimelineModel::putColorFlow(bool back, const QStringList &objectIds) {
  putPlaced(objectIds, [back](PhScene &scene, PhObject *owner, const auto &ids,
                              double time, const std::string &name) {
    return PhGradientMotions::flowing(scene, owner, ids, back, time, name);
  });
}

void PhTimelineModel::putColorChange(const QString &scheme,
                                     const QStringList &objectIds) {
  if (const auto *found = PhGradientMotions::find(scheme.toStdString()))
    putPlaced(objectIds, [found](PhScene &scene, PhObject *owner,
                                 const auto &ids, double time,
                                 const std::string &name) {
      return PhGradientMotions::changed(scene, owner, ids, *found, time, name);
    });
}

void PhTimelineModel::setLoop(bool loop) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postPropertyEdit(
      0,
      [selected = _selected,
       loop](PhScene &scene) -> std::optional<PhScenePropertyEdit> {
        PhObject *owner = findOwner(scene, selected);
        if (!owner || loopOf(owner) == loop)
          return std::nullopt;
        const auto clip = clipOf(owner);
        if (clip && isImported(*clip))
          return std::nullopt;
        return PhScenePropertyEdit{
            PhRef<PhObject>(clip ? static_cast<PhObject *>(clip.get()) : owner),
            "loop", PhVariant(loop)};
      },
      _cs);
  refresh();
}

// ── Clips ───────────────────────────────────────────────────────────────────

void PhTimelineModel::chooseClip(const QString &id) {
  runAndSnapshot(
      [id = id.toStdString(), time = _playhead](PhScene &, PhObject *owner) {
        auto *host = dynamic_cast<PhAnimationHost *>(owner);
        if (!host)
          return;
        for (const auto &clip : clipsOf(*host))
          if (clip->id() == id) {
            if (host->playing()) {
              host->playClip(id);
            } else {
              host->show(clip);
              scrub(owner, time);
            }
            return;
          }
      });
}

void PhTimelineModel::newClip() {
  const QString path =
      phCreateAskedAsset(QStringLiteral("AnimationClipResource"),
                         tr("%1 Animation").arg(_snapshot.name));
  if (path.isEmpty())
    return;
  if (const auto clip = std::dynamic_pointer_cast<PhAnimationClipResource>(
          phResolveAssetResource(path)))
    useClip(clip);
  phOpenMadeAsset(path);
}

void PhTimelineModel::useClip(
    const std::shared_ptr<PhAnimationClipResource> &clip) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postTask([selected = _selected, clip, cs = _cs](PhScene &scene) {
    PhObject *owner = findOwner(scene, selected);
    const auto set = [&](PhScenePropertyEdit edit) {
      if (const auto *node = dynamic_cast<PhNode *>(owner);
          node && node->isPropertyLocked(edit.name))
        return;
      PhPropertyEditSession session;
      session.apply(cs, edit.target.get(), std::move(edit.name),
                    std::move(edit.value));
    };
    if (auto *host = dynamic_cast<PhAnimationHost *>(owner)) {
      if (!host->clip().get()) {
        if (auto edit = phMakeRefEdit(owner, "clip", clip->id(), clip))
          set(std::move(*edit));
      } else {
        auto clips = host->clips();
        clips.push_back(clip);
        set({PhRef<PhObject>(owner), "clips",
             PhVariant(std::make_shared<decltype(clips)>(clips))});
      }
      host->show(clip);
      return;
    }
    if (owner && playsClips(owner)) {
      if (auto edit = phMakeRefEdit(owner, "clip", clip->id(), clip))
        set(std::move(*edit));
      return;
    }
    PhObject *picked = scene.findObjectById(selected.objectId);
    auto *node = picked ? dynamic_cast<PhSceneNode *>(nodeOf(picked)) : nullptr;
    auto component = node ? makeAnimation(*node) : nullptr;
    if (!component || node->isLockedInHierarchy())
      return;
    // Set before it is added, so that the one step to undo is both.
    dynamic_cast<PhAnimationHost &>(*component).setClip(clip);
    cs->execute(std::make_unique<PhAddComponentCommand>(node, component));
  });
  refresh();
}

void PhTimelineModel::editCopy() {
  auto rt = runtime();
  if (!rt || !_cs || !_snapshot.readOnly)
    return;
  std::shared_ptr<PhAnimationClipResource> source;
  rt->runTaskSync(
      [&](PhScene &scene) { source = clipOf(findOwner(scene, _selected)); });
  if (!source)
    return;
  const QString path =
      phCreateAskedAsset(QStringLiteral("AnimationClipResource"),
                         QString::fromStdString(source->name()));
  if (path.isEmpty())
    return;
  if (const auto copy = std::dynamic_pointer_cast<PhAnimationClipResource>(
          phResolveAssetResource(path)))
    replaceWithCopy(copy);
  phOpenMadeAsset(path);
}

void PhTimelineModel::replaceWithCopy(
    const std::shared_ptr<PhAnimationClipResource> &copy) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postTask([selected = _selected, copy, cs = _cs](PhScene &scene) {
    PhObject *owner = findOwner(scene, selected);
    const auto source = clipOf(owner);
    if (!source || source == copy)
      return;
    copy->setClip(*source->clip());
    std::vector<PhScenePropertyEdit> edits;
    auto *host = dynamic_cast<PhAnimationHost *>(owner);
    if (host)
      edits = replaceClip(*host, *owner, source, copy);
    else if (auto edit = phMakeRefEdit(owner, "clip", copy->id(), copy))
      edits.push_back(std::move(*edit));
    std::erase_if(edits, [](const PhScenePropertyEdit &edit) {
      const auto *node = dynamic_cast<PhNode *>(edit.target.get());
      return node && node->isPropertyLocked(edit.name);
    });
    if (edits.empty())
      return;
    {
      PhCommandGroupScope group(cs, edits.size(), "Edit a Copy");
      for (PhScenePropertyEdit &edit : edits) {
        PhPropertyEditSession session;
        session.apply(cs, edit.target.get(), std::move(edit.name),
                      std::move(edit.value));
      }
    }
    if (host)
      host->show(copy);
  });
  refresh();
}

void PhTimelineModel::showAsset(const std::shared_ptr<PhResource> &asset) {
  if (!asset)
    return;
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  const auto plays = [&](PhObject *obj) {
    if (auto *host = dynamic_cast<PhAnimationHost *>(obj))
      return std::ranges::any_of(
          clipsOf(*host), [&](const auto &clip) { return clip == asset; });
    return obj && (timelineAssetOf(obj) == asset || clipOf(obj) == asset);
  };
  const auto show = [&](PhObject *obj) {
    if (auto *host = dynamic_cast<PhAnimationHost *>(obj);
        host && host->current() != asset && !host->playing())
      host->show(std::dynamic_pointer_cast<PhAnimationClipResource>(asset));
  };

  // What is shown already, or else the first that plays it: of this scene, and
  // then of the others.
  if (auto rt = runtime()) {
    bool isShown = false;
    rt->runTaskSync([&](PhScene &scene) {
      PhObject *owner = findOwner(scene, _selected);
      if ((isShown = plays(owner)))
        show(owner);
    });
    if (isShown) {
      _notice.clear();
      refresh();
      return;
    }
  }
  std::vector<std::string> ids{_sceneId};
  for (const auto &info : scenes.sceneInfos())
    if (info.id != _sceneId)
      ids.push_back(info.id);
  for (const std::string &sceneId : ids) {
    auto rt = sceneId.empty() ? nullptr : scenes.findRuntimeForSceneId(sceneId);
    if (!rt)
      continue;
    std::string ownerId, nodeId;
    rt->runTaskSync([&](PhScene &scene) {
      for (PhObject *obj : scene.collectObjects())
        if (dynamic_cast<PhComponent *>(obj) && !isEditorObject(obj) &&
            plays(obj)) {
          show(obj);
          ownerId = obj->id();
          nodeId = nodeOf(obj)->id();
          return;
        }
    });
    if (ownerId.empty())
      continue;
    emit nodeRequested(QString::fromStdString(nodeId),
                       QString::fromStdString(sceneId));
    // The one that plays it, where its node has another besides.
    _sceneId = sceneId;
    _selected.objectId = ownerId;
    _selected.otherIds.clear();
    _picked = {ownerId};
    _notice.clear();
    refresh();
    return;
  }
  const bool isClip =
      std::dynamic_pointer_cast<PhAnimationClipResource>(asset) != nullptr;
  _sceneId.clear();
  _selected.objectId.clear();
  _selected.otherIds.clear();
  _picked.clear();
  _notice = (isClip ? tr("Nothing in the open scenes plays “%1”.\nTo edit it, "
                         "put it on a node's Animation component.")
                    : tr("Nothing in the open scenes plays “%1”.\nTo edit it, "
                         "put it on a node's Timeline component."))
                .arg(QString::fromStdString(asset->name()));
  publishSnapshot({});
}

QString PhTimelineModel::emptyText() const {
  if (!_notice.isEmpty())
    return _notice;
  return _snapshot.canAnimate
             ? tr("“%1” has no animation yet.").arg(_snapshot.name)
             : tr("Select something to animate, or a Timeline.");
}

void PhTimelineModel::showAddPropertyMenu() {
  auto rt = runtime();
  if (!rt)
    return;
  QVariantMap tree;
  rt->runTaskSync([&](PhScene &scene) {
    if (auto *host =
            dynamic_cast<PhAnimationHost *>(findOwner(scene, _selected)))
      if (PhSceneNode *node = host->animatedNode())
        tree = keyableTree(*host, *node);
  });
  if (tree.isEmpty())
    return;
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setToolTipsVisible(true);
  addKeyables(*menu, tree);
  menu->popup(QCursor::pos());
}

void PhTimelineModel::addKeyables(QMenu &menu, const QVariantMap &entry) {
  const QString id = entry["id"].toString();
  QStringList keyed;
  for (const QVariant &track : std::as_const(_snapshot.tracks))
    if (const QVariantMap t = track.toMap(); t["target"].toString() == id)
      for (const QVariant &p : t["properties"].toList())
        keyed << p.toMap()["path"].toString();
  addPropertyActions(menu, entry["properties"].toList(), keyed,
                     [this, id](const QString &path) { keyObject(id, path); });
  for (const char *below : {"parts", "children"}) {
    bool isFirst = true;
    for (const QVariant &each : entry[below].toList()) {
      const QVariantMap m = each.toMap();
      const QString reason = m["reason"].toString();
      if (reason.isEmpty() && m["properties"].toList().isEmpty() &&
          m["children"].toList().isEmpty())
        continue;
      if (std::exchange(isFirst, false) && !menu.isEmpty())
        menu.addSeparator();
      if (!reason.isEmpty()) {
        QAction *action = menu.addAction(m["name"].toString());
        action->setEnabled(false);
        action->setToolTip(reason);
        continue;
      }
      QMenu *sub = menu.addMenu(m["name"].toString());
      sub->setToolTipsVisible(true);
      addKeyables(*sub, m);
    }
  }
}

void PhTimelineModel::addPropertyActions(
    QMenu &menu, const QVariantList &properties, const QStringList &keyed,
    const std::function<void(const QString &)> &add) {
  QString declaredBy;
  for (const QVariant &p : properties) {
    const QVariantMap m = p.toMap();
    const QString path = m["path"].toString();
    if (const QString by = m["declaredBy"].toString(); by != declaredBy) {
      if (!declaredBy.isEmpty())
        menu.addSeparator();
      declaredBy = by;
    }
    menu.addAction(m["label"].toString(), this, [add, path] { add(path); })
        ->setEnabled(!keyed.contains(path));
  }
}

void PhTimelineModel::keyObject(const QString &objectId, const QString &path) {
  int row = static_cast<int>(_snapshot.tracks.size());
  for (int i = 0; i < _snapshot.tracks.size(); ++i)
    if (trackAt(i)["target"].toString() == objectId)
      row = i;
  postTimelineEdit(
      [selected = _selected, id = objectId.toStdString(),
       p = path.toStdString(),
       time = _playhead](PhScene &scene, PhTimeline &tl) {
        auto *host =
            dynamic_cast<PhAnimationHost *>(findOwner(scene, selected));
        PhObject *obj = scene.findObjectById(id);
        if (!host || !obj)
          return false;
        const auto keyable = keyableAt(*obj, p);
        const int track = PhClipTimeline::objectTrack(tl, *host, *obj);
        return keyable && track >= 0 &&
               PhTimelineEdits::addKey(tl, track, time, p, keyable->first,
                                       keyable->second);
      },
      After::Keep);
  emit trackExpandRequested(row);
}

// ── Context menus ───────────────────────────────────────────────────────────

QVariantMap PhTimelineModel::trackAt(int track) const {
  if (track < 0 || track >= _snapshot.tracks.size())
    return {};
  return _snapshot.tracks[track].toMap();
}

QVariantList PhTimelineModel::candidatesFor(int kind) const {
  const QString key = candidateKey(static_cast<PhTimelineTrackKind>(kind));
  return key.isEmpty() ? QVariantList{} : _snapshot.candidates[key].toList();
}

void PhTimelineModel::addClipActions(QMenu &menu, int track, double time) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const auto kind = static_cast<PhTimelineTrackKind>(t["kind"].toInt());
  // The clip the action makes is appended, so it lands at the track's count.
  const int made = t["clips"].toList().size();

  if (kind == PhTimelineTrackKind::Marker) {
    const QString name = tr("Marker %1").arg(made + 1);
    menu.addAction(tr("Add Marker Here"), this,
                   [this, track, time, name, made] {
                     addClip(track, time, 0.0, name);
                     emit clipSelectionRequested(track, made);
                   });
    menu.addAction(tr("Add Marker with Length Here"), this,
                   [this, track, time, name, made] {
                     addClip(track, time, kDefaultActivationLength, name);
                     emit clipSelectionRequested(track, made);
                   });
    return;
  }
  if (kind == PhTimelineTrackKind::Animation) {
    // Keys are added on the track's property rows; an empty clip is where
    // they go when they should start somewhere other than the first key.
    menu.addAction(tr("Add Empty Clip Here"), this, [this, track, time, made] {
      addClip(track, time, 0.0, QString());
      emit clipSelectionRequested(track, made);
    });
    return;
  }

  if (kind == PhTimelineTrackKind::Music) {
    // It names nothing: there is one clock, and what plays by it is in graphs.
    menu.addAction(tr("Start Music Here"), this, [this, track, time, made] {
      addClip(track, time, 0.0, QString());
      emit clipSelectionRequested(track, made);
    });
    return;
  }

  const QVariantList candidates = kind == PhTimelineTrackKind::AnimationClips
                                      ? t["candidates"].toList()
                                      : candidatesFor(static_cast<int>(kind));
  if (candidates.isEmpty()) {
    menu.addAction(kind == PhTimelineTrackKind::AnimationClips
                       ? t["noteWarns"].toBool()
                             ? tr("No Animation to play clips: set a target "
                                  "first")
                             : tr("The Animation has no clips")
                   : kind == PhTimelineTrackKind::Activation
                       ? tr("No nodes in this scene")
                   : kind == PhTimelineTrackKind::Timeline
                       ? tr("No other timelines in this scene to play")
                   : kind == PhTimelineTrackKind::Scene
                       ? tr("No other scenes are open")
                       : tr("No %1 players in this scene")
                             .arg(kindName(kind).toLower()))
        ->setEnabled(false);
    return;
  }
  QMenu *add = menu.addMenu(tr("Add Clip Here"));
  for (const QVariant &c : candidates) {
    const QVariantMap m = c.toMap();
    const QString id = m["id"].toString();
    const double length = m["duration"].toDouble();
    const QString text =
        length > 0.0
            ? tr("%1  (%2 s)").arg(m["name"].toString()).arg(length, 0, 'f', 2)
            : m["name"].toString();
    add->addAction(text, this, [this, track, time, id, made] {
      addClip(track, time, 0.0, id);
      emit clipSelectionRequested(track, made);
    });
  }
}

void PhTimelineModel::showClipMenu(int track, int clip) {
  const QVariantList clips = trackAt(track)["clips"].toList();
  if (clip < 0 || clip >= clips.size())
    return;
  const QVariantMap c = clips[clip].toMap();
  const double start = c["start"].toDouble();
  const int made = clips.size();

  // Non-blocking, as the other panels' menus: an edit refreshes the snapshot
  // and rebuilds the delegate whose click opened the menu.
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Move Playhead to Start"), this,
                  [this, start] { setPlayhead(start); });
  if (!c["node"].toString().isEmpty())
    menu->addAction(tr("Open Timeline"), this,
                    [this, track, clip] { openTimelineOf(track, clip); });
  // What is shown of a clip is not arranged: there is nothing more to do.
  if (_snapshot.showsClip) {
    menu->popup(QCursor::pos());
    return;
  }
  menu->addSeparator();
  menu->addAction(tr("Duplicate"), this, [this, track, clip, made] {
    duplicateClip(track, clip);
    emit clipSelectionRequested(track, made);
  });
  menu->addAction(tr("Close Gap Before"), this,
                  [this, track, clip] { packClip(track, clip); });
  menu->addSeparator();
  QAction *del = menu->addAction(tr("Delete"), this, [this, track, clip] {
    deleteClip(track, clip);
    emit clipSelectionRequested(-1, -1);
  });
  del->setShortcut(QKeySequence::Delete);
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showLaneMenu(int track, double time) {
  if (trackAt(track).isEmpty())
    return;
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  if (!_snapshot.showsClip) {
    addClipActions(*menu, track, std::max(time, 0.0));
    menu->addSeparator();
  }
  menu->addAction(tr("Move Playhead Here"), this,
                  [this, time] { setPlayhead(time); });
  if (static_cast<PhTimelineTrackKind>(trackAt(track)["kind"].toInt()) ==
      PhTimelineTrackKind::Animation)
    addPasteAction(*menu, track, {});
  menu->popup(QCursor::pos());
}

void PhTimelineModel::addMotionActions(QMenu &menu,
                                       const QStringList &objectIds,
                                       int track) {
  QStringList names;
  std::vector<const PhMotionPresets::Preset *> taken, put;
  bool hasText = false;
  bool hasShapes = false;
  bool hasLayers = false;
  bool hasColors = false;
  bool hasParts = false;
  if (auto rt = runtime(); rt && !objectIds.isEmpty() && !_snapshot.readOnly)
    rt->runTaskSync([&](PhScene &scene) {
      PhObject *owner = findOwner(scene, _selected);
      const PhTimeline timeline = owner ? timelineOf(owner) : PhTimeline();
      std::vector<PhMotionPresets::Subject> subjects;
      for (const QString &id : objectIds)
        if (PhObject *obj = scene.findObjectById(id.toStdString())) {
          names << PhTimelineOwner::targetName(obj);
          subjects.push_back(PhMotionPresets::subjectOf(*obj));
          for (const int on : tracksOf(timeline, obj->id(), track))
            for (const auto *each :
                 PhMotionPresets::putAt(timeline, on, _playhead))
              if (std::ranges::find(put, each) == put.end())
                put.push_back(each);
        }
      for (const auto &preset : PhMotionPresets::all())
        if (std::ranges::any_of(subjects, [&](const auto &subject) {
              return PhMotionPresets::takes(subject, preset);
            }))
          taken.push_back(&preset);
      hasText = std::ranges::any_of(objectIds, [&](const QString &id) {
        PhObject *obj = scene.findObjectById(id.toStdString());
        return obj && PhTextMotions::textOf(*obj);
      });
      hasShapes = std::ranges::any_of(objectIds, [&](const QString &id) {
        PhObject *obj = scene.findObjectById(id.toStdString());
        return obj && !PhShapeMotions::shapesOf(*obj).empty();
      });
      hasLayers = std::ranges::any_of(objectIds, [&](const QString &id) {
        PhObject *obj = scene.findObjectById(id.toStdString());
        return obj && PhWipeMotions::layerOf(*obj);
      });
      hasColors = std::ranges::any_of(objectIds, [&](const QString &id) {
        PhObject *obj = scene.findObjectById(id.toStdString());
        return obj && PhGradientMotions::takes(*obj);
      });
      hasParts = std::ranges::any_of(objectIds, [&](const QString &id) {
        PhObject *obj = scene.findObjectById(id.toStdString());
        return obj && PhPartMotions::partOf(*obj);
      });
    });
  if (taken.empty() && put.empty() && !hasText && !hasShapes && !hasLayers &&
      !hasColors) {
    menu.addAction(names.isEmpty()
                       ? tr("Select what is to move")
                       : tr("%1 cannot be moved").arg(names.join(", ")))
        ->setEnabled(false);
    return;
  }
  // What they go on, as it may be something else than the track looked at.
  menu.addAction(names.size() > 1 ? tr("On %1 objects").arg(names.size())
                                  : tr("On %1").arg(names.front()))
      ->setEnabled(false);
  menu.addSeparator();
  using enum PhMotionPresets::Kind;
  const std::pair<PhMotionPresets::Kind, QString> kinds[] = {
      {In, tr("In")}, {Out, tr("Out")}, {Emphasis, tr("Emphasis")}};
  for (const auto &[kind, title] : kinds) {
    QMenu *sub = menu.addMenu(title);
    if (hasParts)
      for (const auto &motion : PhPartMotions::all())
        if (motion.kind == kind)
          sub->addAction(tr("Template"), this,
                         [this, objectIds, id = QString(motion.id)] {
                           putPartMotion(id, objectIds);
                         });
    // Those that differ by a side are together.
    QString family;
    if (!sub->isEmpty())
      sub->addSeparator();
    for (const auto *preset : taken) {
      if (preset->kind != kind)
        continue;
      const QString name = tr(preset->name);
      const QString first = name.contains(' ') && kind != Emphasis
                                ? name.section(' ', 0, 0)
                                : QString();
      if (first != family && !sub->isEmpty())
        sub->addSeparator();
      family = first;
      sub->addAction(name, this,
                     [this, objectIds, track, id = QString(preset->id)] {
                       putMotion(id, objectIds, track);
                     });
    }
    if (hasLayers && kind != Emphasis) {
      if (!sub->isEmpty())
        sub->addSeparator();
      for (const auto &motion : PhWipeMotions::all())
        if (motion.kind == kind)
          sub->addAction(tr(motion.name), this,
                         [this, objectIds, id = QString(motion.id)] {
                           putWipeMotion(id, objectIds);
                         });
    }
    if (hasLayers && kind == Emphasis)
      sub->addAction(tr(PhShineMotions::kName), this,
                     [this, objectIds] { putShine(objectIds); });
    if (kind == Emphasis && !put.empty()) {
      sub->addSeparator();
      for (const auto *preset : put)
        sub->addAction(tr("Remove %1").arg(tr(preset->name)), this,
                       [this, objectIds, track, id = QString(preset->id)] {
                         takeOffMotion(id, objectIds, track);
                       });
    }
    sub->menuAction()->setVisible(!sub->isEmpty());
  }
  addOwnMotionActions(menu, objectIds, track);
  if (hasText) {
    addTextMotionActions(menu, objectIds);
    addCountUpActions(menu, objectIds);
    addShadowMotionActions(menu, objectIds);
  }
  if (hasShapes)
    addShapeMotionActions(menu, objectIds);
  if (hasColors)
    addColorMotionActions(menu, objectIds);
  addMorphActions(menu, objectIds);
}

void PhTimelineModel::addColorMotionActions(QMenu &menu,
                                            const QStringList &objectIds) {
  QMenu *sub = menu.addMenu(tr("Colors"));
  for (const bool back : {false, true})
    sub->addAction(back ? tr("Flow Back") : tr("Flow"), this,
                   [this, objectIds, back] { putColorFlow(back, objectIds); });
  sub->addSeparator();
  for (const auto &scheme : PhGradientMotions::schemes())
    sub->addAction(gradientIcon(scheme.gradient),
                   tr("To %1").arg(tr(scheme.name)), this,
                   [this, objectIds, id = QString(scheme.id)] {
                     putColorChange(id, objectIds);
                   });
}

void PhTimelineModel::addShadowMotionActions(QMenu &menu,
                                             const QStringList &objectIds) {
  QMenu *sub = menu.addMenu(tr("Shadow"));
  const auto motions = PhShadowMotions::all();
  for (size_t i = 0; i < motions.size(); ++i) {
    const auto &motion = motions[i];
    if (i > 0 && (motion.style != motions[i - 1].style ||
                  motion.kind == PhMotionPresets::Kind::Emphasis))
      sub->addSeparator();
    sub->addAction(tr(motion.name), this,
                   [this, objectIds, id = QString(motion.id)] {
                     putShadowMotion(id, objectIds);
                   });
  }
}

void PhTimelineModel::addMorphActions(QMenu &menu,
                                      const QStringList &objectIds) {
  bool takesPlain = false;
  std::vector<PhMorphMotions::Other> others;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      std::vector<std::string> ids;
      for (const QString &id : objectIds)
        ids.push_back(id.toStdString());
      takesPlain = PhMorphMotions::takesPlain(scene, ids);
      others = PhMorphMotions::othersFor(scene, ids);
    });
  if (!takesPlain && others.empty())
    return;
  QMenu *sub = menu.addMenu(tr("Morph Into"));
  const auto add = [&](QMenu *to, const QString &name, const QString &into) {
    to->addAction(name, this,
                  [this, objectIds, into] { putMorph(into, objectIds); });
  };
  if (takesPlain)
    for (const auto &each : PhMorphMotions::plain())
      add(sub, tr(each.name), QString(each.id));
  if (others.empty())
    return;
  // What has several shapes first: each of those is there by itself too.
  std::ranges::stable_partition(others, &PhMorphMotions::Other::isGroup);
  // A picture made into shapes has hundreds.
  constexpr size_t kMost = 30;
  for (size_t i = 0; i < std::min(others.size(), kMost); ++i) {
    if (i == 0 || others[i - 1].isGroup != others[i].isGroup)
      sub->addSeparator();
    // An ampersand would be a shortcut's.
    add(sub, QString::fromStdString(others[i].name).replace("&", "&&"),
        QString::fromStdString(others[i].id));
  }
  if (others.size() > kMost)
    sub->addAction(tr("and %1 more").arg(others.size() - kMost))
        ->setEnabled(false);
}

void PhTimelineModel::addShapeMotionActions(QMenu &menu,
                                            const QStringList &objectIds) {
  menu.addSeparator();
  QMenu *sub = menu.addMenu(tr("Draw"));
  const auto motions = PhShapeMotions::all();
  for (size_t i = 0; i < motions.size(); ++i) {
    if (i > 0 && motions[i].kind != motions[i - 1].kind)
      sub->addSeparator();
    sub->addAction(tr(motions[i].name), this,
                   [this, objectIds, id = QString(motions[i].id)] {
                     putShapeMotion(id, objectIds);
                   });
  }
}

void PhTimelineModel::addTextMotionActions(QMenu &menu,
                                           const QStringList &objectIds) {
  menu.addSeparator();
  const QString titles[] = {tr("Letter by Letter"), tr("Word by Word"),
                            tr("Line by Line")};
  for (size_t i = 0; i < std::size(kTextUnits); ++i) {
    const auto &[id, unit] = kTextUnits[i];
    std::vector<const PhTextMotions::Motion *> taken;
    if (auto rt = runtime())
      rt->runTaskSync([&, by = unit](PhScene &scene) {
        for (const auto &motion : PhTextMotions::all())
          if (std::ranges::any_of(objectIds, [&](const QString &object) {
                PhObject *obj = scene.findObjectById(object.toStdString());
                const auto *text = obj ? PhTextMotions::textOf(*obj) : nullptr;
                return text && PhTextMotions::takes(*text, motion, by);
              }))
            taken.push_back(&motion);
      });
    QMenu *sub = menu.addMenu(titles[i]);
    // One word or line alone would be all of the text at once.
    sub->setEnabled(!taken.empty());
    for (size_t m = 0; m < taken.size(); ++m) {
      if (m > 0 && taken[m]->kind != taken[m - 1]->kind)
        sub->addSeparator();
      sub->addAction(tr(taken[m]->name), this,
                     [this, objectIds, unit = QString(id),
                      motion = QString(taken[m]->id)] {
                       putTextMotion(motion, unit, objectIds);
                     });
    }
  }
}

void PhTimelineModel::addCountUpActions(QMenu &menu,
                                        const QStringList &objectIds) {
  std::vector<std::string> numbers;
  int texts = 0; // with any
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      for (const QString &object : objectIds)
        if (PhObject *obj = scene.findObjectById(object.toStdString()))
          if (const auto *text = PhTextMotions::textOf(*obj))
            if (auto its = PhTextMotions::numbersOf(*text); !its.empty()) {
              numbers = std::move(its);
              ++texts;
            }
    });
  menu.addSeparator();
  // Of several texts each of the numbers, as they are others in each.
  if (texts != 1 || numbers.size() == 1) {
    menu.addAction(tr("Count Up"), this,
                   [this, objectIds] { putCountUp(0, objectIds); })
        ->setEnabled(texts > 0);
    return;
  }
  QMenu *sub = menu.addMenu(tr("Count Up"));
  sub->addAction(tr("All Numbers"), this,
                 [this, objectIds] { putCountUp(0, objectIds); });
  sub->addSeparator();
  constexpr size_t kMostListed = 20;
  for (size_t i = 0; i < std::min(numbers.size(), kMostListed); ++i)
    sub->addAction(QString::fromStdString(numbers[i]), this,
                   [this, objectIds, number = static_cast<int>(i) + 1] {
                     putCountUp(number, objectIds);
                   });
}

void PhTimelineModel::showMotionMenu(int track) {
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const QStringList targets = motionTargets(track);
  // Of several for one object the track that is selected, if it is for that.
  const bool isOnTrack =
      targets.size() == 1 && trackAt(track)["target"].toString() == targets[0];
  addMotionActions(*menu, targets, isOnTrack ? track : -1);
  menu->popup(QCursor::pos());
}

void PhTimelineModel::addPasteAction(QMenu &menu, int track,
                                     const QString &path) {
  QAction *paste =
      menu.addAction(tr("Paste Keys at Playhead"), this,
                     [this, track, path] { pasteKeys(track, path); });
  paste->setShortcut(QKeySequence::Paste);
  paste->setEnabled(!_snapshot.readOnly && copiedKeys().has_value());
}

void PhTimelineModel::showAddTrackMenu() {
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const auto offer = [this, menu](const QString &text, PhTimelineTrackKind kind,
                                  const QString &name) {
    menu->addAction(text, this, [this, kind, name] { addTrack(kind, name); });
  };
  using enum PhTimelineTrackKind;
  offer(tr("Animation"), Animation, "Animation");
  QMenu *clips = menu->addMenu(tr("Animation Clips"));
  const QVariantList animations = _snapshot.candidates["animations"].toList();
  if (animations.isEmpty())
    clips->addAction(tr("No Animations in this scene"))->setEnabled(false);
  for (const QVariant &each : animations) {
    const QVariantMap m = each.toMap();
    clips->addAction(m["name"].toString(), this, [this, m] {
      addTrack(AnimationClips, m["name"].toString(), m["id"].toString());
    });
  }
  offer(tr("Audio"), Audio, "Audio");
  offer(tr("Media"), Media, "Media");
  offer(tr("Activation"), Activation, "Activation");
  offer(tr("Marker"), Marker, "Marker");
  offer(tr("Music"), Music, "Music");
  offer(tr("Timeline"), Timeline, "Timelines");
  offer(tr("Scene"), Scene, "Scenes");
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showTimelinesMenu() {
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  for (const QVariant &each : std::as_const(_snapshot.timelines)) {
    const QVariantMap m = each.toMap();
    menu->addAction(m["name"].toString(), this,
                    [this, id = m["id"].toString()] { animateOn(id); });
  }
  menu->popup(QCursor::pos());
}

// Of the target as it is when asked: what can be keyed on it changes without an
// edit here, as when its graph has compiled.
void PhTimelineModel::showTrackMenu(int track) {
  runAndSnapshot({}, [this, track] { openTrackMenu(track); });
}

void PhTimelineModel::openTrackMenu(int track) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const bool muted = t["muted"].toBool();
  const int count = _snapshot.tracks.size();

  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const auto kind = static_cast<PhTimelineTrackKind>(t["kind"].toInt());
  const QString current = t["target"].toString();
  const auto addTargets = [&](const char *key, const QString &none) {
    QMenu *targets = menu->addMenu(tr("Target"));
    const QVariantList objects = _snapshot.candidates[key].toList();
    if (objects.isEmpty())
      targets->addAction(none)->setEnabled(false);
    for (const QVariant &o : objects) {
      const QVariantMap m = o.toMap();
      const QString id = m["id"].toString();
      QAction *a =
          targets->addAction(m["name"].toString(), this,
                             [this, track, id] { setTrackTarget(track, id); });
      a->setCheckable(true);
      a->setChecked(id == current);
    }
  };
  if (kind == PhTimelineTrackKind::AnimationClips) {
    addTargets("animations", tr("No Animations in this scene"));
    menu->addSeparator();
  }
  if (kind == PhTimelineTrackKind::Animation) {
    // What the track animates, and which of its properties.
    if (_snapshot.targetable)
      addTargets("objects", tr("No objects in this scene"));

    QMenu *add = menu->addMenu(tr("Add Property"));
    const QVariantList animatable = animatableOf(track);
    QStringList keyed;
    for (const QVariant &p : t["properties"].toList())
      keyed << p.toMap()["path"].toString();
    if (current.isEmpty())
      add->addAction(_snapshot.targetable
                         ? tr("There is nothing here to animate: set a target "
                              "first")
                         : tr("This clip animates no object: its keys are "
                              "edited here, its values read in the graph"))
          ->setEnabled(false);
    else if (animatable.isEmpty())
      add->addAction(tr("Nothing on the target can be animated"))
          ->setEnabled(false);
    addPropertyActions(
        *add, animatable, keyed,
        [this, track](const QString &path) { addKey(track, path); });
    if (!current.isEmpty()) {
      const QString node = nodeIdOf(current);
      addMotionActions(*menu->addMenu(tr("Motion")), {node},
                       node == current ? track : -1);
    }
    menu->addSeparator();
  }
  // A clip's track is an object it moves: not renamed, moved or deleted here.
  if (_snapshot.showsClip) {
    menu->popup(QCursor::pos());
    return;
  }
  addClipActions(*menu, track, _playhead);
  menu->addSeparator();
  menu->addAction(tr("Rename"), this,
                  [this, track] { emit trackRenameRequested(track); });
  menu->addAction(muted ? tr("Unmute") : tr("Mute"), this,
                  [this, track, muted] { setTrackMuted(track, !muted); });
  menu->addAction(tr("Move Up"), this,
                  [this, track] { moveTrack(track, track - 1); })
      ->setEnabled(track > 0);
  menu->addAction(tr("Move Down"), this,
                  [this, track] { moveTrack(track, track + 1); })
      ->setEnabled(track + 1 < count);
  menu->addSeparator();
  menu->addAction(tr("Delete Track"), this, [this, track] {
    deleteTrack(track);
    emit clipSelectionRequested(-1, -1);
  });
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showPropertyMenu(int track, const QString &path) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const bool hasTarget = !t["target"].toString().isEmpty();
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Add Key at Playhead"), this,
                  [this, track, path] { addKey(track, path); })
      ->setEnabled(hasTarget);
  addPasteAction(*menu, track, path);
  menu->addSeparator();
  menu->addAction(tr("Remove Property"), this,
                  [this, track, path] { removeProperty(track, path); });
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showKeyMenu(const QVariantList &keys) {
  // Each as the snapshot has it.
  QVariantList shown;
  for (const PhKeyEdits::Key &wanted : keysOf(keys))
    for (const QVariant &property :
         trackAt(wanted.track)["properties"].toList())
      if (const QVariantMap row = property.toMap();
          row["path"].toString().toStdString() == wanted.path)
        for (const QVariant &each : row["keys"].toList())
          if (const QVariantMap key = each.toMap();
              key["clip"] == wanted.clip &&
              std::abs(key["local"].toDouble() - wanted.time) < kKeyEpsilon)
            shown.push_back(key);
  if (shown.isEmpty())
    return;
  const double at = shown.back().toMap()["time"].toDouble();

  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Move Playhead to Key"), this,
                  [this, at] { setPlayhead(at); });
  menu->addSeparator();
  // What they do now, when it is the same.
  const auto now = [&](const char *what) {
    const int first = shown[0].toMap()[what].toInt();
    return std::ranges::all_of(shown,
                               [&](const QVariant &key) {
                                 return key.toMap()[what].toInt() == first;
                               })
               ? first
               : -1;
  };
  const int interpNow = now("interp"), easingNow = now("easing");
  const auto add = [&](QMenu *to, const QString &name, PhKeyInterp interp,
                       std::optional<PhKeyEase> ease = {}) {
    QAction *action = to->addAction(name, this, [this, keys, interp, ease] {
      postTimelineEdit(
          [keys = keysOf(keys), interp, ease](PhScene &, PhTimeline &tl) {
            return PhKeyEdits::setInterp(tl, keys, interp, ease);
          });
    });
    action->setCheckable(true);
    action->setChecked(interpNow == static_cast<int>(interp) &&
                       (interp != PhKeyInterp::Eased ||
                        easingNow == static_cast<int>(ease->easing)));
    return action;
  };
  // Hold, straight, or smooth into the next key.
  add(menu, tr("Smooth"), PhKeyInterp::Auto);
  add(menu, tr("Linear"), PhKeyInterp::Linear);
  add(menu, tr("Hold"), PhKeyInterp::Constant);
  // Off this one slowly, onto the next, or both, each by a number of functions.
  using enum PhTweenEasing;
  static constexpr struct {
    const char *name;
    PhTweenEasing in, out, inOut;
  } kFamilies[] = {
      {QT_TR_NOOP("Sine"), EaseInSine, EaseOutSine, EaseInOutSine},
      {QT_TR_NOOP("Quad"), EaseInQuad, EaseOutQuad, EaseInOutQuad},
      {QT_TR_NOOP("Cubic"), EaseInCubic, EaseOutCubic, EaseInOutCubic},
      {QT_TR_NOOP("Quart"), EaseInQuart, EaseOutQuart, EaseInOutQuart},
      {QT_TR_NOOP("Quint"), EaseInQuint, EaseOutQuint, EaseInOutQuint},
      {QT_TR_NOOP("Expo"), EaseInExpo, EaseOutExpo, EaseInOutExpo},
      {QT_TR_NOOP("Circ"), EaseInCirc, EaseOutCirc, EaseInOutCirc},
      {QT_TR_NOOP("Back"), EaseInBack, EaseOutBack, EaseInOutBack},
      {QT_TR_NOOP("Elastic"), EaseInElastic, EaseOutElastic, EaseInOutElastic},
      {QT_TR_NOOP("Bounce"), EaseInBounce, EaseOutBounce, EaseInOutBounce}};
  const auto addEases = [&](const QString &name, auto easingOf) {
    QMenu *eases = menu->addMenu(name);
    for (const auto &family : kFamilies) {
      PhKeyEase ease;
      ease.easing = easingOf(family);
      add(eases, tr(family.name), PhKeyInterp::Eased, ease)
          ->setIcon(easingIcon(ease.easing, eases->palette()));
    }
  };
  addEases(tr("Ease In"), [](const auto &family) { return family.in; });
  addEases(tr("Ease Out"), [](const auto &family) { return family.out; });
  addEases(tr("Ease In Out"), [](const auto &family) { return family.inOut; });
  // By handles in the graph, which begin as what it does now.
  std::optional<PhKeyEase> handles;
  if (interpNow == static_cast<int>(PhKeyInterp::Eased) && easingNow >= 0)
    handles = PhKeyEase::like(static_cast<PhTweenEasing>(easingNow));
  else if (interpNow == static_cast<int>(PhKeyInterp::Linear))
    handles = PhKeyEase::like(PhTweenEasing::Linear);
  add(menu, tr("Custom Curve"), PhKeyInterp::Handles, handles);
  menu->addSeparator();
  const PhKeyEdits::Keys all = keysOf(keys);
  menu->addAction(tr("Stagger..."), this, &PhTimelineModel::staggerRequested)
      ->setEnabled(std::ranges::any_of(all, [&](const PhKeyEdits::Key &key) {
        return key.track != all[0].track || key.path != all[0].path;
      }));
  menu->addAction(tr("Cut"), this,
                  [this, keys] {
                    copyKeys(keys);
                    deleteKeys(keys);
                  })
      ->setShortcut(QKeySequence::Cut);
  menu->addAction(tr("Copy"), this, [this, keys] { copyKeys(keys); })
      ->setShortcut(QKeySequence::Copy);
  bool isMotion = false;
  if (auto rt = runtime())
    rt->runTaskSync([&](PhScene &scene) {
      if (PhObject *owner = findOwner(scene, _selected))
        isMotion = !keysByNode(scene, timelineOf(owner), all).empty();
    });
  menu->addAction(tr("Save as Motion..."), this,
                  [this, keys] { askToSaveMotion(keys); })
      ->setEnabled(isMotion && all.size() > 1);
  QAction *del =
      menu->addAction(shown.size() > 1 ? tr("Delete %1 Keys").arg(shown.size())
                                       : tr("Delete Key"),
                      this, [this, keys] { deleteKeys(keys); });
  del->setShortcut(QKeySequence::Delete);
  menu->popup(QCursor::pos());
}
