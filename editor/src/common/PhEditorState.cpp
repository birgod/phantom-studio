#include "common/PhEditorState.hpp"

void PhEditorState::setProject(bool open, const QString &name,
                               const QString &path) {
  if (_projectOpen == open && _projectName == name && _projectPath == path)
    return;
  _projectOpen = open;
  _projectName = name;
  _projectPath = path;
  emit projectOpenChanged();
}

void PhEditorState::setRecentProjects(const QVariantList &recent) {
  if (_recentProjects == recent)
    return;
  _recentProjects = recent;
  emit recentProjectsChanged();
}

void PhEditorState::setTemplates(const QVariantList &templates) {
  if (_templates == templates)
    return;
  _templates = templates;
  emit templatesChanged();
}

void PhEditorState::setNewProjectLocation(const QString &location) {
  if (_newProjectLocation == location)
    return;
  _newProjectLocation = location;
  emit newProjectLocationChanged();
}

void PhEditorState::setCreateError(const QString &error) {
  if (_createError == error)
    return;
  _createError = error;
  emit createErrorChanged();
}

void PhEditorState::setWorkbenches(const QVariantList &workbenches) {
  if (_workbenches == workbenches)
    return;
  _workbenches = workbenches;
  emit workbenchesChanged();
}

void PhEditorState::setCurrentWorkbench(const QString &id) {
  if (_currentWorkbench == id)
    return;
  _currentWorkbench = id;
  emit currentWorkbenchChanged();
}

void PhEditorState::setScenes(const QVariantList &scenes) {
  if (_scenes == scenes)
    return;
  _scenes = scenes;
  emit scenesChanged();
}

void PhEditorState::setSceneTypes(const QVariantList &types) {
  if (_sceneTypes == types)
    return;
  _sceneTypes = types;
  emit sceneTypesChanged();
}

void PhEditorState::setSceneStates(const QVariantMap &states) {
  if (_sceneStates == states)
    return;
  _sceneStates = states;
  emit sceneStatesChanged();
}
