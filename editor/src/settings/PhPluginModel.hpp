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
// enablement is written back into the settings sections, and the server says
// (changed()) when it has followed them.
class PhPluginModel : public QObject {
  Q_OBJECT

  // [{id, name, version, author, description, category, state, statusMessage,
  //   depends, licenses, enabled, neededBy, resident, reopenRequired,
  //   restartRequired, keptOffHere, quarantined, icon, bundleDir}]
  Q_PROPERTY(QVariantList plugins READ plugins NOTIFY pluginsChanged)
  // Whether opening the project again unloads any of them.
  Q_PROPERTY(bool reopenRequired READ reopenRequired NOTIFY pluginsChanged)
  // Whether the next start changes something about any of them.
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
  bool reopenRequired() const;
  bool restartRequired() const;
  bool projectOpen() const;
  QVariantList available() const;
  QString catalogState() const { return _catalogState; }
  QString catalogMessage() const { return _catalogMessage; }
  bool catalogSameBuild() const { return _catalog.sameBuild; }
  QString installing() const { return _installing; }
  double installProgress() const { return _installProgress; }
  QString installMessage() const { return _installMessage; }
  bool installFailed() const { return _installFailed; }

  // Whether the project uses it (PhPluginSettings.enabled), shared with
  // everyone working on the project.
  Q_INVOKABLE void setEnabled(const QString &id, bool enabled);
  // The versions the project needs (PhPluginSettings.versions); empty for any.
  Q_INVOKABLE void setProjectVersion(const QString &id, const QString &range);

  // Kept off on this machine whatever the project uses: hardware or a
  // toolchain this machine does not have.
  Q_INVOKABLE void setKeptOffHere(const QString &id, bool off);
  Q_INVOKABLE bool isKeptOffHere(const QString &id) const;

  // Lets a plugin held back after a crash be tried once more.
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

  uint64_t _pluginsCallback = 0;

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
