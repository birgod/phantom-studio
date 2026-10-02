#pragma once

#include <QObject>
#include <QTimer>
#include <QVariantList>

// What the Scene Flow panel shows: the open scenes, which one draws with which
// one's pictures (inferred by the engine, PhSceneBoard), whether each waits for
// its sources, and what reaches each output (PhOutputStats).
//
// Read-only. The dependencies are not edited here because they are not
// authored anywhere: they follow from the references in the scenes. Whether a
// scene waits is the scene's own waitForSources property, edited with the rest
// of the scene in the inspector.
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
  //   repeated, skipped, intervalAvg, jitter, intervalMax, retried}]
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY changed)
  Q_PROPERTY(int columns READ columns NOTIFY changed)

public:
  explicit PhSceneFlowModel(QObject *parent = nullptr);

  QVariantList scenes() const { return _scenes; }
  QVariantList edges() const { return _edges; }
  QVariantList outputs() const { return _outputs; }
  int columns() const { return _columns; }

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
