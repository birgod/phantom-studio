#pragma once

#include "PhEditorSession.hpp"
#include <QObject>
#include <QVariantList>
#include <cstdint>
#include <utility>
#include <vector>

class QTimer;

// Editor bridge for canvas video outputs. Lists active outputs for the Output
// panel and drives an "Add Output" native menu (pick a canvas, then a display /
// fullscreen). The live sinks live in the engine's PhOutputServer.
class PhOutputModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY outputsChanged)

public:
  explicit PhOutputModel(QObject *parent = nullptr);

  QVariantList outputs() const { return _outputs; }

  // Native menu: open 2D-scene canvas -> display (windowed) / Fullscreen.
  Q_INVOKABLE void showAddMenu();
  Q_INVOKABLE void removeOutput(quint64 id);
  // Live-update an output's normalized source crop (0..1) and persist it.
  Q_INVOKABLE void setCrop(quint64 id, double x, double y, double w, double h);
  // Live-update an output's normalized window placement (0..1) and persist it.
  Q_INVOKABLE void setDstRect(quint64 id, double x, double y, double w,
                              double h);
  // Live-update an output's soft-edge blend (per-edge width + gamma) and persist
  // it. Widths are normalized 0..1 (0 = off).
  Q_INVOKABLE void setBlend(quint64 id, double l, double r, double t, double b,
                            double gl, double gr, double gt, double gb);
  Q_INVOKABLE void clearAll();
  Q_INVOKABLE void refresh();
  // Freeze the row model during a live edit gesture (slider drag / typing) so
  // the polling refresh never rebuilds the delegate mid-edit. endEdit() resyncs.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();

  // Persistence (project save): the current outputs as serializable state, and
  // recreating outputs from saved state once their scenes have reopened.
  std::vector<PhCanvasOutputState> states() const;
  void restoreOutputs(const std::vector<PhCanvasOutputState> &states);

signals:
  void outputsChanged();

private:
  void addOutputFromMenu(const QString &sceneId, const QString &canvasId,
                         const QString &sinkType, quint32 displayId,
                         bool fullscreen);
  // Create a live output from a descriptor (resolving the scene by asset path).
  uint64_t createOutput(const PhCanvasOutputState &state);

  QTimer *_refreshTimer = nullptr;
  bool _editing = false; // a live edit gesture is in progress
  QVariantList _outputs;
  QString _signature; // structural fingerprint; rebuild rows only when it changes
  // Live outputs and their serializable descriptors, by engine output id.
  std::vector<std::pair<uint64_t, PhCanvasOutputState>> _active;
};
