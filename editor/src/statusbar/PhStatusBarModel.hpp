#pragma once

#include "common/PhEditorApi.hpp"
#include <gpu/PhGpuMeter.hpp>

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <deque>
#include <memory>
#include <string>

class PhLogPanelModel;

// What the bar along the window's foot says: the log's problems, what goes on
// in the background, how the scene worked in runs, what the outputs dropped,
// and the memory taken.
//
// Polled twice a second, as the Scene Flow panel is, and only while the bar is
// there. ⚠️ Numbers come rounded to what is shown of them, and `changed` only
// when one of those is another: whatever changes in the bar has the whole
// window put together and presented again.
class PH_EDITOR_API PhStatusBarModel : public QObject {
  Q_OBJECT
  // Which of them the settings ask for: {problems, work, scene, outputs,
  // memory}.
  Q_PROPERTY(QVariantMap shown READ shown NOTIFY changed)
  // {warnings, errors, message, isError}; no message when there is none.
  Q_PROPERTY(QVariantMap problems READ problems NOTIFY changed)
  // [{title, percent}], the first that began in front; -1 percent when it
  // cannot be told.
  Q_PROPERTY(QVariantList work READ work NOTIFY changed)
  // {name, playing, rate, step, slowness, level, tip}, empty without a scene.
  // The level is of its rate and step: 0 has room, 1 has little left, 2 does
  // not keep up. The slowness is there while it goes in slow motion.
  Q_PROPERTY(QVariantMap scene READ scene NOTIFY changed)
  // The others that play and do not keep up: [{name, rate}].
  Q_PROPERTY(QVariantList lateScenes READ lateScenes NOTIFY changed)
  // {count, dropped, tip}, dropped in the last minute; empty without outputs.
  Q_PROPERTY(QVariantMap outputs READ outputs NOTIFY changed)
  // {program, gpu, load}, as text; load is the GPU's, and an estimate.
  Q_PROPERTY(QVariantMap memory READ memory NOTIFY changed)

public:
  explicit PhStatusBarModel(PhLogPanelModel *log, QObject *parent = nullptr);

  QVariantMap shown() const { return _said.shown; }
  QVariantMap problems() const { return _said.problems; }
  QVariantList work() const { return _said.work; }
  QVariantMap scene() const { return _said.scene; }
  QVariantList lateScenes() const { return _said.lateScenes; }
  QVariantMap outputs() const { return _said.outputs; }
  QVariantMap memory() const { return _said.memory; }

  // The scene the editor is about; empty for none.
  void setSceneId(const std::string &sceneId);
  // Whether anyone sees it. Nothing is asked while no one does.
  void setActive(bool active);
  bool isActive() const { return _timer.isActive(); }

  Q_INVOKABLE void refresh();
  // The panel that says more: "log", "performance" or "sceneFlow".
  Q_INVOKABLE void openPanel(const QString &id) { emit panelRequested(id); }
  // Everything that goes on, in a menu at the pointer.
  Q_INVOKABLE void showWorkMenu();
  // Which of them to show.
  Q_INVOKABLE void showContextMenu();

  // What a minute of counting up came to: `total` is what a counter says at
  // `nowMs`. One that went down began anew.
  class LastMinute {
  public:
    qulonglong add(qint64 nowMs, qulonglong total);

  private:
    std::deque<std::pair<qint64, qulonglong>> _seen;
  };

signals:
  void changed();
  void panelRequested(const QString &id);

private:
  struct Said {
    QVariantMap shown;
    QVariantMap problems;
    QVariantList work;
    QVariantMap scene;
    QVariantList lateScenes;
    QVariantMap outputs;
    QVariantMap memory;
    bool operator==(const Said &) const = default;
  };

  void readScenes(Said &said) const;
  void readOutputs(Said &said);

  PhLogPanelModel *_log;
  QTimer _timer;
  QElapsedTimer _clock;
  std::string _sceneId;
  LastMinute _dropped;
  std::unique_ptr<PhGpuMeter::Watch> _gpuWatch;
  Said _said;
};
