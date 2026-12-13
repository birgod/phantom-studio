#pragma once

#include "plugin/PhPluginServer.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <thread>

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

  // What this build's release offers for this platform:
  // [{id, name, version, description, category, size, installedVersion}]
  Q_PROPERTY(QVariantList available READ available NOTIFY availableChanged)
  // "", "loading", "ready" or "failed".
  Q_PROPERTY(QString catalogState READ catalogState NOTIFY availableChanged)
  // Why the list could not be read, or what to know before installing.
  Q_PROPERTY(QString catalogMessage READ catalogMessage NOTIFY availableChanged)
  // False when the release was built from another commit: its plugins may not
  // load into this build, so they are listed but not offered.
  Q_PROPERTY(
      bool catalogSameBuild READ catalogSameBuild NOTIFY availableChanged)
  // The offer being downloaded, and how far along (0..1, -1 unknown).
  Q_PROPERTY(QString installing READ installing NOTIFY installChanged)
  Q_PROPERTY(double installProgress READ installProgress NOTIFY installChanged)
  // The outcome of the last install, said in a sentence.
  Q_PROPERTY(QString installMessage READ installMessage NOTIFY installChanged)
  Q_PROPERTY(bool installFailed READ installFailed NOTIFY installChanged)

public:
  explicit PhPluginModel(QObject *parent = nullptr);
  ~PhPluginModel() override;

  QVariantList plugins() const;
  bool restartRequired() const { return _restartRequired; }
  bool projectOpen() const;
  QVariantList available() const;
  QString catalogState() const { return _catalogState; }
  QString catalogMessage() const { return _catalogMessage; }
  bool catalogSameBuild() const { return _catalog.sameBuild; }
  QString installing() const { return _installing; }
  double installProgress() const { return _installProgress; }
  QString installMessage() const { return _installMessage; }
  bool installFailed() const { return _installFailed; }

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

  // Reads the release's list on a worker thread.
  Q_INVOKABLE void fetchAvailable();
  // A .phplugin from disk (a path or a file:// URL).
  Q_INVOKABLE void installFile(const QString &path);
  // Downloads one of `available` on a worker thread, then installs it.
  Q_INVOKABLE void installAvailable(const QString &id);
  Q_INVOKABLE void cancelInstall();

signals:
  void pluginsChanged();
  void availableChanged();
  void installChanged();

private:
  void finishInstall(const PhPluginInstall &result);

  bool _restartRequired = false;

  PhPluginCatalog _catalog;
  QString _catalogState;
  QString _catalogMessage;
  QString _installing;
  double _installProgress = -1.0;
  QString _installMessage;
  bool _installFailed = false;
  // Declared last: destroyed first, so a worker stops and is joined while the
  // members it posts back to still exist.
  std::jthread _catalogWorker;
  std::jthread _downloadWorker;
};
