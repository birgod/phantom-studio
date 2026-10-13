#include "PhTimelineModel.hpp"
#include <PhAnimationClip.hpp>
#include <PhAnimationComponent2d.hpp>
#include <PhAnimationComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhKeyframe.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhRef.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhVariant.hpp>
#include <QPointer>
#include <QVariantMap>
#include <cmath>
#include <optional>

namespace {

// The animation clip owner behind a selection: the object itself when it
// exposes a reflected "clip" property, otherwise the first animation component
// on the selected node.
PhObject *findClipOwner(PhScene &scene, const std::string &objectId) {
  PhObject *obj = scene.findObjectById(objectId);
  if (!obj)
    return nullptr;
  if (obj->hasProperty("clip"))
    return obj;
  if (auto *n3 = dynamic_cast<PhNode3d *>(obj)) {
    for (auto *c : n3->getAllComponents())
      if (c && c->hasProperty("clip"))
        return c;
  }
  if (auto *n2 = dynamic_cast<PhNode2d *>(obj)) {
    for (auto *c : n2->getAllComponents())
      if (c && c->hasProperty("clip"))
        return c;
  }
  return nullptr;
}

std::shared_ptr<PhAnimationClip> readClip(PhObject *owner) {
  if (!owner)
    return nullptr;
  return owner->getProperty("clip").getAs<PhAnimationClip>();
}

QVariantList buildTracks(const PhAnimationClip &clip) {
  // Shared X extent for faithful curve sampling.
  double end = clip.effectiveDuration();
  for (const auto &tr : clip.tracks())
    end = std::max(end, tr.endTime());
  if (end <= 0.0)
    end = 1.0;
  constexpr int kSamples = 128;

  QVariantList out;
  for (const auto &track : clip.tracks()) {
    QVariantList channels;
    int channelIndex = 0;
    for (const auto &ch : track.channels()) {
      QVariantList keys;
      for (const auto &k : ch.keys()) {
        QVariantMap km;
        km["time"] = k.time;
        km["value"] = k.value;
        km["interp"] = static_cast<int>(k.interp);
        keys.push_back(km);
      }
      // Faithful polyline of the Hermite curve for the QML view.
      QVariantList samples;
      for (int i = 0; i <= kSamples; ++i) {
        const double t = end * i / kSamples;
        QVariantMap sm;
        sm["time"] = t;
        sm["value"] = ch.evaluate(t);
        samples.push_back(sm);
      }
      QVariantMap cm;
      cm["index"] = channelIndex++;
      cm["keys"] = keys;
      cm["samples"] = samples;
      channels.push_back(cm);
    }
    QVariantMap tm;
    tm["path"] = QString::fromStdString(track.path());
    tm["typeName"] = QString::fromStdString(track.typeName());
    tm["channels"] = channels;
    out.push_back(tm);
  }
  return out;
}

// Preserve a key's interpolation when moving it.
PhKeyInterp interpAt(const PhAnimationClip &clip, const std::string &path,
                     int channel, double time) {
  if (const auto *tr =
          const_cast<PhAnimationClip &>(clip).findTrack(path)) {
    if (channel >= 0 && channel < static_cast<int>(tr->channels().size())) {
      for (const auto &k : tr->channels()[static_cast<size_t>(channel)].keys())
        if (std::abs(k.time - time) < 1e-9)
          return k.interp;
    }
  }
  return PhKeyInterp::Auto;
}

void scrubOwner(PhObject *owner, double time) {
  if (auto *c3 = dynamic_cast<PhAnimationComponent3d *>(owner)) {
    c3->setTime(time);
    c3->evaluateNow();
  } else if (auto *c2 = dynamic_cast<PhAnimationComponent2d *>(owner)) {
    c2->setTime(time);
    c2->evaluateNow();
  }
}

} // namespace

PhTimelineModel::PhTimelineModel(QObject *parent) : QObject(parent) {}
PhTimelineModel::~PhTimelineModel() = default;

std::shared_ptr<PhSceneRuntime> PhTimelineModel::runtime() const {
  if (_sceneId.empty())
    return nullptr;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(_sceneId) : nullptr;
}

void PhTimelineModel::setSelection(
    const PhSelectionModel::Selection &selection) {
  _sceneId = selection.sceneId;
  _objectId = selection.activeId();
  refresh();
}

void PhTimelineModel::publishSnapshot(QVariantList tracks, QString name,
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

void PhTimelineModel::runAndSnapshot(
    std::function<void(PhScene &, PhObject *)> edit) {
  auto rt = runtime();
  if (!rt) {
    publishSnapshot({}, {}, 0.0, _playhead, false, false);
    return;
  }
  QPointer<PhTimelineModel> guard(this);
  const std::string objectId = _objectId;
  const double playhead = _playhead;
  rt->postTask([guard, objectId, playhead,
                edit = std::move(edit)](PhScene &scene) {
    PhObject *owner = findClipOwner(scene, objectId);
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
      if (auto clip = readClip(owner)) {
        tracks = buildTracks(*clip);
        duration = clip->effectiveDuration();
      }
      if (auto *c3 = dynamic_cast<PhAnimationComponent3d *>(owner))
        playing = c3->playing();
      else if (auto *c2 = dynamic_cast<PhAnimationComponent2d *>(owner))
        playing = c2->playing();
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

void PhTimelineModel::refresh() { runAndSnapshot({}); }

void PhTimelineModel::beginKeyEdit() {
  if (_editSessionActive)
    return;
  auto rt = runtime();
  if (!rt)
    return;
  _editSessionId = reinterpret_cast<quintptr>(this);
  _editSessionActive = true;
  rt->beginPropertyEdit(_editSessionId);
  if (!rt->isThreaded())
    rt->flush();
}

void PhTimelineModel::endKeyEdit() {
  if (!_editSessionActive)
    return;
  _editSessionActive = false;
  const uint64_t sessionId = _editSessionId;
  _editSessionId = 0;
  if (auto rt = runtime()) {
    rt->endPropertyEdit(sessionId, _cs);
    if (!rt->isThreaded())
      rt->flush();
  }
  refresh();
}

// Route a copy-edit of the owner's whole "clip" property through the command
// system: the builder computes the new clip on the runtime thread, and the
// runtime turns the old->new "clip" change into an undoable command. During a
// key drag (begin/endKeyEdit) all edits coalesce into one command.
void PhTimelineModel::postClipEdit(
    std::function<void(PhAnimationClip &)> clipEdit) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  const std::string objectId = _objectId;
  const uint64_t sessionId = _editSessionActive ? _editSessionId : 0;

  rt->postPropertyEdit(
      sessionId,
      [objectId, clipEdit = std::move(clipEdit)](
          PhScene &scene) -> std::optional<PhScenePropertyEdit> {
        PhObject *owner = findClipOwner(scene, objectId);
        if (!owner)
          return std::nullopt;
        auto clip = readClip(owner);
        if (!clip)
          return std::nullopt;
        PhAnimationClip edited = *clip;
        clipEdit(edited);
        return PhScenePropertyEdit{
            PhRef<PhObject>(owner), "clip",
            PhVariant(std::make_shared<PhAnimationClip>(edited))};
      },
      _cs);

  // Re-evaluate at the playhead so the scene reflects the edit, then refresh
  // the snapshot (both queued after the edit task above).
  const double playhead = _playhead;
  rt->postTask([objectId, playhead](PhScene &scene) {
    if (auto *owner = findClipOwner(scene, objectId))
      scrubOwner(owner, playhead);
  });
  refresh();
}

void PhTimelineModel::setPlayhead(double time) {
  _playhead = time;
  emit playheadChanged();
  runAndSnapshot([time](PhScene &, PhObject *owner) { scrubOwner(owner, time); });
}

void PhTimelineModel::play() {
  runAndSnapshot([](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhAnimationComponent3d *>(owner))
      c3->play();
    else if (auto *c2 = dynamic_cast<PhAnimationComponent2d *>(owner))
      c2->play();
  });
}

void PhTimelineModel::stop() {
  _playhead = 0.0;
  runAndSnapshot([](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhAnimationComponent3d *>(owner))
      c3->stop();
    else if (auto *c2 = dynamic_cast<PhAnimationComponent2d *>(owner))
      c2->stop();
    scrubOwner(owner, 0.0);
  });
}

void PhTimelineModel::moveKey(const QString &path, int channel, double oldTime,
                              double newTime, double value) {
  const std::string p = path.toStdString();
  postClipEdit([p, channel, oldTime, newTime, value](PhAnimationClip &clip) {
    const PhKeyInterp interp = interpAt(clip, p, channel, oldTime);
    std::string typeName = "double";
    if (const auto *tr = clip.findTrack(p))
      typeName = tr->typeName();
    clip.removeKeyframe(p, static_cast<size_t>(channel), oldTime);
    clip.setKeyframe(p, typeName, static_cast<size_t>(channel),
                     PhKeyframe(newTime, value, interp));
  });
}

void PhTimelineModel::deleteKey(const QString &path, int channel, double time) {
  const std::string p = path.toStdString();
  postClipEdit([p, channel, time](PhAnimationClip &clip) {
    clip.removeKeyframe(p, static_cast<size_t>(channel), time);
  });
}
