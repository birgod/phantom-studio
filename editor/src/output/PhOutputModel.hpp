#pragma once

#include <QObject>
#include <QVariantList>
#include <QString>

class QTimer;

// Editor bridge for canvas outputs. The definitions live in the engine's
// PhOutputSettings (project) and PhOutputBindings (this machine); this only
// presents them and edits them.
//
// It deliberately keeps no copy of an output's values. The panel used to mirror
// every field so it could be saved with the session, which meant the same
// numbers existed in four places and an output whose scene was closed was lost
// on the next save.
class PhOutputModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY outputsChanged)
  // Outputs grouped by the target they share, for the mapping view. One entry
  // per target surface, each carrying the rects that land on it.
  Q_PROPERTY(QVariantList targets READ targets NOTIFY outputsChanged)

public:
  explicit PhOutputModel(QObject *parent = nullptr);

  QVariantList outputs() const { return _outputs; }
  QVariantList targets() const { return _targets; }

  // Native menu: open 2D-scene canvas -> display (windowed) / Fullscreen.
  Q_INVOKABLE void showAddMenu();
  // All edits key on the output's name, which is what the settings key on too.
  Q_INVOKABLE void removeOutput(const QString &name);
  Q_INVOKABLE void setCrop(const QString &name, double x, double y, double w,
                           double h);
  Q_INVOKABLE void setDstRect(const QString &name, double x, double y, double w,
                              double h);
  Q_INVOKABLE void setBlend(const QString &name, double l, double r, double t,
                            double b, double gl, double gr, double gt,
                            double gb);
  Q_INVOKABLE void setEnabled(const QString &name, bool enabled);
  Q_INVOKABLE void refresh();
  // Freeze the row model during a live edit gesture (slider drag / typing) so
  // the polling refresh never rebuilds the delegate mid-edit. endEdit() resyncs.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();

signals:
  void outputsChanged();

private:
  // Add a config (and its machine-local binding) for a canvas.
  void addOutputFromMenu(const QString &sceneAssetPath, const QString &canvasId,
                         const QString &canvasName, const QString &targetType,
                         quint32 displayId, bool fullscreen);
  // Push settings changes to the live outputs and persist the project scope.
  void commit();

  QTimer *_refreshTimer = nullptr;
  bool _editing = false; // a live edit gesture is in progress
  QVariantList _outputs;
  QVariantList _targets;
  QString _signature; // structural fingerprint; rebuild rows only when it changes
};
