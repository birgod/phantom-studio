#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <cstdint>
#include <thread>

// QML-facing view of PhScriptPackageServer: the libraries the project's
// scripts use, one language at a time. Nothing is decided here; the server
// and the language's backend do the work, and this only reads and asks.
//
// Requires approval on the server: a project opened here downloads nothing
// until someone approves it once, which this remembers per project
// (PhEditorUiState::packageApprovedProjects).
class PhPackagesModel : public QObject {
  Q_OBJECT

  // The languages that take packages: their plugins are loaded.
  Q_PROPERTY(QStringList languages READ languages NOTIFY changed)
  // The same, as people call them ("C#").
  Q_PROPERTY(QStringList languageLabels READ languageLabels NOTIFY changed)
  Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY changed)
  // What the project lists: [{name, version, features, source, locked}],
  // `locked` the version the lock settled on ("" before it is locked).
  Q_PROPERTY(QVariantList packages READ packages NOTIFY changed)
  // What the lock pulled in besides: [{name, version}].
  Q_PROPERTY(QVariantList dependencies READ dependencies NOTIFY changed)
  // PhScriptPackageState by name, and what the server said with it.
  Q_PROPERTY(QString state READ state NOTIFY changed)
  Q_PROPERTY(QString message READ message NOTIFY changed)
  // "Ok", "Info", "Warning" or "Error".
  Q_PROPERTY(QString severity READ severity NOTIFY changed)
  // The end of what the tool said, when it failed.
  Q_PROPERTY(QString output READ output NOTIFY changed)
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY changed)

  // The versions of one package the index offers, looked up on a worker.
  Q_PROPERTY(QString lookupName READ lookupName NOTIFY lookupChanged)
  Q_PROPERTY(QStringList versions READ versions NOTIFY lookupChanged)
  // "", "loading", "ready" or "failed".
  Q_PROPERTY(QString lookupState READ lookupState NOTIFY lookupChanged)

public:
  explicit PhPackagesModel(QObject *parent = nullptr);
  ~PhPackagesModel() override;

  QStringList languages() const;
  QStringList languageLabels() const;
  QString language() const { return _language; }
  void setLanguage(const QString &language);
  QVariantList packages() const;
  QVariantList dependencies() const;
  QString state() const;
  QString message() const;
  QString severity() const;
  QString output() const;
  bool projectOpen() const;
  QString lookupName() const { return _lookupName; }
  QStringList versions() const { return _versions; }
  QString lookupState() const { return _lookupState; }

  // A person adding, updating or approving is a person saying the project's
  // packages may be installed.
  Q_INVOKABLE bool add(const QString &name, const QString &version);
  Q_INVOKABLE bool remove(const QString &name);
  Q_INVOKABLE void update();
  Q_INVOKABLE void approve();
  Q_INVOKABLE void lookUp(const QString &name);

signals:
  void changed();
  void lookupChanged();

private:
  void refresh();
  // Approves on its own when this project was approved before.
  void approveIfRemembered();
  void remember();

  QString _language;
  QString _lookupName;
  QStringList _versions;
  QString _lookupState;
  uint64_t _packagesConnection = 0;
  uint64_t _settingsConnection = 0;
  // Declared last: joined first, while what it posts back to still exists.
  std::jthread _lookupWorker;
};
