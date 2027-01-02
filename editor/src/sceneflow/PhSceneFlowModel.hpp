#pragma once

#include <QObject>
#include <QTimer>
#include <QVariantList>

// What the Live Scenes panel shows: the open scenes, which one draws with which
// one's pictures (PhSceneBoard), whether each waits for its sources, and what
// reaches each output (PhOutputStats).
//
// Read-only, and of every scene that is open, whether a Scene Flow plays it or
// not. What one scene gives another is edited where it is said: in the scenes,
// or with the wires of a Scene Flow, which shows all this of itself
// (PhSceneFlowView).
//
// Polled rather than signalled: what it shows changes on the runtimes'
// threads, at their rates, and half a second is fresh enough for a person
// watching numbers settle.
class PhSceneFlowModel : public QObject {
  Q_OBJECT
  // [{id, name, type, fps, waitForSources, column, row}]
  Q_PROPERTY(QVariantList scenes READ scenes NOTIFY changed)
  // [{from, to, kind, via, wait, reason}]
  Q_PROPERTY(QVariantList edges READ edges NOTIFY changed)
  // [{label, origin, framesShown, latencyAvg, latencyMax, handoverAvg,
  //   repeated, skipped, dropped, intervalAvg, jitter, intervalMax, retried}]
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY changed)
  Q_PROPERTY(int columns READ columns NOTIFY changed)

public:
  explicit PhSceneFlowModel(QObject *parent = nullptr);

  QVariantList scenes() const { return _scenes; }
  QVariantList edges() const { return _edges; }
  QVariantList outputs() const { return _outputs; }
  int columns() const { return _columns; }
  // `outputs` as they are now.
  static QVariantList outputRows();

  // Start every output's statistics over, for a run measured on its own.
  Q_INVOKABLE void resetStats();
  Q_INVOKABLE void refresh();

signals:
  void changed();

private:
  QTimer _timer;
  QVariantList _scenes;
  QVariantList _edges;
  QVariantList _outputs;
  int _columns = 0;
};
