#pragma once

#include "PhEditor.hpp"
#include "common/PhEditorSession.hpp"
#include "settings/PhStartupSettings.hpp"
#include <scene/PhScene.hpp>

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
struct PhProjectEvent;
class PhAgentModel;
class PhTheme;
class PhSceneRuntime;
class PhSceneView;
class PhSelectionModel;
class PhOutlinerModel;
class PhPropertyModel;
class PhTextEditorModel;
class PhLspClient;
class PhPianoRollModel;
class PhCueGridModel;
class PhTimelineModel;
class PhAssetBrowserModel;
class PhAssetTreeModel;
class PhLogPanelModel;
class PhLogPrompt;
class PhCommandHistoryModel;
class PhSceneFlowModel;
class PhStatusBarModel;
class PhPerformanceModel;
class PhTrayMode;
class PhEditorOnTop;
class PhPackagesModel;
class PhEditorState;
class PhExportDialog;
class PhMovieRenderDialog;
class PhDockWorkbenches;
class PhWorkbenchStack;
namespace QFlexDock {
class DockManager;
class DockPanel;
class DockWorkspace;
struct DockPlacement;
} // namespace QFlexDock

class PhMainWindow : public QMainWindow, public PhEditorHost {
  Q_OBJECT

public:
  explicit PhMainWindow(QWidget *parent = nullptr);
  ~PhMainWindow();

  bool loadSession(const QString &path);
  bool saveSession(const QString &path) const;

  // Start/stop/rebind the editor-hosted MCP server to match _session.mcp.
  // Tool execution is marshaled onto the GUI thread. Idempotent.

  const PhEditorSession &session() const { return _session; }

  // Hide every editor window to the system tray, the outputs running on (see
  // PhTrayMode). False where there is no tray to come back from. Not
  // `announce`, the tray does not say so (PhTrayMode::enter).
  bool hideToTray(bool announce = true);

  // Come up at launch: as the command line says (--tray, --editor), or else
  // as the project opened at launch says once it has loaded -- the window is
  // not shown before then (PhStartupSettings).
  void showAtLaunch();
  QString phantomTomlPath() const { return _phantomTomlPath; }
  // Closes the open project and opens it again, asking about unsaved changes
  // first (PhEditor::reopenProject).
  void reopenProject();

  // PhEditorHost: lets PhEditor realize plugin-contributed views.
  QWidget *hostWindow() override { return this; }
  void realizePanel(const PhPanelDescriptor &desc) override;
  void realizeWorkbench(const PhWorkbenchDescriptor &desc) override;
  void removePanel(const PhPanelDescriptor &desc) override;
  void removeWorkbench(const PhWorkbenchDescriptor &desc) override;
  void revealAsset(const QString &assetPath) override;
  void openAsset(const QString &assetPath) override;
  void revealSceneNode(const QString &nodeId, const QString &sceneId) override;

  // SIGINT / SIGTERM: what Quit keeps (open scenes, window, layout) without
  // the question about unsaved changes, which nobody may be there to answer.
  void quitWithoutAsking();

protected:
  void showEvent(QShowEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private slots:
  // Home, with its form for a new project.
  void newProject();
  // In `location`/`name`; why it could not be made is shown on Home.
  void createProject(const QString &location, const QString &name,
                     const QString &templateId);
  void openProject();
  // False when something could not be written, which it has already said.
  bool saveProject();
  void saveProjectAs();
  // The project as something that runs on its own (PhProjectExport), asked
  // for in a dialog.
  void exportProject();
  // A movie of an open scene (PhMovieRenderServer), asked for in a dialog.
  void renderMovie();
  void openSceneAsset(const QString &assetPath);
  // What a person opening a scene goes through: its tab in front when it is
  // open, otherwise read on loading threads and opened without holding the
  // editor -- the tab comes with the scene server's `opened`.
  void requestSceneOpen(const QString &assetPath);
  // Route an asset that declares an editor surface to the document view that
  // provides it. Unknown surfaces are ignored, so a type can name one before
  // the editor grows it.
  void openAssetEditor(const QString &assetPath, const QString &surface);
  // Open a script in the configured external editor; false when none is set.
  bool openInExternalEditor(const QString &assetPath, int line = 1);
  // A file at a line, as a log entry names it: the asset that owns it in its
  // editor, anything else in the external editor or the system's handler.
  void openSourceLocation(const QString &file, int line);
  // Reload scripts whose files changed outside the editor (see definition).
  void pollScriptReloads();
  void onAssetRenamed(const QString &oldPath, const QString &newPath);
  // Scene operations of the outliner and of the scene's own tab (close,
  // rename asset, reorder). Closing a scene is the end of it here: the scene
  // is unloaded and its panel is gone.
  void closeSceneByPath(const QString &assetPath);
  void moveSceneInOrder(const QString &sourcePath, const QString &targetPath,
                        bool after);

private:
  // Runs the external editor command on a file. `asWorkspace` opens the project
  // folder alongside, which a script wants and an engine source does not.
  bool launchExternalEditor(const QString &file, int line, bool asWorkspace);
  // A dot on the Log tab while it holds errors nobody has looked at.
  void updateLogPanelBadge();

  // Whether the asset browser has the file, looking again for one made since.
  bool hasAssetRow(const QString &assetPath);
  void setupMenuBar();
  // The bar along the foot of the window, below every workbench, there or not
  // as its settings say (PhStatusBarSettings).
  void setupStatusBar(QWidget *centre);
  void syncStatusBar();
  void setupWindowMenu();
  // The launch's way of coming up, once it is known: the tray, or the window
  // (where there is no tray, the window either way). Only after showAtLaunch.
  void comeUp(PhStartupMode mode);
  // Show this window: maximised the first time, as it was every time after.
  void presentWindow();
  // The end of presentWindow's wait: the panels shown, and drawing resumed.
  void drawAtShownSize();
  void setupHelpMenu();
  // Bring the scene owning an outliner selection to the front, as the scene
  // the outliner and the properties are about.
  void activateSceneForId(const std::string &sceneId);
  // The document the editor is about: the one worked in last, wherever it is
  // docked, among those no other document has in front of it. A tool panel
  // sharing its tabs may cover it; that is working elsewhere.
  QFlexDock::DockPanel *currentDocument() const;
  // Makes a document that one, as working in it does.
  void setCurrentDocument(const QString &panelId);
  // The scene the outliner and the properties are about: the current
  // document, if that is a scene.
  void syncActiveScene();
  void setActiveScene(const QString &assetPath);
  QString scenePathFor(const QFlexDock::DockPanel *panel) const;
  void rebuildWindowMenu();
  // Made again when the workbenches change (never from one of their own
  // triggers, which would delete the action being triggered); checked when
  // the one in front does.
  void rebuildWorkbenchActions();
  void checkCurrentWorkbench();
  // Schedules the project switch on a clean stack (see definition); the actual
  // teardown + reload runs in performLoadProject.
  void loadProject(const QString &phantomTomlPath);
  void performLoadProject(const QString &phantomTomlPath);
  // What the project uses that cannot run here, before it is opened: offers
  // to install what is not installed. False when the person would rather not
  // open it after all. `atLaunch`: the project the editor starts with, which
  // may be a show machine's with nobody there to ask.
  bool settleMissingPlugins(const QString &phantomTomlPath, bool atLaunch);
  void applyProjectToUi();
  void clearAllScenes();
  std::string sceneIdForPath(const QString &assetPath) const;
  std::shared_ptr<PhSceneRuntime>
  runtimeForPath(const QString &assetPath) const;

  // Design tokens for the widget-side chrome. Never null while the editor is
  // initialized (PhEditor builds the theme before this window).
  PhTheme *theme() const;
  // Push the current tokens into the docking: its metrics, and the tab icons.
  // Re-run on theme change.
  void applyDockTheme();

  // Session restore: open scenes are persisted to the session file as they are
  // opened/closed (independent of Save Project) and reopened on project load.
  void persistOpenScenes();
  // Open scenes, geometry and layout to disk now: quitting stops the loop
  // that would write them later.
  void saveSession();
  // Coalesce frequent persists (e.g. tab switches) into one disk write so the
  // heavy layout serialization doesn't run on every interaction.
  void schedulePersist();
  // withLaunchScenes: also the scenes the project opens at launch -- as the
  // editor starts, or the first time a project is opened on this machine.
  void restoreOpenScenes(bool withLaunchScenes);
  // The project's scenes opened at launch (PhStartupSettings::scenes).
  void setLaunchScenes(const std::vector<std::string> &assetPaths);
  // Start a server for every language whose settings name one, and stop the
  // ones that no longer apply. Re-run on project load, since a server reads
  // the project it is pointed at, as a plugin brings a language or goes, and
  // as the setting changes.
  void refreshLanguageServers(const QString &projectRoot);
  // The files the language's scripts were just built from, for its server.
  void tellLanguageServer(const std::string &language);
  // The server of the document's language, or none.
  void attachLanguageServer(PhTextEditorModel &model);
  // The engine's API for whichever editor the author uses, which reads the
  // files directly. The loaded plugins decide what that API is, so it is
  // written as a project opens and as a plugin starts.
  void writeScriptStubs(const QString &projectRoot);
  // Merge an open scene's current editor view (3D camera, or 2D/graph pan-zoom)
  // into the session config, keyed by asset path. No-op if the scene has no
  // capturable state yet.
  void captureSceneViewState(const QString &assetPath);
  // The persisted view for a scene asset, or null if none was saved.
  const PhSceneViewState *savedViewFor(const QString &assetPath) const;
  // Explicit open-order of scenes (single source of truth, decoupled from
  // where their tabs are). Drives session persistence and the Outliner ordering
  // so a rename keeps a scene in place and a project reopen restores the saved
  // order deterministically. Maintained on open/close/rename.
  std::vector<std::string> sceneTabOrder() const;
  void noteSceneOpened(const QString &assetPath);

  // What the bar and Home ask about the workbenches of docked panels.
  void setupWorkbenchRequests();
  // What can be done with one of them, for its button's menu and Window's.
  void addWorkbenchActions(QMenu *menu, const QString &id);
  // Empty when they would rather not.
  QString askWorkbenchTitle(const QString &caption, const QString &title);
  void newWorkbench();
  void showNewWorkbench(const QString &id);

  // Writes the export the dialog asked for. The copying happens off this
  // thread; the report comes back here.
  void writeExport(const QString &folder);

  // The engine's project going and coming, whoever asked (a menu, a script,
  // a remote tool): the window follows.
  void projectClosing();
  void projectOpened(const PhProjectEvent &event);
  void closeProject();
  void refreshEditorState();
  QString lastBrowseDir() const;

  // A fixed panel: registered under `id`, which is what a saved layout knows
  // it by, and listed in the Window menu. `placement` is where it goes when
  // nothing says where; it is not placed anywhere yet.
  QFlexDock::DockPanel *
  createPanel(const QString &id, const QString &title, const QString &qmlFile,
              const QList<QPair<QString, QObject *>> &props,
              const QFlexDock::DockPlacement &placement);
  // A scene or a text document: a panel like any other, which starts out as a
  // tab beside the document worked in last (documentPlacement).
  QFlexDock::DockPanel *createDocumentPanel(const QString &id,
                                            const QString &title,
                                            const QString &iconName,
                                            QQuickWidget *content);
  // The same, for a scene: closing it tears the scene down.
  QFlexDock::DockPanel *createScenePanel(const QString &id,
                                         const QString &title,
                                         const QString &iconName,
                                         QQuickWidget *content);
  void showDocumentPanel(QFlexDock::DockPanel *panel);
  // Where a document goes when nothing remembers a place for it. `except` is
  // the document being placed, which is no place for itself.
  QFlexDock::DockPlacement documentPlacement(const QString &except) const;
  // Without a project the tool panels have nothing to show: they are put
  // away, the floating ones too.
  void putPanelsAway();
  // What a plugin's view was given to read, no longer there to be read.
  void dropContextObjects(const QList<QPair<QString, QObject *>> &objects);
  // The Start page stands in the documents' place while none is open, so a
  // project with no scene open still says what to do. Queued: one look per
  // burst of layout changes.
  void scheduleStartPanelSync();
  void syncStartPanel();
  // What the Start page lists: the project's scenes and the kinds of scene.
  void refreshProjectScenes();
  // Every open scene's playback, for the bar under each scene.
  void refreshSceneStates();
  void controlScenePlayback(const QString &sceneId, const QString &action);
  void createSceneAsset(const QString &typeName);
  // `key` is what _textEntries knows the document by.
  void showTextDocument(const QString &key, const QString &panelId,
                        PhTextEditorModel *model, QQuickWidget *content);
  // What is typed in the documents reaches their models when it is saved or
  // run. Hands it over now.
  void commitTextDocuments();
  // Asks about unsaved changes first; the document stays open if told to.
  void closeTextDocument(const QString &key);
  // A scene tab closed by the user: asks about unsaved changes first, as a
  // text document does.
  void requestCloseScene(const QString &assetPath);
  // Whether anything holds what its file does not -- an open scene, an
  // asset, a text document -- and, when something does, asks whether to save
  // it before going on. False: stay (the user cancelled, or a save failed).
  bool confirmUnsavedChanges(const QString &action);
  // For what reads the project's files: asks whether to save first, when there
  // is anything to. False: not to go on.
  bool offerToSave(const QString &title, const QString &question);
  // The tab of an open scene says whether it holds what its file does not.
  void setSceneModified(const QString &assetPath, bool modified);
  // The window says whether anything does (the title's [*]).
  void refreshWindowModified();
  void updateWindowTitle();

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
  QFlexDock::DockManager *_dockManager = nullptr;
  // The window's one workspace, which its workbenches arrange: tool panels and
  // documents dock in it alike.
  QFlexDock::DockWorkspace *_workspace = nullptr;
  PhWorkbenchStack *_workbenches = nullptr;
  PhDockWorkbenches *_dockWorkbenches = nullptr;
  QQuickWidget *_statusBar = nullptr;
  QAction *_actStatusBar = nullptr; // in the Window menu, which is rebuilt

  PhAgentModel *_agentModel = nullptr;
  // Language servers for the built-in editor, one per language that names a
  // command. A language with none simply has no entry, and its documents keep
  // the engine's own completion.
  std::map<QString, PhLspClient *> _lspClients;

  QMenu *_windowMenu = nullptr;
  // One per workbench, in the bar's order, with Ctrl+Alt+<n>. Owned by the
  // window (their shortcuts outlive the Window menu, which is rebuilt).
  QList<QAction *> _workbenchActions;
  PhTrayMode *_trayMode = nullptr;
  PhEditorOnTop *_onTop = nullptr;
  QAction *_actOnTop = nullptr; // in the Window menu, which is rebuilt
  // Set for the project opened at launch: once it has loaded, its startup mode
  // is applied (PhStartupSettings). Later project switches leave it alone.
  bool _startupModePending = false;
  // Set for the project opened at launch, whatever the command line says: it
  // also opens the scenes its startup settings name.
  bool _launchProjectPending = false;
  // What the command line asked for, which the project does not override.
  std::optional<PhStartupMode> _launchMode;
  // PhEditor has asked the window up, and it has not come up yet.
  bool _launchShowRequested = false;
  bool _everShown = false;
  // Shown, and holding off drawing until it has the size it was shown at:
  // see presentWindow. The panels are kept hidden until then.
  bool _awaitingShownSize = false;
  QList<QPointer<QQuickWidget>> _panelsAwaitingSize;
  QStringList _panelIds; // fixed side panels, toggled by menu

  PhOutlinerModel *_outlinerModel = nullptr;
  PhPropertyModel *_propertyModel = nullptr;
  PhTimelineModel *_timelineModel = nullptr;
  PhPianoRollModel *_pianoRollModel = nullptr;
  PhCueGridModel *_cueGridModel = nullptr;
  PhSelectionModel *_selection = nullptr;
  PhAssetBrowserModel *_assetModel = nullptr;
  PhAssetTreeModel *_assetTreeModel = nullptr;
  PhLogPanelModel *_logModel = nullptr;
  PhLogPrompt *_logPrompt = nullptr;
  QFlexDock::DockPanel *_logPanel = nullptr;
  int _unseenLogErrors = 0;
  PhCommandHistoryModel *_historyModel = nullptr;
  PhSceneFlowModel *_sceneFlowModel = nullptr;
  PhStatusBarModel *_statusBarModel = nullptr;
  PhPerformanceModel *_performanceModel = nullptr;
  PhPackagesModel *_packagesModel = nullptr;
  PhMovieRenderDialog *_renderDialog = nullptr;
  PhExportDialog *_exportDialog = nullptr;
  PhEditorState *_editorState = nullptr;

  PhEditorSession _session;
  QString _phantomTomlPath;
  bool _suspendScenePersist = false;
  QTimer *_persistTimer = nullptr; // debounces schedulePersist()

  PhSceneView *_activeView = nullptr;

  struct SceneEntry {
    std::string sceneId;
    PhScene::SceneType sceneType = PhScene::SceneType::Custom;
    QFlexDock::DockPanel *panel = nullptr;
    // The view is a QML item, destroyed with its panel's contents (a restore
    // that rebuilds the panel) while the entry stays: it goes null rather than
    // dangling, and the next activation finds the new one.
    QPointer<PhSceneView> view;
  };
  std::map<QString, SceneEntry> _sceneEntries;
  // A scene opened by anyone else -- a script, a remote tool -- opens here
  // too (PhSceneServer::opened). Set while this window opens one
  // itself, so its own opens are not answered twice.
  uint64_t _sceneOpenedCallback = 0;
  uint64_t _projectClosingCallback = 0;
  uint64_t _projectOpenedCallback = 0;
  uint64_t _pluginsChangedCallback = 0;
  uint64_t _scriptsBuiltCallback = 0;
  uint64_t _settingsChangedCallback = 0;
  // Unsaved state, as the engine tells it (PhSceneServer / PhAssetServer).
  uint64_t _sceneModifiedCallback = 0;
  uint64_t _sceneStateCallback = 0;
  // A page the engine asks to show in the browser (an OAuth2 sign-in).
  uint64_t _openUrlCallback = 0;
  uint64_t _assetModifiedCallback = 0;
  // Assets imported by something other than the browser (a script, a remote
  // tool, a plugin): the browser looks again, once per burst.
  uint64_t _assetChangedCallback = 0;
  bool _assetRefreshQueued = false;
  bool _openingScene = false;
  QStringList _sceneOpenOrder; // explicit scene order (see sceneTabOrder)
  // Scenes the session named that did not open this time. Kept in the session
  // rather than dropped by the next save: one launch that cannot open them must
  // not make every launch after it forget them.
  QStringList _unopenedScenes;

  // Open text/script documents, keyed by asset path exactly as scenes are:
  // both are documents living as tabs in the centre area.
  struct TextEntry {
    PhTextEditorModel *model = nullptr;
    QFlexDock::DockPanel *panel = nullptr;
  };
  std::map<QString, TextEntry> _textEntries;
  // Panel ids of the open documents, the one worked in last first.
  QStringList _documentHistory;
  bool _startSyncQueued = false;
};
