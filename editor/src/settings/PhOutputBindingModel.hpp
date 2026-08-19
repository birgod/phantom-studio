#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// QML-facing view of every output device the project defines, and what each one
// resolves to on this machine right now.
//
// A page rather than a property grid, for the same reason the plugin list is
// one: what a person needs while rigging is **all the outputs at once** -- the
// device that is about to come up on the primary display because nobody has
// told it otherwise is the row worth finding, and it is a row a grid over the
// saved bindings has nothing to draw for.
//
// ⚠️ **It does not edit how a device presents.** Which screen, fullscreen, how
// large -- those belong to the show and live on the device asset, where the
// property panel already renders them from reflection for any device kind,
// including a plugin's. Reproducing them here would mean naming Window-specific
// properties in the editor, which is the coupling the resource design removed.
// What is edited here is the one thing that is still true of this computer
// alone: which piece of hardware fills each role.
//
// Devices come from the asset server (every asset whose type derives from
// PhOutputResource), so a plugin's device kind appears the day it is loaded.
class PhOutputBindingModel : public QObject {
  Q_OBJECT

  // [{id, path, name, typeName, occupiesDisplay, displayLabel, patched,
  //   deviceId}]
  Q_PROPERTY(QVariantList devices READ devices NOTIFY changed)
  // The master switch, mirrored so the page can offer it beside the rows it
  // silences.
  Q_PROPERTY(bool outputEnabled READ outputEnabled WRITE setOutputEnabled NOTIFY
                 changed)
  // False before a project is open: there are no device assets to patch.
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY changed)

public:
  explicit PhOutputBindingModel(QObject *parent = nullptr);
  ~PhOutputBindingModel() override;

  QVariantList devices() const;
  bool outputEnabled() const;
  void setOutputEnabled(bool enabled);
  bool projectOpen() const;

  // Which card or endpoint, for devices that address one. Free text because
  // what names a piece of hardware is the driver's business, not ours.
  Q_INVOKABLE void setDeviceId(const QString &deviceId, const QString &value);
  // Forget this machine's answer for a device: back to whatever it finds first.
  Q_INVOKABLE void clearBinding(const QString &deviceId);

  Q_INVOKABLE void refresh();

signals:
  void changed();

private:
  // Every edit ends the same way: apply, re-sync the live outputs, persist the
  // User scope (and only that one), tell QML.
  void commit();
};
