#pragma once

#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// A workbench of docked panels someone made, or where Edit starts from if they
// chose it (PhDockWorkbenches). How each is arranged now is the project's
// (PhLayoutConfig).
struct PhDockWorkbenchConfig {
  std::string id;
  std::string title;
  // The arrangement it starts from: QFlexDock layout (JSON), which names no
  // document. Empty: the default one.
  std::string layout;

  bool operator==(const PhDockWorkbenchConfig &) const = default;
};

// How the editor was left, for this user across every project: panel zoom and
// sort, window geometry. Which projects were opened is the engine's
// (PhRecentProjects): a remote tool asks for them too.
//
// A settings section, but every property is hidden from the settings window.
// Nobody goes looking for "asset browser zoom" in a settings list -- it is set
// by using the panel. It lives here anyway so the editor persists user state
// through one mechanism instead of keeping a second store alongside it.
//
// Per-project state belongs in PhEditorSession instead; this is what should
// follow the person regardless of which project is open.
class PhEditorUiState : public PhSettings {
public:
  double assetViewZoom = 0.4;
  int assetSortKey = 0;
  bool assetSortAscending = true;
  bool propertyPreviewExpanded = true;
  // What the property panel shows a material on (PhMaterialPreviewShape name).
  std::string materialPreviewShape = "Sphere";
  // Where the label column was dragged, as a fraction of the panel's width;
  // negative while it fits the labels (PhLabelColumn::chosenRatio).
  double propertyLabelRatio = -1.0;
  double settingsLabelRatio = -1.0;
  // Property cards folded shut, by component type name (PhPropertyModel).
  std::vector<std::string> collapsedPropertyCards;

  bool logCollapse = false;
  bool logShowInfo = true;
  bool logShowWarnings = true;
  bool logShowErrors = true;
  bool logFilterRegex = false;
  std::vector<std::string> logHiddenCategories;
  double logDetailHeight = 120.0;

  // In the order they are in the bar.
  std::vector<PhDockWorkbenchConfig> dockWorkbenches;
  std::string windowGeometry; // base64 QWidget::saveGeometry()
  // The editor kept above the outputs (PhEditorOnTop). Remembered because it
  // is how this machine's screens are: with every one of them an output, the
  // editor would come up underneath them again.
  bool editorOnTop = false;
  std::string lastBrowseDir;
  // Projects whose script packages someone let this machine download and
  // install (PhPackagesModel), by root folder.
  std::vector<std::string> packageApprovedProjects;
  // Licences of asset sites someone agreed to here, and whose assets are shown
  // since (PhOnlineAssetsModel): their name and the version of their text.
  std::vector<std::string> agreedAssetLicenses;
  // A model from a site that does not say how large it is is multiplied, as it
  // is added, by what its size tells (PhOnlineAssetDownload::likelyScale), or
  // by `onlineModelScale`.
  bool onlineModelsAutoScale = true;
  double onlineModelScale = 0.01;
};

// The live instance, or nullptr before the settings server is up.
PhEditorUiState *phUiState();

// Persists the User scope shortly after the last call. Coalesced: panel state
// changes in bursts (a zoom drag fires continuously) and each one must not cost
// a file write.
void phPersistUiState();

// Writes it out now. Call on the way out: a pending coalesced save would never
// fire once the event loop stops.
void phFlushUiState();
