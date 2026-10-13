#include "PhSequencerModel.hpp"
#include <PhEngine.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhRef.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTimeline.hpp>
#include <PhTimelineComponent2d.hpp>
#include <PhTimelineComponent3d.hpp>
#include <PhTimelinePlayer.hpp>
#include <PhVariant.hpp>
#include <QPointer>
#include <QVariantMap>
#include <optional>

namespace {

// The timeline component behind a selection: the object itself when it is a
// timeline component, otherwise the first one on the selected node.
PhObject *findTimelineComp(PhScene &scene, const std::string &objectId) {
  PhObject *obj = scene.findObjectById(objectId);
  if (!obj)
    return nullptr;
  if (dynamic_cast<PhTimelineComponent3d *>(obj) ||
      dynamic_cast<PhTimelineComponent2d *>(obj))
    return obj;
  if (auto *n3 = dynamic_cast<PhNode3d *>(obj))
    for (auto *c : n3->getAllComponents())
      if (dynamic_cast<PhTimelineComponent3d *>(c))
        return c;
  if (auto *n2 = dynamic_cast<PhNode2d *>(obj))
    for (auto *c : n2->getAllComponents())
      if (dynamic_cast<PhTimelineComponent2d *>(c))
        return c;
  return nullptr;
}

const PhTimeline *activeTimelineOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return &c3->player().activeTimeline();
  if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner))
    return &c2->player().activeTimeline();
  return nullptr;
}

void scrub(PhObject *owner, double time) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner)) {
    c3->setTime(time);
    c3->evaluateNow();
  } else if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner)) {
    c2->setTime(time);
    c2->evaluateNow();
  }
}

bool playingOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->playing();
  if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner))
    return c2->playing();
  return false;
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
  }
  return {};
}

QVariantList buildTracks(const PhTimeline &tl) {
  QVariantList out;
  int trackIndex = 0;
  for (const auto &track : tl.tracks()) {
    QVariantList clips;
    int clipIndex = 0;
    for (const auto &clip : track.clips) {
      QVariantMap cm;
      cm["index"] = clipIndex++;
      cm["start"] = clip.start;
      cm["duration"] = clip.footprint();
      cm["reference"] = QString::fromStdString(clip.reference);
      cm["label"] = clip.reference.empty() ? QStringLiteral("clip")
                                           : QString::fromStdString(clip.reference);
      clips.push_back(cm);
    }
    QVariantMap tm;
    tm["index"] = trackIndex++;
    tm["kind"] = static_cast<int>(track.kind);
    tm["kindName"] = kindName(track.kind);
    tm["name"] = QString::fromStdString(track.name);
    tm["muted"] = track.muted;
    tm["clips"] = clips;
    out.push_back(tm);
  }
  return out;
}

} // namespace

PhSequencerModel::PhSequencerModel(QObject *parent) : QObject(parent) {}
PhSequencerModel::~PhSequencerModel() = default;

std::shared_ptr<PhSceneRuntime> PhSequencerModel::runtime() const {
  if (_sceneId.empty())
    return nullptr;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(_sceneId) : nullptr;
}

void PhSequencerModel::setSelection(
    const PhSelectionModel::Selection &selection) {
  _sceneId = selection.sceneId;
  _objectId = selection.activeId();
  refresh();
}

void PhSequencerModel::publishSnapshot(QVariantList tracks, QString name,
                                       double duration, double playhead,
                                       bool playing, bool hasTarget) {
  _tracks = std::move(tracks);
  _targetName = std::move(name);
  _duration = duration;
  _playhead = playhead;
  _playing = playing;
  _hasTarget = hasTarget;
  emit changed();
  emit playheadChanged();
}

void PhSequencerModel::runAndSnapshot(
    std::function<void(PhScene &, PhObject *)> edit) {
  auto rt = runtime();
  if (!rt) {
    publishSnapshot({}, {}, 0.0, _playhead, false, false);
    return;
  }
  QPointer<PhSequencerModel> guard(this);
  const std::string objectId = _objectId;
  const double playhead = _playhead;
  rt->postTask([guard, objectId, playhead,
                edit = std::move(edit)](PhScene &scene) {
    PhObject *owner = findTimelineComp(scene, objectId);
    if (owner && edit)
      edit(scene, owner);

    QVariantList tracks;
    QString name;
    double duration = 0.0;
    bool playing = false;
    const bool hasTarget = owner != nullptr;
    if (owner) {
      name = QString::fromStdString(
          owner->getName().empty() ? owner->getId() : owner->getName());
      if (const auto *tl = activeTimelineOf(owner)) {
        tracks = buildTracks(*tl);
        duration = tl->effectiveDuration();
      }
      playing = playingOf(owner);
    }

    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard, tracks, name, duration, playhead, playing, hasTarget]() {
            if (guard)
              guard->publishSnapshot(tracks, name, duration, playhead, playing,
                                     hasTarget);
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

void PhSequencerModel::refresh() { runAndSnapshot({}); }

// Route a copy-edit of the owner's whole "timeline" property through the command
// system: the builder computes the new timeline on the runtime thread, and the
// runtime turns the old->new change into an undoable command; then re-scrub so
// the scene reflects the edit and refresh the snapshot.
void PhSequencerModel::postTimelineEdit(
    std::function<void(PhTimeline &)> edit) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  const std::string objectId = _objectId;

  rt->postPropertyEdit(
      0,
      [objectId, edit = std::move(edit)](
          PhScene &scene) -> std::optional<PhScenePropertyEdit> {
        PhObject *owner = findTimelineComp(scene, objectId);
        if (!owner || !owner->hasProperty("timeline"))
          return std::nullopt;
        auto tl = owner->getProperty("timeline").getAs<PhTimeline>();
        if (!tl)
          return std::nullopt;
        PhTimeline edited = *tl;
        edit(edited);
        return PhScenePropertyEdit{
            PhRef<PhObject>(owner), "timeline",
            PhVariant(std::make_shared<PhTimeline>(edited))};
      },
      _cs);

  const double playhead = _playhead;
  rt->postTask([objectId, playhead](PhScene &scene) {
    if (auto *owner = findTimelineComp(scene, objectId))
      scrub(owner, playhead);
  });
  refresh();
}

void PhSequencerModel::setPlayhead(double time) {
  _playhead = time;
  emit playheadChanged();
  runAndSnapshot([time](PhScene &, PhObject *owner) { scrub(owner, time); });
}

void PhSequencerModel::play() {
  runAndSnapshot([](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
      c3->play();
    else if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner))
      c2->play();
  });
}

void PhSequencerModel::pause() {
  runAndSnapshot([](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
      c3->pause();
    else if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner))
      c2->pause();
  });
}

void PhSequencerModel::stop() {
  _playhead = 0.0;
  runAndSnapshot([](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
      c3->stop();
    else if (auto *c2 = dynamic_cast<PhTimelineComponent2d *>(owner))
      c2->stop();
    scrub(owner, 0.0);
  });
}

void PhSequencerModel::addTrack(int kind, const QString &name) {
  const auto k = static_cast<PhTimelineTrackKind>(kind);
  const std::string n = name.toStdString();
  postTimelineEdit([k, n](PhTimeline &tl) { tl.addTrack(k, n); });
}

void PhSequencerModel::setTrackMuted(int track, bool muted) {
  postTimelineEdit([track, muted](PhTimeline &tl) {
    auto tracks = tl.getTracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return;
    tracks[static_cast<size_t>(track)].muted = muted;
    tl.setTracks(std::move(tracks));
  });
}

void PhSequencerModel::addClip(int track, double start, double duration,
                               const QString &reference) {
  const std::string ref = reference.toStdString();
  postTimelineEdit([track, start, duration, ref](PhTimeline &tl) {
    auto tracks = tl.getTracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return;
    PhTimelineClip clip;
    clip.start = start;
    clip.duration = duration;
    clip.reference = ref;
    tracks[static_cast<size_t>(track)].clips.push_back(std::move(clip));
    tl.setTracks(std::move(tracks));
  });
}

void PhSequencerModel::moveClip(int track, int clip, double newStart) {
  postTimelineEdit([track, clip, newStart](PhTimeline &tl) {
    auto tracks = tl.getTracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return;
    clips[static_cast<size_t>(clip)].start = newStart < 0.0 ? 0.0 : newStart;
    tl.setTracks(std::move(tracks));
  });
}

void PhSequencerModel::deleteClip(int track, int clip) {
  postTimelineEdit([track, clip](PhTimeline &tl) {
    auto tracks = tl.getTracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return;
    clips.erase(clips.begin() + clip);
    tl.setTracks(std::move(tracks));
  });
}
