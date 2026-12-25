#pragma once

#include "common/PhEditorApi.hpp"
#include <plugin/PhProjectExport.hpp>

#include <QObject>
#include <QString>
#include <QVariant>

// What ExportDialog.qml shows: what the open project is exported as
// (PhExportSettings, kept with the project) and where to. Exposed as
// `exporter`; the work is PhProjectExport's.
class PH_EDITOR_API PhExportModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool application READ application NOTIFY changed)
  // The name it gets, the project's while none was given.
  Q_PROPERTY(QString name READ name NOTIFY changed)
  Q_PROPERTY(QString company READ company NOTIFY changed)
  Q_PROPERTY(QString version READ version NOTIFY changed)
  Q_PROPERTY(QString icon READ icon NOTIFY changed)
  Q_PROPERTY(bool carriesOutputs READ carriesOutputs NOTIFY changed)
  Q_PROPERTY(bool packs READ packs NOTIFY changed)
  // PhExportEncryption, by its number.
  Q_PROPERTY(int encryption READ encryption NOTIFY changed)
  Q_PROPERTY(bool compressTextures READ compressTextures NOTIFY changed)
  Q_PROPERTY(bool siteSetup READ siteSetup NOTIFY changed)
  Q_PROPERTY(bool remoteManagement READ remoteManagement NOTIFY changed)
  // These are only for Windows, as the editor is here.
  Q_PROPERTY(bool isWindows READ isWindows CONSTANT)
  Q_PROPERTY(bool installer READ installer NOTIFY changed)
  Q_PROPERTY(bool isSigned READ isSigned NOTIFY changed)
  Q_PROPERTY(QString folder READ folder NOTIFY changed)
  // Why it cannot be exported like this; empty when it can.
  Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
  explicit PhExportModel(QObject *parent = nullptr);

  // Reads the open project's settings; `startFolder` is where its export is
  // put beside others, unless one was chosen for this project already.
  void prepare(const QString &startFolder);

  bool application() const;
  QString name() const;
  QString company() const;
  QString version() const;
  QString icon() const;
  bool carriesOutputs() const;
  bool packs() const;
  int encryption() const;
  bool compressTextures() const;
  bool siteSetup() const;
  bool remoteManagement() const;
  bool isWindows() const;
  bool installer() const;
  bool isSigned() const;
  QString folder() const;
  QString problem() const { return _problem; }

  Q_INVOKABLE void setApplication(bool application);
  Q_INVOKABLE void setName(const QString &name);
  Q_INVOKABLE void setCompany(const QString &company);
  Q_INVOKABLE void setVersion(const QString &version);
  Q_INVOKABLE void setIcon(const QString &file);
  Q_INVOKABLE void setCarriesOutputs(bool carries);
  Q_INVOKABLE void setPacks(bool packs);
  Q_INVOKABLE void setEncryption(int encryption);
  Q_INVOKABLE void setCompressTextures(bool compress);
  Q_INVOKABLE void setSiteSetup(bool allowed);
  Q_INVOKABLE void setRemoteManagement(bool allowed);
  Q_INVOKABLE void setInstaller(bool makes);
  Q_INVOKABLE void setSigned(bool isSigned);
  // The export's own folder. One that holds something else gets a folder in
  // it, named after the export.
  Q_INVOKABLE void setFolder(const QString &folder);

  // The export button; whoever has the window does it.
  Q_INVOKABLE void requestStart() { emit startRequested(); }
  Q_INVOKABLE void close() { emit closeRequested(); }

  // The settings, written with the project.
  void keep();

signals:
  void changed();
  void startRequested();
  void closeRequested();

private:
  PhExportSettings *settings() const;
  // After a change: what stands in the way is found out.
  void settle();

  QString _project;
  // Where exports go, and the folder chosen for this one; empty while its
  // name decides.
  QString _parent;
  QString _chosen;
  QString _problem;
};
