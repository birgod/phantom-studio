#include "common/PhEditorState.hpp"

void PhEditorState::setProject(bool open, const QString &name) {
  if (_projectOpen == open && _projectName == name)
    return;
  _projectOpen = open;
  _projectName = name;
  emit projectOpenChanged();
}

void PhEditorState::setRecentProjects(const QVariantList &recent) {
  if (_recentProjects == recent)
    return;
  _recentProjects = recent;
  emit recentProjectsChanged();
}
