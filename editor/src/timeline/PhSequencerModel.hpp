#pragma once

#include "PhSelectionModel.hpp"
#include <QObject>
#include <QString>
#include <QVariantList>
#include <functional>
#include <memory>
#include <string>

class PhObject;
class PhTimeline;
class PhScene;
class PhSceneRuntime;
class PhCommandServer;

// Editor bridge for the multi-track timeline / sequencer. Given the current
// selection it finds a PhTimelineComponent (2D/3D) on the selected node and
// publishes a read-only snapshot of its tracks/clips for the QML sequencer
// panel. This is the arrangement level (tracks of clips of several kinds) — a
// different view from PhTimelineModel, which is the per-clip keyframe curve
// editor. Every mutation (scrub, transport, clip edit) is marshalled onto the
// owning scene runtime thread; clip edits route through the command system for
// undo. Results flow back as a refreshed snapshot on the GUI thread.
class PhSequencerModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
  Q_PROPERTY(QString targetName READ targetName NOTIFY changed)
  Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
  Q_PROPERTY(double duration READ duration NOTIFY changed)
  Q_PROPERTY(double playhead READ playhead WRITE setPlayhead NOTIFY playheadChanged)
  Q_PROPERTY(bool playing READ playing NOTIFY changed)

public:
  explicit PhSequencerModel(QObject *parent = nullptr);
  ~PhSequencerModel() override;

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
  Q_INVOKABLE void pause();
  Q_INVOKABLE void stop();
  Q_INVOKABLE void refresh();

  // Authoring (undoable). Track/clip indices are into the published snapshot.
  Q_INVOKABLE void addTrack(int kind, const QString &name);
  Q_INVOKABLE void setTrackMuted(int track, bool muted);
  Q_INVOKABLE void addClip(int track, double start, double duration,
                           const QString &reference);
  Q_INVOKABLE void moveClip(int track, int clip, double newStart);
  Q_INVOKABLE void deleteClip(int track, int clip);

signals:
  void changed();
  void playheadChanged();

private:
  std::shared_ptr<PhSceneRuntime> runtime() const;
  void runAndSnapshot(std::function<void(PhScene &, PhObject *)> edit);
  // Undoable copy-edit of the owner's whole "timeline" property.
  void postTimelineEdit(std::function<void(PhTimeline &)> edit);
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
};
