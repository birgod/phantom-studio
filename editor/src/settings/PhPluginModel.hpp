#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// QML-facing view of the plugin system.
//
// Reads PhPluginServer's readonly PhPluginInfo list, the way the panels read
// PhSceneObjectDirectory rather than the scene. Nothing here decides anything:
// enablement is written back into the settings sections, and what that means is
// PhPluginServer's business.
class PhPluginModel : public QObject {
  Q_OBJECT

  // [{id, name, version, author, description, category, state, statusMessage,
  //   depends, licenses, enabled, locallyOverridden, icon, bundleDir}]
  Q_PROPERTY(QVariantList plugins READ plugins NOTIFY pluginsChanged)
  // True once a toggle asks for something this session cannot do live.
  Q_PROPERTY(bool restartRequired READ restartRequired NOTIFY pluginsChanged)
  // False before a project is open: the project-wide list is not editable then.
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY pluginsChanged)

public:
  explicit PhPluginModel(QObject *parent = nullptr);
  ~PhPluginModel() override;

  QVariantList plugins() const;
  bool restartRequired() const { return _restartRequired; }
  bool projectOpen() const;

  // Project-wide enablement, shared with everyone working on the project.
  // Enabling loads the plugin on the spot; disabling only records the wish,
  // because a mapped plugin cannot be withdrawn from a running session.
  Q_INVOKABLE void setEnabled(const QString &id, bool enabled);

  // This machine's override. -1 forced off, 1 forced on, 0 follow the project.
  Q_INVOKABLE void setLocalOverride(const QString &id, int override);
  Q_INVOKABLE int localOverride(const QString &id) const;

  // Lets a plugin held back after a crash be tried once more, next start.
  Q_INVOKABLE bool isQuarantined(const QString &id) const;
  Q_INVOKABLE void clearQuarantine(const QString &id);

  Q_INVOKABLE void refresh();

signals:
  void pluginsChanged();

private:
  bool _restartRequired = false;
};
