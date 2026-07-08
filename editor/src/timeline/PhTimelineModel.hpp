#pragma once

#include "PhSelectionModel.hpp"
#include <QObject>
#include <QString>
#include <QVariantList>
#include <functional>
#include <memory>
#include <string>

class PhObject;
class PhAnimationClip;

class PhScene;
class PhSceneRuntime;
class PhCommandServer;

// Editor bridge for the timeline / curve editor. Given the current selection it
// finds the animation clip owner (an animation component on the selected node,
// or a directly selected object exposing a reflected "clip" property) and
// publishes a read-only snapshot of its tracks/channels/keys for the QML curve
// editor. Every mutation (scrub, transport, key edit) is marshalled onto the
// owning scene runtime thread; results flow back as a refreshed snapshot.
class PhTimelineModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
  Q_PROPERTY(QString targetName READ targetName NOTIFY changed)
  Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
  Q_PROPERTY(double duration READ duration NOTIFY changed)
  Q_PROPERTY(double playhead READ playhead WRITE setPlayhead NOTIFY playheadChanged)
  Q_PROPERTY(bool playing READ playing NOTIFY changed)

public:
  explicit PhTimelineModel(QObject *parent = nullptr);
  ~PhTimelineModel() override;

  void setCommandServer(PhCommandServer *cs) { _cs = cs; }
  void setSelection(const PhSelectionModel::Selection &selection);

  bool hasTarget() const { return _hasTarget; }
  QString targetName() const { return _targetName; }
  QVariantList tracks() const { return _tracks; }
  double duration() const { return _duration; }
  double playhead() const { return _playhead; }
  bool playing() const { return _playing; }

  void setPlayhead(double time);

  Q_INVOKABLE void play();
  Q_INVOKABLE void stop();
  Q_INVOKABLE void refresh();
  // Coalesce a continuous key drag into one undo step: call before the first
  // moveKey of a gesture and after the last.
  Q_INVOKABLE void beginKeyEdit();
  Q_INVOKABLE void endKeyEdit();
  // Move a key on one channel to a new (time, value). oldTime identifies it.
  Q_INVOKABLE void moveKey(const QString &path, int channel, double oldTime,
                           double newTime, double value);
  Q_INVOKABLE void deleteKey(const QString &path, int channel, double time);

signals:
  void changed();
  void playheadChanged();

private:
  std::shared_ptr<PhSceneRuntime> runtime() const;
  // Post one runtime task: resolve the clip owner, optionally apply an edit,
  // then rebuild and publish the snapshot back on the GUI thread.
  void runAndSnapshot(std::function<void(PhScene &, PhObject *)> edit);
  // Undoable clip edit: routes a copy-edit of the owner's "clip" property
  // through the command system (via the runtime), then scrubs + refreshes.
  void postClipEdit(std::function<void(PhAnimationClip &)> clipEdit);
  void publishSnapshot(QVariantList tracks, QString name, double duration,
                       double playhead, bool playing, bool hasTarget);

  PhCommandServer *_cs = nullptr;
  std::string _sceneId;
  std::string _objectId;

  bool _hasTarget = false;
  QString _targetName;
  QVariantList _tracks;
  double _duration = 0.0;
  double _playhead = 0.0;
  bool _playing = false;

  // Active key-drag gesture (coalesced into one undo command).
  bool _editSessionActive = false;
  quint64 _editSessionId = 0;
};
