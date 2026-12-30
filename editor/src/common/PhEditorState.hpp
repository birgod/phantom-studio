#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Shared editor workflow state exposed to all QML as `editorState`: the
// project, the workbenches and Home. QML asks through the request methods and
// the main window acts, off the stack of the click -- a project switch tears
// down the QQuickWidget the click is still being delivered to.
class PH_EDITOR_API PhEditorState : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY projectOpenChanged)
  Q_PROPERTY(QString projectName READ projectName NOTIFY projectOpenChanged)
  Q_PROPERTY(QString projectPath READ projectPath NOTIFY projectOpenChanged)
  // {name, path, exists}, latest first.
  Q_PROPERTY(QVariantList recentProjects READ recentProjects NOTIFY
                 recentProjectsChanged)
  // {id, name, description, plugin}; the empty project first.
  Q_PROPERTY(QVariantList templates READ templates NOTIFY templatesChanged)
  // Where Home suggests a new project goes.
  Q_PROPERTY(QString newProjectLocation READ newProjectLocation NOTIFY
                 newProjectLocationChanged)
  // Why the last creation failed; empty once one succeeds.
  Q_PROPERTY(QString createError READ createError NOTIFY createErrorChanged)
  // {id, title, icon, enabled, docked}, top to bottom.
  Q_PROPERTY(
      QVariantList workbenches READ workbenches NOTIFY workbenchesChanged)
  Q_PROPERTY(QString currentWorkbench READ currentWorkbench NOTIFY
                 currentWorkbenchChanged)
  // The open project's scenes: {name, path, icon, color}, by name.
  Q_PROPERTY(QVariantList scenes READ scenes NOTIFY scenesChanged)
  // The kinds of scene a new one can be: {type, name, description, icon,
  // color}.
  Q_PROPERTY(QVariantList sceneTypes READ sceneTypes NOTIFY sceneTypesChanged)
  // Each open scene's playback by its id: "Running", "Paused" or "Stopped",
  // whoever changed it (a script, a remote tool, these buttons).
  Q_PROPERTY(QVariantMap sceneStates READ sceneStates NOTIFY sceneStatesChanged)

public:
  using QObject::QObject;

  bool projectOpen() const { return _projectOpen; }
  QString projectName() const { return _projectName; }
  QString projectPath() const { return _projectPath; }
  QVariantList recentProjects() const { return _recentProjects; }
  QVariantList templates() const { return _templates; }
  QString newProjectLocation() const { return _newProjectLocation; }
  QString createError() const { return _createError; }
  QVariantList workbenches() const { return _workbenches; }
  QString currentWorkbench() const { return _currentWorkbench; }
  QVariantList scenes() const { return _scenes; }
  QVariantList sceneTypes() const { return _sceneTypes; }
  QVariantMap sceneStates() const { return _sceneStates; }

  void setProject(bool open, const QString &name, const QString &path);
  void setRecentProjects(const QVariantList &recent);
  void setTemplates(const QVariantList &templates);
  void setNewProjectLocation(const QString &location);
  void setCreateError(const QString &error);
  void setWorkbenches(const QVariantList &workbenches);
  void setCurrentWorkbench(const QString &id);
  void setScenes(const QVariantList &scenes);
  void setSceneTypes(const QVariantList &types);
  void setSceneStates(const QVariantMap &states);

  Q_INVOKABLE void requestNewProject() { emit newProjectRequested(); }
  Q_INVOKABLE void requestOpenProject() { emit openProjectRequested(); }
  Q_INVOKABLE void requestOpenRecent(const QString &path) {
    emit openRecentRequested(path);
  }
  Q_INVOKABLE void requestForgetRecent(const QString &path) {
    emit forgetRecentRequested(path);
  }
  Q_INVOKABLE void requestCloseProject() { emit closeProjectRequested(); }
  // The project goes in `location`/`name`.
  Q_INVOKABLE void requestCreateProject(const QString &location,
                                        const QString &name,
                                        const QString &templateId) {
    emit createProjectRequested(location, name, templateId);
  }
  Q_INVOKABLE void requestWorkbench(const QString &id) {
    emit workbenchRequested(id);
  }
  // The one of docked panels last worked in.
  Q_INVOKABLE void requestDockWorkbench() { emit dockWorkbenchRequested(); }
  // A new one of docked panels, arranged as they are now.
  Q_INVOKABLE void requestNewWorkbench() { emit newWorkbenchRequested(); }
  // What can be done with one of docked panels, as a menu at the cursor.
  Q_INVOKABLE void requestWorkbenchMenu(const QString &id) {
    emit workbenchMenuRequested(id);
  }
  // At a section, by its reflected name, or wherever they open by themselves.
  Q_INVOKABLE void requestSettings(const QString &section = {}) {
    emit settingsRequested(section);
  }
  // A new scene of `typeName` in the project's assets, opened.
  Q_INVOKABLE void requestNewScene(const QString &typeName) {
    emit newSceneRequested(typeName);
  }
  Q_INVOKABLE void requestOpenScene(const QString &path) {
    emit openSceneRequested(path);
  }
  // `action`: "play" (or resume, when paused), "pause", "stop" or "step".
  Q_INVOKABLE void requestScenePlayback(const QString &sceneId,
                                        const QString &action) {
    emit scenePlaybackRequested(sceneId, action);
  }

signals:
  void projectOpenChanged();
  void recentProjectsChanged();
  void templatesChanged();
  void newProjectLocationChanged();
  void createErrorChanged();
  void workbenchesChanged();
  void currentWorkbenchChanged();
  void scenesChanged();
  void sceneTypesChanged();
  void sceneStatesChanged();
  // Home is asked to take someone through making a project (File > New).
  void newProjectFormShown();

  void newProjectRequested();
  void openProjectRequested();
  void openRecentRequested(const QString &path);
  void forgetRecentRequested(const QString &path);
  void closeProjectRequested();
  void createProjectRequested(const QString &location, const QString &name,
                              const QString &templateId);
  void workbenchRequested(const QString &id);
  void dockWorkbenchRequested();
  void newWorkbenchRequested();
  void workbenchMenuRequested(const QString &id);
  void settingsRequested(const QString &section);
  void newSceneRequested(const QString &typeName);
  void openSceneRequested(const QString &path);
  void scenePlaybackRequested(const QString &sceneId, const QString &action);

private:
  bool _projectOpen = false;
  QString _projectName;
  QString _projectPath;
  QVariantList _recentProjects;
  QVariantList _templates;
  QString _newProjectLocation;
  QString _createError;
  QVariantList _workbenches;
  QString _currentWorkbench;
  QVariantList _scenes;
  QVariantList _sceneTypes;
  QVariantMap _sceneStates;
};
