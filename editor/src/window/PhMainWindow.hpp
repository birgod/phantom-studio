#pragma once

#include "PhEditor.hpp"
#include "PhEditorSession.hpp"
#include "settings/PhStartupSettings.hpp"
#include <PhScene.hpp>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

class QMenu;
class QQmlEngine;
class QQuickWidget;
class QTimer;
class QResizeEvent;
class PhAgentModel;
class PhTheme;
class PhSceneRuntime;
class PhSceneView;
class PhSelectionModel;
class PhOutlinerModel;
class PhPropertyModel;
class PhTextEditorModel;
class PhLspClient;
class PhTimelineModel;
class PhSequencerModel;
class PhAssetBrowserModel;
class PhAssetTreeModel;
class PhLogPanelModel;
class PhCommandHistoryModel;
class PhSceneFlowModel;
class PhTrayMode;
class PhConsoleModel;
class PhEditorState;
namespace ads {
class CDockManager;
class CDockWidget;
class CDockAreaWidget;
} // namespace ads

class PhMainWindow : public QMainWindow, public PhEditorHost {
  Q_OBJECT

public:
  explicit PhMainWindow(QWidget *parent = nullptr);
  ~PhMainWindow();

  bool loadSession(const QString &path);
  bool saveSession(const QString &path) const;

  // Start/stop/rebind the editor-hosted MCP server to match _session.mcp.
  // Tool execution is marshaled onto the GUI thread. Idempotent.
  void applyMcpConfig();

  const PhEditorSession &session() const { return _session; }

  // Hide every editor window to the system tray, the outputs running on (see
  // PhTrayMode). False where there is no tray to come back from.
  bool hideToTray();

  // Come up at launch: as the command line says (--tray, --editor), or else
  // as the project opened at launch says once it has loaded -- the window is
  // not shown before then (PhStartupSettings).
  void showAtLaunch();
  QString phantomTomlPath() const { return _phantomTomlPath; }

  // PhEditorHost: lets PhEditor realize plugin-contributed views.
  QWidget *hostWindow() override { return this; }
  void realizePanel(const PhPanelDescriptor &desc) override;
  void revealAsset(const QString &assetPath) override;
  void revealSceneNode(const QString &nodeId, const QString &sceneId,
                       bool is3d) override;

protected:
  void showEvent(QShowEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private slots:
  void newProject();
  void openProject();
  void saveProject();
  void saveProjectAs();
  void openSceneAsset(const QString &assetPath);
  // Route an asset that declares an editor surface to the document view that
  // provides it. Unknown surfaces are ignored, so a type can name one before
  // the editor grows it.
  void openAssetEditor(const QString &assetPath, const QString &surface);
  // The script written on an object rather than in an asset, in the same
  // editor. Keyed by object id, which no asset path collides with.
  void openObjectScriptEditor(const QString &sceneId, const QString &objectId);
  // Open a script in the configured external editor; false when none is set.
  bool openInExternalEditor(const QString &assetPath, int line = 1);
  // A file at a line, as a log entry names it: the asset that owns it in its
  // editor, anything else in the external editor or the system's handler.
  void openSourceLocation(const QString &file, int line);
  // Reload scripts whose files changed outside the editor (see definition).
  void pollScriptReloads();
  void onAssetRenamed(const QString &oldPath, const QString &newPath);
  void onSceneDockClosed(const QString &assetPath);
  void onViewportAreaCurrentChanged(int index);
  // Outliner-driven scene operations (close tab, rename asset, reorder).
  void closeSceneByPath(const QString &assetPath);
  void renameSceneByPath(const QString &assetPath, const QString &newName);
  void moveSceneInOrder(const QString &sourcePath, const QString &targetPath,
                        bool after);

private:
  // Runs the external editor command on a file. `asWorkspace` opens the project
  // folder alongside, which a script wants and an engine source does not.
  bool launchExternalEditor(const QString &file, int line, bool asWorkspace);
  // A dot on the Log tab while it holds errors nobody has looked at.
  void updateLogDockBadge();

  void setupMenuBar();
  void setupWindowMenu();
  // The launch's way of coming up, once it is known: the tray, or the window
  // (where there is no tray, the window either way). Only after showAtLaunch.
  void comeUp(PhStartupMode mode);
  // Show this window: maximised the first time, as it was every time after.
  void presentWindow();
  // The end of presentWindow's wait: the panels shown, and drawing resumed.
  void drawAtShownSize();
  void setupHelpMenu();
  // Raise the viewport dock of the scene owning an outliner selection (which
  // also makes it the active scene via onViewportAreaCurrentChanged).
  void activateSceneForId(const std::string &sceneId);
  void rebuildWindowMenu();
  // Schedules the project switch on a clean stack (see definition); the actual
  // teardown + reload runs in performLoadProject.
  void loadProject(const QString &phantomTomlPath);
  void performLoadProject(const QString &phantomTomlPath);
  void applyProjectToUi();
  void applyInitialPanelSizes();
  void clearAllScenes();
  std::string sceneIdForPath(const QString &assetPath) const;
  std::shared_ptr<PhSceneRuntime>
  runtimeForPath(const QString &assetPath) const;

  // Design tokens for the widget-side chrome. Never null while the editor is
  // initialized (PhEditor builds the theme before this window).
  PhTheme *theme() const;
  // Push the current tokens into the dock stylesheet. Re-run on theme change.
  void applyDockTheme();
  // Tab padding, which ADS won't take from QSS (it pins the tab layout's
  // vertical margins), so it goes on the layout directly.
  void applyTabMetrics(ads::CDockWidget *dock) const;

  // Session restore: open scenes are persisted to the session file as they are
  // opened/closed (independent of Save Project) and reopened on project load.
  void persistOpenScenes();
  // Coalesce frequent persists (e.g. tab switches) into one disk write so the
  // heavy layout serialization doesn't run on every interaction.
  void schedulePersist();
  void restoreOpenScenes();
  // Start a server for every language whose settings name one, and stop the
  // ones that no longer apply. Re-run on project load, since a server reads
  // the project it is pointed at.
  void refreshLanguageServers(const QString &projectRoot);
  // Merge an open scene's current editor view (3D camera, or 2D/graph pan-zoom)
  // into the session config, keyed by asset path. No-op if the scene has no
  // capturable state yet.
  void captureSceneViewState(const QString &assetPath);
  // The persisted view for a scene asset, or null if none was saved.
  const PhSceneViewState *savedViewFor(const QString &assetPath) const;
  // Explicit open-order of scenes (single source of truth, decoupled from ADS
  // dock internals). Drives session persistence and the Outliner ordering so a
  // rename keeps a scene in place and a project reopen restores the saved order
  // deterministically. Maintained on open/close/rename.
  std::vector<std::string> sceneTabOrder() const;
  void noteSceneOpened(const QString &assetPath);

  // Dock layout: auto-saved per project alongside the open scenes, plus named
  // templates managed from the menu-bar corner button.
  void setupLayoutButton();
  void populateLayoutMenu(QMenu *menu);
  void applyLayoutState(const QByteArray &state);
  // Strip duplicate dock entries from a serialized layout before restoring it.
  static QByteArray sanitizeLayoutState(const QByteArray &state);
  static QSet<QString> layoutWidgetNames(const QByteArray &state);
  void saveLayoutTemplate();
  // Re-resolve _viewportArea after restoreState recreates the dock areas.
  void rebindViewportArea();

  void saveLastProjectPath(const QString &tomlPath);
  void pushRecentProject(const QString &tomlPath);
  void refreshEditorState();
  QString lastBrowseDir() const;

  ads::CDockWidget *
  createPanelDock(const QString &title, const QString &qmlFile,
                  const QList<QPair<QString, QObject *>> &props);

  // A QML-hosting widget wired up for the editor (providers + shared context).
  //
  // Sharing one QQmlEngine across panels also shares one root context, so a
  // panel that publishes a *per-instance* context object (a graph panel's own
  // PhGraphModel) would overwrite its siblings'. Those pass isolated = true and
  // get a private engine; everything else — whose context objects are
  // editor-wide singletons — shares `_qmlEngine`.
  QQuickWidget *createQuickWidget(bool isolated = false);

private:
  // Shared by every panel that doesn't need an isolated context (see
  // createQuickWidget). A unique_ptr member, so it is destroyed after the
  // destructor body has deleted _dockManager and with it every QQuickWidget.
  std::unique_ptr<QQmlEngine> _qmlEngine;
  ads::CDockManager *_dockManager = nullptr;

  PhAgentModel *_agentModel = nullptr;
  // Language servers for the built-in editor, one per language that names a
  // command. A language with none simply has no entry, and its documents keep
  // the engine's own completion.
  std::map<QString, PhLspClient *> _lspClients;
  // ADS's own stylesheet, captured before our theme rules are appended, and
  // the colour scheme it was captured for (ADS ships a light and a dark one).
  QString _dockBaseStyleSheet;
  bool _dockBaseIsDark = false;
  ads::CDockAreaWidget *_viewportArea =
      nullptr; // center area holding scene docks
  ads::CDockWidget *_placeholderDock = nullptr;
  // Anchors for applyInitialPanelSizes (docks survive restoreState, areas
  // don't).
  ads::CDockWidget *_outlinerDock = nullptr;
  ads::CDockWidget *_assetsDock = nullptr;

  QMenu *_windowMenu = nullptr;
  PhTrayMode *_trayMode = nullptr;
  // Set for the project opened at launch: once it has loaded, its startup mode
  // is applied (PhStartupSettings). Later project switches leave it alone.
  bool _startupModePending = false;
  // What the command line asked for, which the project does not override.
  std::optional<PhStartupMode> _launchMode;
  // PhEditor has asked the window up, and it has not come up yet.
  bool _launchShowRequested = false;
  bool _everShown = false;
  // Shown, and holding off drawing until it has the size it was shown at:
  // see presentWindow. The panels are kept hidden until then.
  bool _awaitingShownSize = false;
  QList<QPointer<QQuickWidget>> _panelsAwaitingSize;
  QList<ads::CDockWidget *> _panelDocks; // fixed side panels, toggled by menu

  PhOutlinerModel *_outlinerModel = nullptr;
  PhPropertyModel *_propertyModel = nullptr;
  PhTimelineModel *_timelineModel = nullptr;
  PhSequencerModel *_sequencerModel = nullptr;
  PhSelectionModel *_selection = nullptr;
  PhAssetBrowserModel *_assetModel = nullptr;
  PhAssetTreeModel *_assetTreeModel = nullptr;
  PhLogPanelModel *_logModel = nullptr;
  ads::CDockWidget *_logDock = nullptr;
  int _unseenLogErrors = 0;
  PhCommandHistoryModel *_historyModel = nullptr;
  PhSceneFlowModel *_sceneFlowModel = nullptr;
  PhConsoleModel *_consoleModel = nullptr;
  PhEditorState *_editorState = nullptr;

  PhEditorSession _session;
  QString _phantomTomlPath;
  uint16_t _mcpServedPort = 0; // 0 = MCP server not currently serving
  bool _suspendScenePersist = false;
  bool _restoringLayout = false;
  QTimer *_persistTimer = nullptr; // debounces schedulePersist()
  bool _layoutRestored = false;
  QByteArray _defaultLayoutState;

  PhSceneView *_activeView = nullptr;

  struct SceneEntry {
    std::string sceneId;
    PhScene::SceneType sceneType = PhScene::SceneType::Custom;
    ads::CDockWidget *dock = nullptr;
    PhSceneView *view = nullptr;
  };
  std::map<QString, SceneEntry> _sceneEntries;
  QStringList _sceneOpenOrder; // explicit scene order (see sceneTabOrder)

  // Open text/script documents, keyed by asset path exactly as scenes are:
  // both are documents living as tabs in the centre area.
  struct TextEntry {
    PhTextEditorModel *model = nullptr;
    ads::CDockWidget *dock = nullptr;
  };
  std::map<QString, TextEntry> _textEntries;
};
