#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// Shared editor workflow state exposed to all QML panels as `editorState`.
// Drives the welcome page and the enabled/dimmed state of project-dependent
// panels. The main window owns it and routes the request signals to its own
// project actions.
class PhEditorState : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY projectOpenChanged)
  Q_PROPERTY(QString projectName READ projectName NOTIFY projectOpenChanged)
  Q_PROPERTY(QVariantList recentProjects READ recentProjects NOTIFY
                 recentProjectsChanged)

public:
  using QObject::QObject;

  bool projectOpen() const { return _projectOpen; }
  QString projectName() const { return _projectName; }
  QVariantList recentProjects() const { return _recentProjects; }

  void setProject(bool open, const QString &name);
  void setRecentProjects(const QVariantList &recent);

  Q_INVOKABLE void requestNewProject() { emit newProjectRequested(); }
  Q_INVOKABLE void requestOpenProject() { emit openProjectRequested(); }
  Q_INVOKABLE void requestOpenRecent(const QString &path) {
    emit openRecentRequested(path);
  }

signals:
  void projectOpenChanged();
  void recentProjectsChanged();
  void newProjectRequested();
  void openProjectRequested();
  void openRecentRequested(const QString &path);

private:
  bool _projectOpen = false;
  QString _projectName;
  QVariantList _recentProjects;
};
