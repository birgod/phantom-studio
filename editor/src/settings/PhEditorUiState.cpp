#include "settings/PhEditorUiState.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QCoreApplication>
#include <QTimer>

PhEditorUiState *phUiState() {
  return PhSettingsServer::section<PhEditorUiState>();
}

namespace {

QTimer *persistTimer() {
  static QTimer *timer = nullptr;
  if (!timer) {
    timer = new QTimer(QCoreApplication::instance());
    timer->setSingleShot(true);
    timer->setInterval(500);
    QObject::connect(timer, &QTimer::timeout, [] { phFlushUiState(); });
  }
  return timer;
}

} // namespace

void phPersistUiState() {
  // Restarting the countdown means a burst of changes writes once, at its end.
  persistTimer()->start();
}

void phFlushUiState() {
  persistTimer()->stop();
  PhEditor::engine().getSubsystem<PhSettingsServer>().saveScope(
      PhSettingsScope::User);
}

PH_REGISTRATION {
  // Hidden wholesale: this is state the panels own, not choices to browse.
  PhType<PhEditorUiState>("EditorUiState")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::EditorVisible, false)
      .property("assetViewZoom", &PhEditorUiState::assetViewZoom)
      .meta(PhMeta::EditorVisible, false)
      .property("assetSortKey", &PhEditorUiState::assetSortKey)
      .meta(PhMeta::EditorVisible, false)
      .property("assetSortAscending", &PhEditorUiState::assetSortAscending)
      .meta(PhMeta::EditorVisible, false)
      .property("propertyPreviewExpanded",
                &PhEditorUiState::propertyPreviewExpanded)
      .meta(PhMeta::EditorVisible, false)
      .property("materialPreviewShape", &PhEditorUiState::materialPreviewShape)
      .meta(PhMeta::EditorVisible, false)
      .property("propertyLabelRatio", &PhEditorUiState::propertyLabelRatio)
      .meta(PhMeta::EditorVisible, false)
      .property("settingsLabelRatio", &PhEditorUiState::settingsLabelRatio)
      .meta(PhMeta::EditorVisible, false)
      .property("collapsedPropertyCards",
                &PhEditorUiState::collapsedPropertyCards)
      .meta(PhMeta::EditorVisible, false)
      .property("logCollapse", &PhEditorUiState::logCollapse)
      .meta(PhMeta::EditorVisible, false)
      .property("logShowInfo", &PhEditorUiState::logShowInfo)
      .meta(PhMeta::EditorVisible, false)
      .property("logShowWarnings", &PhEditorUiState::logShowWarnings)
      .meta(PhMeta::EditorVisible, false)
      .property("logShowErrors", &PhEditorUiState::logShowErrors)
      .meta(PhMeta::EditorVisible, false)
      .property("logFilterRegex", &PhEditorUiState::logFilterRegex)
      .meta(PhMeta::EditorVisible, false)
      .property("logHiddenCategories", &PhEditorUiState::logHiddenCategories)
      .meta(PhMeta::EditorVisible, false)
      .property("logDetailHeight", &PhEditorUiState::logDetailHeight)
      .meta(PhMeta::EditorVisible, false)
      .property("windowGeometry", &PhEditorUiState::windowGeometry)
      .meta(PhMeta::EditorVisible, false)
      .property("editorOnTop", &PhEditorUiState::editorOnTop)
      .meta(PhMeta::EditorVisible, false)
      .property("lastProjectPath", &PhEditorUiState::lastProjectPath)
      .meta(PhMeta::EditorVisible, false)
      .property("lastBrowseDir", &PhEditorUiState::lastBrowseDir)
      .meta(PhMeta::EditorVisible, false)
      .property("recentProjects", &PhEditorUiState::recentProjects)
      .meta(PhMeta::EditorVisible, false)
      .property("packageApprovedProjects",
                &PhEditorUiState::packageApprovedProjects)
      .meta(PhMeta::EditorVisible, false);
}
