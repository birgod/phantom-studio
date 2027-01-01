#include "window/PhMainWindow.hpp"

#include "PhEditor.hpp"
#include "agent/PhAgentModel.hpp"
#include "asset/PhAssetBrowserModel.hpp"
#include "asset/PhAssetTreeModel.hpp"
#include "common/PhDragPreviewProvider.hpp"
#include "common/PhEditorSessionBackend.hpp"
#include "common/PhEditorState.hpp"
#include "common/PhIconProvider.hpp"
#include "common/PhLiveImageProvider.hpp"
#include "common/PhSelectionModel.hpp"
#include "cuegrid/PhCueGridModel.hpp"
#include "export/PhExportDialog.hpp"
#include "graph/PhGraphModel.hpp"
#include "history/PhCommandHistoryModel.hpp"
#include "log/PhLogPanelModel.hpp"
#include "log/PhLogPrompt.hpp"
#include "log/PhQtLogSink.hpp"
#include "network/PhNetworkServer.hpp"
#include "onlineassets/PhOnlineAssetsModel.hpp"
#include "outliner/PhOutlinerModel.hpp"
#include "output/PhMovieRenderDialog.hpp"
#include "packages/PhPackagesModel.hpp"
#include "partlibrary/PhPartsModel.hpp"
#include "performance/PhPerformanceModel.hpp"
#include "pianoroll/PhPianoRollModel.hpp"
#include "property/PhPropertyModel.hpp"
#include "property/PhReflectedProperties.hpp"
#include "sceneflow/PhSceneFlowModel.hpp"
#include "script/PhLspClient.hpp"
#include "script/PhTextEditorModel.hpp"
#include "settings/PhEditorLaunchSettings.hpp"
#include "settings/PhEditorUiState.hpp"
#include "settings/PhSettingsDialog.hpp"
#include "showgroup/PhShowGroupModel.hpp"
#include "statusbar/PhStatusBarModel.hpp"
#include "statusbar/PhStatusBarSettings.hpp"
#include "theme/PhTheme.hpp"
#include "timeline/PhTimelineModel.hpp"
#include "viewport/PhCameraPreview.hpp"
#include "viewport/PhScene2dView.hpp"
#include "viewport/PhScene3dView.hpp"
#include "viewport/PhSceneCompositeView.hpp"
#include "viewport/PhSceneView.hpp"
#include "window/PhAboutDialog.hpp"
#include "window/PhEditorOnTop.hpp"
#include "window/PhMissingPluginsDialog.hpp"
#include "window/PhTrayMode.hpp"
#include "workbench/PhDockArrangement.hpp"
#include "workbench/PhDockWorkbenches.hpp"
#include "workbench/PhWorkbenchStack.hpp"
#include <PhEngine.hpp>
#include <ai/PhMcpServer.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhLog.hpp>
#include <graph/PhGraphNode.hpp>
#include <math/PhVector.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhMovieRenderServer.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhProjectExport.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/text/PhTextResource.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhGridRendererComponent3d.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <script/PhScriptEditorSettings.hpp>
#include <script/PhScriptToolingConfig.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <QAbstractEventDispatcher>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPalette>
#include <QPointer>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWidget>
#include <QResizeEvent>
#include <QShortcut>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>
#include <QWindow>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <QFlexDock/DockManager.h>

namespace {

using QFlexDock::DockArea;
using QFlexDock::DockPanel;

// A QQuickWidget waits 5 ms before it draws, on a precise timer, and Windows
// has 16 of those for the whole process. Waiting for the event loop all at
// once, the panels made at launch took every one: Qt warned of each timer
// after them, and those that go on (PhInputForwarder's) stayed coarse. So the
// wait of a hidden panel ends here. It draws nothing then, as it would not
// have when the timer fired: being shown has it draw.
void endWaitsOfHiddenPanels() {
#ifdef Q_OS_WIN
  const auto *dispatcher = QAbstractEventDispatcher::instance();
  if (!dispatcher)
    return;
  for (QWidget *widget : QApplication::allWidgets()) {
    auto *panel = qobject_cast<QQuickWidget *>(widget);
    if (!panel || panel->isVisible())
      continue;
    for (const auto &timer : dispatcher->timersForObject(panel)) {
      if (timer.timerType != Qt::PreciseTimer || timer.interval.count() == 0)
        continue;
      QTimerEvent event(timer.timerId);
      QCoreApplication::sendEvent(panel, &event);
    }
  }
#endif
}

// What a QQuickWidget keeps at the widget boundary and its scene has to be
// handed: the end of a field's focus on a press elsewhere, and the Tab key.
class PhQuickWidgetFocusFilter : public QObject {
public:
  using QObject::QObject;

protected:
  bool eventFilter(QObject *o, QEvent *e) override {
    if (e->type() == QEvent::MouseButtonPress) {
      clearFieldFocusOutsidePress(qobject_cast<QQuickWidget *>(o),
                                  static_cast<QMouseEvent *>(e));
    }
    if (e->type() == QEvent::KeyPress && offerTabToQml(o, e))
      return true;
    return QObject::eventFilter(o, e);
  }

private:
  // Qt Quick leaves a field focused when the press lands on an item that does
  // not accept focus itself (a panel background, label, separator...). End the
  // interaction at the common QQuickWidget boundary so text editors receive
  // their normal editingFinished notification and non-text fields drop their
  // focus highlight before the pressed item handles the click.
  static void clearFieldFocusOutsidePress(QQuickWidget *qw,
                                          QMouseEvent *mouse) {
    auto *window = qw ? qw->quickWindow() : nullptr;
    auto *focused = window ? window->activeFocusItem() : nullptr;
    const bool inputEditor =
        focused && (focused->flags() & QQuickItem::ItemAcceptsInputMethod);
    const bool focusField =
        focused && focused->property("clearFocusOnOutsidePress").toBool();
    if (!inputEditor && !focusField)
      return;

    const QPointF local = focused->mapFromScene(mouse->position());
    if (!focused->contains(local))
      focused->setFocus(false, Qt::MouseFocusReason);
  }

  // QWidget::event() runs its Tab focus traversal *before* keyPressEvent, so a
  // plain Tab moves the widget focus and never reaches the QML scene. This
  // filter sits on the QQuickWidget, ahead of that, and gives QML first
  // refusal: accepted (a panel bound Tab to something, e.g. the 2D viewport's
  // Select/Edit toggle) means consume it, otherwise traversal proceeds as
  // usual. Returns true when the event was consumed.
  static bool offerTabToQml(QObject *o, QEvent *e) {
    auto *key = static_cast<QKeyEvent *>(e);
    if (key->key() != Qt::Key_Tab && key->key() != Qt::Key_Backtab)
      return false;
    // Ctrl/Alt+Tab belong to the window manager.
    if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
      return false;
    auto *qw = qobject_cast<QQuickWidget *>(o);
    auto *window = qw ? qw->quickWindow() : nullptr;
    if (!window)
      return false;

    // Sent to the offscreen window, not back through the widget, so this filter
    // does not see its own event again.
    key->setAccepted(false);
    QCoreApplication::sendEvent(window, key);
    return key->isAccepted();
  }
};

// The panel's main view. A viewport panel can hold more than one PhSceneView
// (the 3D panel also carries a camera preview), so the one C++ drives is
// named rather than found by being declared first.
constexpr auto kSceneViewObjectName = "sceneView";

// QQuickWidget keeps touchpad pinch events at the widget boundary. Forward the
// incremental zoom either to a scene view or to the graph root's QML handler.
class PhNativeZoomGestureFilter : public QObject {
public:
  using QObject::QObject;

protected:
  bool eventFilter(QObject *o, QEvent *e) override {
    if (e->type() == QEvent::NativeGesture) {
      auto *g = static_cast<QNativeGestureEvent *>(e);
      if (g->gestureType() == Qt::ZoomNativeGesture) {
        if (auto *qw = qobject_cast<QQuickWidget *>(o)) {
          if (auto *root = qw->rootObject()) {
            if (auto *view =
                    root->findChild<PhSceneView *>(kSceneViewObjectName)) {
              view->pinchZoom(static_cast<float>(g->value()));
            } else {
              QMetaObject::invokeMethod(
                  root, "pinchZoom", Qt::DirectConnection,
                  Q_ARG(QVariant, QVariant::fromValue(g->value())));
            }
          }
        }
      }
    }
    return QObject::eventFilter(o, e);
  }
};

// Each opened scene on its own runtime thread unless the engine was started
// otherwise (PhEngineConfig::sceneThreads). Must be applied before start().
void applySceneThreadingPolicy(const std::shared_ptr<PhSceneRuntime> &runtime) {
  if (runtime &&
      PhEditor::engine().getSubsystem<PhSceneServer>().threadsScenes())
    runtime->setThreaded(true);
}

// Panel ids: what a saved layout knows each panel by, so they never change.
// The fixed panels have a plain word; a document's id names what it shows,
// behind a prefix that keeps the kinds apart (PhDockArrangement.hpp, with the
// Start page's: not a fixed panel, the editor opens and closes it).
const QString kMainWorkspace = QStringLiteral("main");
const QString kHomeWorkbench = QStringLiteral("home");
const QString kOutlinerPanel = QStringLiteral("outliner");
const QString kPropertiesPanel = QStringLiteral("properties");
const QString kAssetsPanel = QStringLiteral("assets");
const QString kLogPanel = QStringLiteral("log");
const QString kPianoRollPanel = QStringLiteral("pianoRoll");
const QString kTimelinePanel = QStringLiteral("timeline");
const QString kCueGridPanel = QStringLiteral("cueGrid");
const QString kPluginPanelPrefix = QStringLiteral("plugin:");

QString pluginPanelId(const PhPanelDescriptor &desc) {
  return kPluginPanelPrefix + (desc.id.isEmpty() ? desc.title : desc.id);
}

// Where a panel goes when nothing says where, which is also where it is to
// begin with: against a workspace as a whole, or beside another panel (and
// in the main workspace while that one is closed).
QFlexDock::DockPlacement inWorkspace(const QString &workspace, DockArea area,
                                     double fraction = -1.0) {
  QFlexDock::DockPlacement placement;
  placement.workspace = workspace;
  placement.area = area;
  placement.fraction = fraction;
  return placement;
}

QFlexDock::DockPlacement besidePanel(const QString &panel, DockArea area,
                                     double fraction = -1.0) {
  QFlexDock::DockPlacement placement =
      inWorkspace(kMainWorkspace, area, fraction);
  placement.relativeTo = panel;
  return placement;
}

// Bundled Tabler icon name for each fixed panel, by its id (a plugin's panel
// by its title). Empty = no tab icon.
QString panelIconName(const QString &key) {
  if (key == "outliner")
    return "binary-tree";
  if (key == "properties")
    return "adjustments";
  if (key == "assets")
    return "folder";
  if (key == "log")
    return "report";
  if (key == "history")
    return "history";
  if (key == "Mapping")
    return "layout-board-split";
  if (key == "timeline")
    return "keyframe-align-horizontal";
  if (key == "pianoRoll")
    return "piano";
  if (key == "cueGrid")
    return "grid-dots";
  if (key == "agent")
    return "message";
  if (key == "sceneFlow")
    return "sitemap";
  if (key == "performance")
    return "activity";
  if (key == "showGroup")
    return "network";
  if (key == "packages")
    return "package";
  if (key == "parts")
    return "puzzle";
  if (key == "onlineAssets")
    return "globe";
  return {};
}

// Image providers and warning routing. Per engine, not per widget — panels
// that share an engine share these.
void prepareQmlEngine(QQmlEngine *engine) {
  PhIconProvider::install(engine);
  PhLiveImageProvider::install(engine);
  PhDragPreviewProvider::install(engine);
  engine->setOutputWarningsToStandardError(true);
  QObject::connect(engine, &QQmlEngine::warnings,
                   [](const QList<QQmlError> &warns) {
                     for (const auto &w : warns)
                       qCritical() << "[QML]" << w.toString();
                   });
}

// Context objects every panel may reference, published on the engine's root
// context. Centralized so a new panel can't silently miss `theme` and fall
// back to unstyled defaults.
void publishSharedContext(QQmlContext *ctx, PhEditorState *editorState) {
  ctx->setContextProperty("editor", &PhEditor::instance());
  ctx->setContextProperty("theme", PhEditor::instance().theme());
  ctx->setContextProperty("editorState", editorState);
}

// Tab icons are rasterized with the tint baked in, so the panel keeps the
// name of its icon: a theme change renders it again.
constexpr auto kPanelIconProperty = "phIconName";

void applyPanelIcon(DockPanel *panel, const QString &name) {
  if (!panel || name.isEmpty())
    return;
  panel->setProperty(kPanelIconProperty, name);
  auto *theme = PhEditor::instance().theme();
  const QColor tint =
      theme ? theme->color(QStringLiteral("icon")) : QColor(0xb4, 0xb8, 0xc2);
  panel->setIcon(PhIconProvider::icon(name, tint));
}

QString panelIconName(const DockPanel *panel) {
  return panel ? panel->property(kPanelIconProperty).toString() : QString();
}

constexpr const char *kEditorCameraName = "EditorCamera";
constexpr const char *kEditorGridName = "EditorGrid";

constexpr uint32_t kEditorCameraFlags =
    static_cast<uint32_t>(PhNodeFlag::EditorOnly) |
    static_cast<uint32_t>(PhNodeFlag::HiddenInHierarchy) |
    static_cast<uint32_t>(PhNodeFlag::NotSerializable) |
    static_cast<uint32_t>(PhNodeFlag::NotSelectable);

constexpr uint32_t kEditorGridFlags =
    static_cast<uint32_t>(PhNodeFlag::EditorOnly) |
    static_cast<uint32_t>(PhNodeFlag::HiddenInHierarchy) |
    static_cast<uint32_t>(PhNodeFlag::NotSerializable) |
    static_cast<uint32_t>(PhNodeFlag::NotSelectable);

void collectNodesNamed(PhNode3d *node, const std::string &name,
                       std::vector<PhNode3d *> &out) {
  if (!node)
    return;

  if (node->name() == name && node->hasFlag(PhNodeFlag::EditorOnly))
    out.push_back(node);

  for (size_t i = 0; i < node->childCount(); ++i)
    collectNodesNamed(node->getChild(i), name, out);
}

void deleteDetachedNode(PhNode3d *node) {
  if (auto *parent = node ? node->parent() : nullptr)
    parent->takeChild(node);
}

// Default editor camera framing for a fresh 3D scene: look down at the origin
// from a diagonal vantage point. The position keeps a norm of 5 (the same
// distance the controller's initTarget assumes) so the orbit pivot lands
// exactly on the origin.
PhVector3f defaultEditorCameraPosition() {
  return PhVector3f(1.0f, 1.0f, -1.0f).normalized() * 5.0f;
}
const PhVector3f kDefaultEditorCameraTarget(0.0f, 0.0f, 0.0f);

std::unique_ptr<PhNode3d> createEditorCameraNode(const PhVector3f &position,
                                                 const PhVector3f &target) {
  auto camNode = std::make_unique<PhNode3d>(kEditorCameraName);
  camNode->setFlags(kEditorCameraFlags);
  camNode->transform().setPosition(position);
  camNode->transform().lookAt(target);
  auto cam = std::make_shared<PhCameraComponent3d>();
  cam->setFlag(PhComponentFlag::EditorOnly);
  cam->setPerspective(60.0f, 0.1f, 1000.0f);
  camNode->addComponent(cam);
  return camNode;
}

// Guarantees exactly one editor camera node and frames it at (position,
// target). Baking the saved view in here — synchronously, as the node is
// created — is what makes restore deterministic: the camera is born at the
// persisted position instead of being nudged there by a later async task.
PhNode3d *ensureSingleEditorCamera(PhScene3d &scene, const PhVector3f &position,
                                   const PhVector3f &target) {
  std::vector<PhNode3d *> editorCameras;
  collectNodesNamed(scene.rootNode(), kEditorCameraName, editorCameras);

  PhNode3d *keep = nullptr;
  for (auto *node : editorCameras)
    if (node->getComponent<PhCameraComponent3d>()) {
      keep = node;
      break;
    }

  if (!keep)
    keep = editorCameras.empty() ? scene.rootNode()->addChild(
                                       createEditorCameraNode(position, target))
                                 : editorCameras.front();

  for (auto it = editorCameras.rbegin(); it != editorCameras.rend(); ++it) {
    auto *node = *it;
    if (node != keep)
      deleteDetachedNode(node);
  }

  if (keep) {
    keep->setFlags(kEditorCameraFlags);
    keep->transform().setPosition(position);
    keep->transform().lookAt(target);
    auto *camera = keep->getComponent<PhCameraComponent3d>();
    if (!camera) {
      auto newCamera = std::make_shared<PhCameraComponent3d>();
      newCamera->setPerspective(60.0f, 0.1f, 1000.0f);
      keep->addComponent(newCamera);
      camera = newCamera.get();
    }
    camera->setFlag(PhComponentFlag::EditorOnly);
  }

  return keep;
}

void ensureSingleEditorGrid(PhScene3d &scene) {
  std::vector<PhNode3d *> editorGrids;
  collectNodesNamed(scene.rootNode(), kEditorGridName, editorGrids);

  for (auto it = editorGrids.rbegin(); it != editorGrids.rend(); ++it)
    deleteDetachedNode(*it);

  auto *gridNode = scene.rootNode()->createChild(kEditorGridName);
  gridNode->setFlags(kEditorGridFlags);
  auto grid = std::make_shared<PhGridRendererComponent3d>();
  grid->setFlag(PhComponentFlag::EditorOnly);
  gridNode->addComponent(grid);
}

} // namespace

namespace {

// The folder of the project open; empty while none is.
QString openProjectRoot() {
  const PhProject *project = PhEditor::engine().project();
  return project ? QString::fromStdString(project->root()) : QString();
}

// How a project comes up at launch (PhStartupSettings), read before it is
// open.
bool projectStartsInTray(const QString &phantomTomlPath) {
  const std::filesystem::path file =
      PhFilePath::fromUtf8(
          QFileInfo(phantomTomlPath).absolutePath().toStdString()) /
      PhFilePath::fromUtf8(
          PhSettingsServer::fileName(PhSettingsDomain::Editor));
  const auto sections =
      PhArchiveFile::read(PhFilePath::toUtf8(file), PhArchive::Format::TOML);
  const PhArchive *startup =
      sections ? sections->find("StartupSettings") : nullptr;
  const PhArchive *mode = startup ? startup->find("mode") : nullptr;
  return mode && mode->isString() && mode->asString() == "Tray";
}

} // namespace

PhMainWindow::PhMainWindow(QWidget *parent) : QMainWindow(parent) {
  updateWindowTitle();
  setMinimumSize(1280, 720);
  setupMenuBar();

  _outlinerModel = new PhOutlinerModel(this);
  _outlinerModel->setSceneOrderProvider([this] { return sceneTabOrder(); });
  _propertyModel = new PhPropertyModel(this);
  _logModel = new PhLogPanelModel(this);
  _logPrompt = new PhLogPrompt(_logModel, this);
  _historyModel = new PhCommandHistoryModel(this);
  _sceneFlowModel = new PhSceneFlowModel(this);
  _statusBarModel = new PhStatusBarModel(_logModel, this);
  _performanceModel = new PhPerformanceModel(_selection, this);
  // Before a project opens: its packages must wait for approval from the
  // first job on.
  _packagesModel = new PhPackagesModel(this);
  _editorState = new PhEditorState(this);
  connect(_editorState, &PhEditorState::newProjectRequested, this,
          &PhMainWindow::newProject);
  connect(_editorState, &PhEditorState::openProjectRequested, this,
          &PhMainWindow::openProject);
  connect(_editorState, &PhEditorState::openRecentRequested, this,
          [this](const QString &path) {
            if (QFileInfo::exists(path) &&
                confirmUnsavedChanges(
                    tr("Save the changes before closing this project?")))
              loadProject(path);
          });
  connect(_editorState, &PhEditorState::forgetRecentRequested, this,
          [this](const QString &path) {
            PhRecentProjects::forget(path.toStdString());
            refreshEditorState();
          });
  connect(_editorState, &PhEditorState::closeProjectRequested, this,
          &PhMainWindow::closeProject);
  connect(_editorState, &PhEditorState::createProjectRequested, this,
          &PhMainWindow::createProject);
  connect(_editorState, &PhEditorState::newSceneRequested, this,
          &PhMainWindow::createSceneAsset);
  connect(_editorState, &PhEditorState::openSceneRequested, this,
          &PhMainWindow::requestSceneOpen);
  connect(_editorState, &PhEditorState::scenePlaybackRequested, this,
          &PhMainWindow::controlScenePlayback);
  connect(
      _editorState, &PhEditorState::settingsRequested, this,
      [this](const QString &section) { phShowSettingsDialog(this, section); });
  PhLog::addSink(std::make_shared<PhQtLogSink>(_logModel));

  _assetModel = new PhAssetBrowserModel(this);
  _assetTreeModel = new PhAssetTreeModel(_assetModel, this);
  auto &engine = PhEditor::engine();
  _assetModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _assetModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _assetModel->setPreviewServer(engine.findSubsystem<PhPreviewServer>());
  _outlinerModel->setSceneServer(engine.findSubsystem<PhSceneServer>());
  _outlinerModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _outlinerModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _outlinerModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
  _propertyModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _propertyModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _propertyModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
  _historyModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
  const QString projectRoot = openProjectRoot();
  if (!projectRoot.isEmpty()) {
    _assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
  }
  connect(_assetModel, &PhAssetBrowserModel::sceneAssetActivated, this,
          &PhMainWindow::requestSceneOpen);
  // On the engine's thread, which is this one: the window's own opens run
  // there (performLoadProject), and so do remote tools (PhMcpServer).
  _projectClosingCallback = engine.projectClosing().connect(
      [this](const PhProjectEvent &) { projectClosing(); });
  _projectOpenedCallback = engine.projectOpened().connect(
      [this](const PhProjectEvent &event) { projectOpened(event); });
  _pluginsChangedCallback =
      engine.getSubsystem<PhPluginServer>().changed().connect(
          [this](const PhPluginsChangedEvent &event) {
            if (const QString root = openProjectRoot();
                (!event.started.empty() || !event.stopped.empty() ||
                 !event.offeringChanged.empty()) &&
                !root.isEmpty()) {
              writeScriptStubs(root);
              refreshLanguageServers(root);
            }
            // A plugin's assets come and go from the browser with it: being
            // set aside is no asset event of its own.
            if (!event.offeringChanged.empty() && _assetModel)
              _assetModel->refresh();
          });
  _scriptsBuiltCallback =
      engine.getSubsystem<PhScriptingServer>().built().connect(
          [self =
               QPointer<PhMainWindow>(this)](const PhScriptsBuiltEvent &event) {
            // On the thread that waited for the build.
            if (!self)
              return;
            QMetaObject::invokeMethod(
                self,
                [self, language = event.language] {
                  if (self)
                    self->tellLanguageServer(language);
                },
                Qt::QueuedConnection);
          });
  _settingsChangedCallback =
      engine.getSubsystem<PhSettingsServer>().changed().connect(
          [self = QPointer<PhMainWindow>(this)](
              const PhSettingsChangedEvent &event) {
            if (self && event.type &&
                event.type == PhTypeRegistry::getType<PhStatusBarSettings>())
              QMetaObject::invokeMethod(
                  self,
                  [self] {
                    if (self)
                      self->syncStatusBar();
                  },
                  Qt::QueuedConnection);
            const PhPropertyInfo *property =
                event.type ? event.type->findProperty(event.property) : nullptr;
            if (!self || !property ||
                property->meta(PhMeta::ScriptLanguageServer).empty())
              return;
            QMetaObject::invokeMethod(
                self,
                [self] {
                  if (const QString root = self ? openProjectRoot() : QString();
                      !root.isEmpty())
                    self->refreshLanguageServers(root);
                },
                Qt::QueuedConnection);
          });
  _sceneOpenedCallback = engine.getSubsystem<PhSceneServer>().opened().connect(
      [self = QPointer<PhMainWindow>(this)](const PhSceneOpenedEvent &event) {
        if (!self ||
            (QThread::currentThread() == self->thread() && self->_openingScene))
          return;
        QMetaObject::invokeMethod(
            self,
            [self, path = QString::fromStdString(event.assetPath)] {
              if (self)
                self->openSceneAsset(path);
            },
            Qt::QueuedConnection);
      });
  // Heard on the main thread already (PhNetworkServer posts it).
  _openUrlCallback =
      engine.getSubsystem<PhNetworkServer>().openUrlRequested().connect(
          [](const PhOpenUrlRequest &request) {
            QDesktopServices::openUrl(
                QUrl(QString::fromStdString(request.url)));
          });
  // What holds something its file does not is marked where it is shown: a
  // scene on its tab, an asset in the browser, anything in the title.
  // A scene played or stopped by anyone -- a script, a remote tool -- shows as
  // it is, not as the editor's own buttons last left it.
  _sceneStateCallback =
      engine.getSubsystem<PhSceneServer>().stateChanged().connect(
          [self = QPointer<PhMainWindow>(this)](const PhSceneStateEvent &) {
            if (!self)
              return;
            QMetaObject::invokeMethod(
                self,
                [self] {
                  if (!self)
                    return;
                  self->_outlinerModel->refresh();
                  self->_propertyModel->refreshSelection();
                  self->refreshSceneStates();
                },
                Qt::QueuedConnection);
          });
  _sceneModifiedCallback =
      engine.getSubsystem<PhSceneServer>().modifiedChanged().connect(
          [self = QPointer<PhMainWindow>(this)](
              const PhSceneModifiedEvent &event) {
            // On the scene's own thread.
            if (!self)
              return;
            QMetaObject::invokeMethod(
                self,
                [self, path = QString::fromStdString(event.assetPath),
                 modified = event.modified] {
                  if (self)
                    self->setSceneModified(path, modified);
                },
                Qt::QueuedConnection);
          });
  auto &as = engine.getSubsystem<PhAssetServer>();
  _assetModifiedCallback =
      as.modifiedChanged().connect([this](const PhAssetModifiedEvent &event) {
        // On this thread: the engine's update is driven from here.
        _assetModel->setAssetModified(QString::fromStdString(event.assetPath),
                                      event.modified);
        refreshWindowModified();
        if (event.modified)
          return;
        _propertyModel->renewPreview(QString::fromStdString(event.assetPath));
        const PhAsset *asset =
            PhEditor::engine().getSubsystem<PhAssetServer>().findByPath(
                event.assetPath);
        if (!asset)
          return;
        const QString id = QString::fromStdString(asset->id);
        emit PhEditor::instance().assetSaved(id);
      });
  // On whichever thread changed them (a remote tool's, say): queued, and one
  // refresh for however many changes came before it ran.
  _assetChangedCallback = as.changed().connect(
      [self = QPointer<PhMainWindow>(this)](const PhAssetsChangedEvent &) {
        PhMainWindow *window = self.data();
        if (!window)
          return;
        QMetaObject::invokeMethod(
            window,
            [self] {
              if (!self || self->_assetRefreshQueued)
                return;
              self->_assetRefreshQueued = true;
              QMetaObject::invokeMethod(
                  self,
                  [self] {
                    if (!self)
                      return;
                    self->_assetRefreshQueued = false;
                    self->_assetModel->refresh();
                    self->refreshProjectScenes();
                  },
                  Qt::QueuedConnection);
            },
            Qt::QueuedConnection);
      });
  connect(_assetModel, &PhAssetBrowserModel::assetEditorRequested, this,
          &PhMainWindow::openAssetEditor);
  connect(_assetModel, &PhAssetBrowserModel::assetRenamed, this,
          &PhMainWindow::onAssetRenamed);
  connect(_assetModel, &PhAssetBrowserModel::assetSelected, this,
          [this](const QString &path) {
            if (auto it = _sceneEntries.find(path); it != _sceneEntries.end()) {
              _propertyModel->setSceneId(sceneIdForPath(path));
              return;
            }
            _propertyModel->setResourceFromAssetPath(path);
            _pianoRollModel->showAsset(path);
            _cueGridModel->showAsset(path);
          });
  connect(_assetTreeModel, &PhAssetTreeModel::expandedPathsChanged, this,
          &PhMainWindow::schedulePersist);
  // Single point that turns a selection into Inspector content + a raised
  // scene tab. Every panel/viewport reports its picks to _selection and
  // reflects the result itself, so this is the only place that fans selection
  // out to the Inspector — adding a new scene type needs no change here.
  _timelineModel = new PhTimelineModel(this);
  _timelineModel->setCommandServer(engine.findSubsystem<PhCommandServer>());

  _pianoRollModel = new PhPianoRollModel(this);
  _pianoRollModel->setCommandServer(engine.findSubsystem<PhCommandServer>());

  _cueGridModel = new PhCueGridModel(this);
  _cueGridModel->setCommandServer(engine.findSubsystem<PhCommandServer>());

  _selection = new PhSelectionModel(this);
  _outlinerModel->setSelectionModel(_selection);
  connect(_selection, &PhSelectionModel::changed, this,
          [this](const PhSelectionModel::Selection &sel) {
            activateSceneForId(sel.sceneId);
            _timelineModel->setSelection(sel);
          });
  connect(_timelineModel, &PhTimelineModel::nodeRequested, this,
          [this](const QString &nodeId, const QString &sceneId) {
            _selection->selectObjectId(PhSelectionModel::Kind::Node,
                                       nodeId.toStdString(),
                                       sceneId.toStdString());
          });
  // A Properties view may be replaced through a route that is not represented
  // by the scene selection (for example, selecting an asset). Re-applying the
  // current selection on every explicit pick makes clicking an already-current
  // outliner row restore its Properties content while changed() remains
  // idempotent for selection reflectors.
  connect(_selection, &PhSelectionModel::activated, _propertyModel,
          &PhPropertyModel::setSelection);
  connect(_outlinerModel, &PhOutlinerModel::expandedKeysChanged, this,
          &PhMainWindow::persistOpenScenes);
  connect(_outlinerModel, &PhOutlinerModel::requestCloseScene, this,
          &PhMainWindow::closeSceneByPath);
  connect(_outlinerModel, &PhOutlinerModel::requestRenameScene, _assetModel,
          &PhAssetBrowserModel::renameByPath);
  connect(_propertyModel, &PhPropertyModel::assetRenameRequested, _assetModel,
          &PhAssetBrowserModel::renameByPath);
  connect(_propertyModel, &PhPropertyModel::nodesRequested, this,
          [this](const std::string &sceneId,
                 const std::vector<std::string> &nodeIds) {
            _selection->pick(PhSelectionModel::Kind::Node, sceneId, nodeIds,
                             PhSelectOp::Replace);
          });
  connect(_outlinerModel, &PhOutlinerModel::requestMoveScene, this,
          &PhMainWindow::moveSceneInOrder);
  for (auto sig :
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::revisionChanged})
    connect(_propertyModel, sig, this, [this]() {
      if (_activeView)
        _activeView->update();
    });
  connect(_propertyModel, &PhPropertyModel::sceneChanged, this,
          [this]() { _outlinerModel->refreshData(); });
  connect(_propertyModel, &PhPropertyModel::assetsChanged, this,
          [this]() { _assetModel->refresh(); });
  // Inspector edits (lock/active/name/...) must mirror into the Outliner, and
  // Outliner edits back into the Inspector, so both views of one object agree.
  for (auto sig :
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::objectChanged})
    connect(_propertyModel, sig, this,
            [this]() { _outlinerModel->refreshData(); });
  connect(_outlinerModel, &PhOutlinerModel::objectEdited, this,
          [this]() { _propertyModel->refreshSelection(); });

  // Undo/Redo shortcuts
  auto *undoShortcut = new QShortcut(QKeySequence::Undo, this);
  connect(undoShortcut, &QShortcut::activated, this,
          [&engine]() { engine.getSubsystem<PhCommandServer>().undo(); });
  auto *redoShortcut = new QShortcut(QKeySequence::Redo, this);
  connect(redoShortcut, &QShortcut::activated, this,
          [&engine]() { engine.getSubsystem<PhCommandServer>().redo(); });

  _dockManager = new QFlexDock::DockManager(this);
  // The window restores its own geometry, and layout changes are not among
  // the edits Ctrl+Z walks back.
  _dockManager->setRestoresWindowGeometry(false);
  _dockManager->setUndoLimit(0);

  // Every panel docks in the window's one workspace, the documents (scenes and
  // text) among the tool panels as their equals: no part of it is kept for
  // them, so a group goes with its last tab and a maximized one fills the
  // window. A margin around it (applyDockTheme) has the outermost panels
  // stand as far from the window's edge as from each other.
  _workspace = _dockManager->createWorkspace(kMainWorkspace);
  auto *emptyWidget = createQuickWidget();
  emptyWidget->setSource(QUrl("qrc:/src/workbench/EmptyWorkspace.qml"));
  _workspace->setPlaceholderWidget(emptyWidget);

  // The centre is the workbench in front: Home, which needs no project, and
  // those of the docked panels, each arranged its own way.
  auto *bar = createQuickWidget();
  bar->setSource(QUrl("qrc:/src/workbench/WorkbenchBar.qml"));
  bar->setFixedWidth(44);
  auto *home = createQuickWidget();
  home->setSource(QUrl("qrc:/src/workbench/HomeWorkbench.qml"));
  _workbenches = new PhWorkbenchStack(_editorState, bar, this);
  _workbenches->add({kHomeWorkbench, tr("Home"), "home", false, home});
  _dockWorkbenches = new PhDockWorkbenches(
      _dockManager, _workspace, _workbenches, &_session.layout,
      {.tools = [this] { return _panelIds; },
       .documents = [this] { return _documentHistory; },
       .currentDocument =
           [this] {
             const DockPanel *panel = currentDocument();
             return panel ? panel->id() : QString();
           }},
      this);
  if (const auto *ui = phUiState())
    _dockWorkbenches->load(ui->dockWorkbenches);
  setupWorkbenchRequests();
  auto *centre = new QWidget(this);
  auto *rows = new QVBoxLayout(centre);
  rows->setContentsMargins(0, 0, 0, 0);
  rows->setSpacing(0);
  rows->addWidget(_workbenches, 1);
  setupStatusBar(centre);
  setCentralWidget(centre);
  connect(_editorState, &PhEditorState::workbenchesChanged, this,
          &PhMainWindow::rebuildWorkbenchActions);
  connect(_editorState, &PhEditorState::currentWorkbenchChanged, this,
          &PhMainWindow::checkCurrentWorkbench);
  rebuildWorkbenchActions();
  // The document being worked in, or last worked in, says which scene the
  // outliner and the properties are about. Documents dock anywhere, so it is
  // followed by panel rather than asked of the centre. A layout change may
  // close it or put another document in front of it.
  connect(_dockManager, &QFlexDock::DockManager::activePanelChanged, this,
          [this](DockPanel *panel) {
            if (panel)
              setCurrentDocument(panel->id());
          });
  connect(_dockManager, &QFlexDock::DockManager::layoutChanged, this,
          &PhMainWindow::syncActiveScene);
  connect(_dockManager, &QFlexDock::DockManager::panelAboutToBeUnregistered,
          this, [this](DockPanel *panel) {
            if (_documentHistory.removeAll(panel->id()) > 0)
              scheduleStartPanelSync();
          });

  applyDockTheme();
  // Re-theme in place when the theme changes: no restart, and the QML panels
  // rebind off the same tokens.
  if (auto *th = theme())
    connect(th, &PhTheme::changed, this, &PhMainWindow::applyDockTheme);

  DockPanel *outlinerPanel = createPanel(
      kOutlinerPanel, tr("Outliner"), "qrc:/src/outliner/OutlinerPanel.qml",
      {{"outlinerModel", _outlinerModel},
       {"propertyModel", _propertyModel},
       {"assetModel", _assetModel}},
      inWorkspace(kMainWorkspace, DockArea::Left, 0.25));
  if (auto *qw = qobject_cast<QQuickWidget *>(outlinerPanel->widget()))
    qw->setAcceptDrops(true);

  // Under the outliner: what the scene is made of above what it can be made
  // of, both a drag away from the scene.
  DockPanel *assetPanel = createPanel(
      kAssetsPanel, tr("Assets"), "qrc:/src/asset/AssetPanel.qml",
      {{"assetModel", _assetModel}, {"assetTreeModel", _assetTreeModel}},
      besidePanel(kOutlinerPanel, DockArea::Bottom, 0.45));
  if (auto *qw = qobject_cast<QQuickWidget *>(assetPanel->widget()))
    qw->setAcceptDrops(true);

  createPanel(kPropertiesPanel, tr("Properties"),
              "qrc:/src/property/PropertiesPanel.qml",
              {{"propertyModel", _propertyModel}},
              inWorkspace(kMainWorkspace, DockArea::Right, 0.2));

  // The middle, between the outliner and the properties, with the other tool
  // tabs; the documents open above it (documentPlacement).
  _logPanel = createPanel(kLogPanel, tr("Log"), "qrc:/src/log/LogPanel.qml",
                          {{"logModel", _logModel}, {"logPrompt", _logPrompt}},
                          inWorkspace(kMainWorkspace, DockArea::Center));
  connect(_logModel, &PhLogPanelModel::sourceRequested, this,
          &PhMainWindow::openSourceLocation);
  // Counted only while the panel is out of sight: an error the user watched
  // arrive needs no reminder.
  connect(_logModel, &PhLogPanelModel::errorAppended, this, [this] {
    if (_logPanel->widget() && _logPanel->widget()->isVisible())
      return;
    // The icon is re-rendered only when the dot appears; a burst of errors
    // just moves the count.
    if (++_unseenLogErrors == 1)
      updateLogPanelBadge();
    else
      _logPanel->setToolTip(
          tr("%n unread error(s)", nullptr, _unseenLogErrors));
  });
  connect(_logPanel, &DockPanel::visibilityChanged, this, [this](bool visible) {
    if (visible && _unseenLogErrors > 0) {
      _unseenLogErrors = 0;
      updateLogPanelBadge();
    }
  });
  connect(_logModel, &PhLogPanelModel::levelCountsChanged, this, [this] {
    if (_unseenLogErrors > 0 && _logModel->errorCount() == 0) {
      _unseenLogErrors = 0;
      updateLogPanelBadge();
    }
  });

  createPanel(QStringLiteral("history"), tr("History"),
              "qrc:/src/history/CommandHistoryPanel.qml",
              {{"historyModel", _historyModel}},
              besidePanel(kLogPanel, DockArea::Center));
  // The Timeline panel edits a Timeline component's tracks, and the keys of an
  // Animation's clips.
  DockPanel *timelinePanel = createPanel(
      kTimelinePanel, tr("Timeline"), "qrc:/src/timeline/TimelinePanel.qml",
      {{"timelineModel", _timelineModel}},
      besidePanel(kLogPanel, DockArea::Center));
  // Clips are placed by dropping a player dragged from the outliner.
  if (auto *qw = qobject_cast<QQuickWidget *>(timelinePanel->widget()))
    qw->setAcceptDrops(true);
  // The notes of the MIDI File asset that was last picked.
  createPanel(kPianoRollPanel, tr("Piano Roll"),
              "qrc:/src/pianoroll/PianoRollPanel.qml",
              {{"pianoRollModel", _pianoRollModel}},
              besidePanel(kLogPanel, DockArea::Center));
  // The Cue Grid asset that was last picked.
  DockPanel *cueGridPanel = createPanel(
      kCueGridPanel, tr("Cue Grid"), "qrc:/src/cuegrid/CueGridPanel.qml",
      {{"cueGridModel", _cueGridModel}},
      besidePanel(kLogPanel, DockArea::Center));
  // Players and the layers of a Switcher come from the outliner.
  if (auto *qw = qobject_cast<QQuickWidget *>(cueGridPanel->widget()))
    qw->setAcceptDrops(true);
  _cueGridModel->follow(cueGridPanel->widget());
  createPanel(QStringLiteral("packages"), tr("Packages"),
              "qrc:/src/packages/PackagesPanel.qml",
              {{"packagesModel", _packagesModel}},
              besidePanel(kLogPanel, DockArea::Center));
  auto *partsModel = new PhPartsModel(this);
  DockPanel *partsPanel = createPanel(QStringLiteral("parts"), tr("Parts"),
                                      "qrc:/src/partlibrary/PartsPanel.qml",
                                      {{"partsModel", partsModel}},
                                      besidePanel(kLogPanel, DockArea::Center));
  partsModel->follow(partsPanel->widget());
  connect(partsModel, &PhPartsModel::added, _assetModel, [this](QString path) {
    _assetModel->refresh();
    _assetModel->selectByPath(path);
  });
  connect(_outlinerModel, &PhOutlinerModel::partOffered, this,
          [this, partsModel](const QString &prefab, const QString &name) {
            partsModel->save(prefab, name, this);
          });
  auto *onlineAssetsModel = new PhOnlineAssetsModel(this);
  DockPanel *onlineAssetsPanel =
      createPanel(QStringLiteral("onlineAssets"), tr("Online Assets"),
                  "qrc:/src/onlineassets/OnlineAssetsPanel.qml",
                  {{"onlineAssetsModel", onlineAssetsModel}},
                  besidePanel(kLogPanel, DockArea::Center));
  onlineAssetsModel->follow(onlineAssetsPanel->widget());
  connect(onlineAssetsModel, &PhOnlineAssetsModel::added, _assetModel,
          [this](QString path) {
            _assetModel->refresh();
            _assetModel->selectByPath(path);
          });
  connect(onlineAssetsModel, &PhOnlineAssetsModel::shown, _assetModel,
          [this](const QString &path) {
            _dockManager->openPanel(kAssetsPanel);
            _assetModel->selectByPath(path);
          });
  createPanel(QStringLiteral("sceneFlow"), tr("Scene Flow"),
              "qrc:/src/sceneflow/SceneFlowPanel.qml",
              {{"sceneFlowModel", _sceneFlowModel}},
              besidePanel(kLogPanel, DockArea::Center));
  DockPanel *performancePanel =
      createPanel(QStringLiteral("performance"), tr("Performance"),
                  "qrc:/src/performance/PerformancePanel.qml",
                  {{"performanceModel", _performanceModel}},
                  besidePanel(kLogPanel, DockArea::Center));
  _performanceModel->follow(performancePanel->widget());
  auto *showGroupModel = new PhShowGroupModel(this);
  DockPanel *showGroupPanel =
      createPanel(QStringLiteral("showGroup"), tr("Show Group"),
                  "qrc:/src/showgroup/ShowGroupPanel.qml",
                  {{"showGroupModel", showGroupModel}},
                  besidePanel(kLogPanel, DockArea::Center));
  showGroupModel->follow(showGroupPanel->widget());

  // Script files edited outside the editor. A second is well under the
  // "did it take?" threshold and costs a stat per watched file.
  auto *scriptReloadTimer = new QTimer(this);
  scriptReloadTimer->setInterval(1000);
  connect(scriptReloadTimer, &QTimer::timeout, this,
          &PhMainWindow::pollScriptReloads);
  scriptReloadTimer->start();

  _agentModel = new PhAgentModel(_selection, this);
  DockPanel *agentPanel = createPanel(
      QStringLiteral("agent"), tr("Agent"), "qrc:/src/agent/AgentPanel.qml",
      {{"agentModel", _agentModel}}, besidePanel(kLogPanel, DockArea::Center));
  // Files and assets are attached by dropping them on the conversation; a
  // QQuickWidget delivers no drag to its scene until it takes them itself.
  if (auto *qw = qobject_cast<QQuickWidget *>(agentPanel->widget()))
    qw->setAcceptDrops(true);

  // Shown, not kept: it is there exactly while no document is, so closing it
  // is left to that (syncStartPanel).
  auto *startContent = createQuickWidget();
  startContent->setSource(
      QUrl(QStringLiteral("qrc:/src/workbench/StartPanel.qml")));
  if (startContent->status() == QQuickWidget::Error)
    for (const auto &e : startContent->errors())
      fprintf(stderr, "[QML:Start] %s\n", qPrintable(e.toString()));
  DockPanel *startPanel =
      _dockManager->registerPanel(kStartPanel, startContent, tr("Start"));
  startPanel->setDefaultPlacement(besidePanel(kLogPanel, DockArea::Top, 0.75));
  startPanel->setFeatures(
      QFlexDock::AllDockFeatures &
      ~QFlexDock::DockFeatures(QFlexDock::DockFeature::Closable));
  applyPanelIcon(startPanel, QStringLiteral("home"));

  // The default arrangement is every panel at its default placement: the
  // log and the tabs beside it in the middle, docked first so that the
  // outliner and the properties go along either side of it, and the Start
  // page where the documents go.
  _workspace->addPanel(kLogPanel);
  _dockManager->openPanels(_panelIds);
  _dockManager->openPanel(kStartPanel);
  // Tabbing raises the last added panel; the log is the everyday tab there.
  _dockManager->raisePanel(kLogPanel);

  setupWindowMenu();
  setupHelpMenu();

  _dockWorkbenches->setDefaultArrangement();

  // The session keeps the arrangement as it changes: a tab brought to the
  // front and a split handle let go of are layout changes too.
  connect(_dockManager, &QFlexDock::DockManager::layoutChanged, this,
          &PhMainWindow::schedulePersist);
  connect(_dockManager, &QFlexDock::DockManager::layoutChanged, this,
          &PhMainWindow::scheduleStartPanelSync);

  // Dock layouts are saved relative to the window, so restore its geometry
  // before any layout state gets applied.
  if (const auto *ui = phUiState())
    restoreGeometry(
        QByteArray::fromBase64(QByteArray::fromStdString(ui->windowGeometry)));

  const auto recent = PhEditor::engine().recentProjects();
  const QString lastProject =
      recent.empty() ? QString() : QString::fromStdString(recent.front().root);
  // How the editor comes up: as the command line says, or else as the project
  // opened at launch says (PhStartupSettings) -- which is only known once it
  // has loaded, so until then the window is not shown at all (showAtLaunch).
  // Shown first and hidden after, it flashed up on a machine meant to start
  // straight into the tray.
  const QStringList arguments = QApplication::arguments();
  if (arguments.contains(QStringLiteral("--tray")))
    _launchMode = PhStartupMode::Tray;
  else if (arguments.contains(QStringLiteral("--editor")))
    _launchMode = PhStartupMode::Editor;
  // A show started in the tray has to run its project whatever this person
  // likes to start with.
  const auto *launch = PhSettingsServer::section<PhEditorLaunchSettings>();
  const bool openLast = _launchMode == PhStartupMode::Tray ||
                        (launch && launch->open == PhEditorLaunch::LastProject);
  if (openLast && !recent.empty() && recent.front().exists) {
    _startupModePending = !_launchMode.has_value();
    _launchProjectPending = true;
    loadProject(lastProject);
  } else {
    putPanelsAway();
  }

  // Put away, each panel waits to draw again, and the new state has more wait.
  endWaitsOfHiddenPanels();
  refreshEditorState();
  endWaitsOfHiddenPanels();

  // Host the MCP server so external AI tools can drive the editor: as the
  // settings say (they apply again when edited), calls on the engine's thread.
  PhEditor::engine().getSubsystem<PhMcpServer>().serveFor(PhMcpHost::Editor);

  // PhEditor attaches this window as host after construction, once the dock
  // manager exists and plugin-contributed panels can be realized.
}

void PhMainWindow::realizePanel(const PhPanelDescriptor &desc) {
  if (!_dockManager)
    return;

  const QString id = pluginPanelId(desc);
  if (_dockManager->hasPanel(id))
    return;

  // A tab among the panels on that side, or among the documents.
  QFlexDock::DockPlacement placement;
  switch (desc.area) {
  case PhPanelDescriptor::Area::Left:
    placement = besidePanel(kOutlinerPanel, DockArea::Center);
    break;
  case PhPanelDescriptor::Area::Bottom:
    placement = besidePanel(kLogPanel, DockArea::Center);
    break;
  case PhPanelDescriptor::Area::Center:
    placement = documentPlacement({});
    break;
  case PhPanelDescriptor::Area::Right:
  default:
    placement = besidePanel(kPropertiesPanel, DockArea::Center);
    break;
  }
  DockPanel *panel =
      createPanel(id, desc.title, desc.qmlUrl, desc.contextObjects, placement);
  applyPanelIcon(panel,
                 desc.icon.isEmpty() ? panelIconName(desc.title) : desc.icon);
  // (A layout restored before the plugin arrived may have kept the panel's
  // place, and registering it put it there.) Not without a project: it
  // comes out with the others when one opens.
  if (!panel->isOpen() && !_workspace->panels().isEmpty())
    _dockManager->openPanels({id});
}

void PhMainWindow::realizeWorkbench(const PhWorkbenchDescriptor &desc) {
  if (!_workbenches || desc.id.isEmpty())
    return;
  auto *qw = createQuickWidget();
  for (const auto &[name, obj] : desc.contextObjects)
    qw->rootContext()->setContextProperty(name, obj);
  qw->setSource(QUrl(desc.qmlUrl));
  if (qw->status() == QQuickWidget::Error)
    for (const auto &e : qw->errors())
      PH_LOG_ERROR("Workbench '{}': {}", desc.title.toStdString(),
                   e.toString().toStdString());
  if (!_workbenches->add(
          {desc.id, desc.title,
           desc.icon.isEmpty() ? QStringLiteral("window") : desc.icon,
           desc.needsProject, qw})) {
    PH_LOG_WARN("Workbench '{}' is there already", desc.id.toStdString());
    delete qw;
  }
}

void PhMainWindow::removePanel(const PhPanelDescriptor &desc) {
  if (!_dockManager)
    return;
  const QString id = pluginPanelId(desc);
  if (!_dockManager->hasPanel(id))
    return;
  if (const QFlexDock::DockResult gone = _dockManager->unregisterPanel(id);
      !gone) {
    PH_LOG_WARN("Panel '{}' was not removed: {}", desc.title.toStdString(),
                gone.message().toStdString());
    return;
  }
  _panelIds.removeAll(id);
  dropContextObjects(desc.contextObjects);
}

void PhMainWindow::removeWorkbench(const PhWorkbenchDescriptor &desc) {
  if (!_workbenches)
    return;
  // Back to the panels, not to whichever workbench is above it.
  if (_workbenches->current() == desc.id)
    _workbenches->setCurrent(_dockWorkbenches->current());
  _workbenches->remove(desc.id);
  dropContextObjects(desc.contextObjects);
}

void PhMainWindow::dropContextObjects(
    const QList<QPair<QString, QObject *>> &objects) {
  // The context they are in is every panel's, and stays.
  if (_qmlEngine)
    for (const auto &[name, object] : objects)
      _qmlEngine->rootContext()->setContextProperty(
          name, static_cast<QObject *>(nullptr));
}

PhMainWindow::~PhMainWindow() {
  PhEditor::engine().projectClosing().disconnect(_projectClosingCallback);
  PhEditor::engine().projectOpened().disconnect(_projectOpenedCallback);
  if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>())
    plugins->changed().disconnect(_pluginsChangedCallback);
  if (auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>())
    scripting->built().disconnect(_scriptsBuiltCallback);
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->changed().disconnect(_settingsChangedCallback);
  if (auto *ss = PhEditor::engine().findSubsystem<PhSceneServer>()) {
    ss->opened().disconnect(_sceneOpenedCallback);
    ss->modifiedChanged().disconnect(_sceneModifiedCallback);
    ss->stateChanged().disconnect(_sceneStateCallback);
  }
  if (auto *ns = PhEditor::engine().findSubsystem<PhNetworkServer>())
    ns->openUrlRequested().disconnect(_openUrlCallback);
  if (auto *as = PhEditor::engine().findSubsystem<PhAssetServer>()) {
    as->modifiedChanged().disconnect(_assetModifiedCallback);
    as->changed().disconnect(_assetChangedCallback);
  }

  // Stop the MCP server first so no HTTP worker is blocked waiting on the GUI
  // thread while we tear the window down.
  if (auto *mcp = PhEditor::engine().findSubsystem<PhMcpServer>())
    mcp->stop();

  // Nothing the teardown does to the panels is an arrangement to keep.
  _suspendScenePersist = true;

  // Explicitly destroy the dock manager (and with it the panels' QQuickWidgets
  // and their QML engines) before the model objects are destroyed.  Without
  // this, Qt's LIFO child-deletion order can leave QML bindings alive when the
  // models are freed, causing a SIGSEGV inside QQmlBinding::update via
  // QObject::~QObject notifications.
  delete _dockManager;
  _dockManager = nullptr;
  delete _statusBar;
  _statusBar = nullptr;
}

void PhMainWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  _everShown = true;
}

void PhMainWindow::closeEvent(QCloseEvent *event) {
  if (PhEditor::engine().getSubsystem<PhMovieRenderServer>().isRendering() &&
      QMessageBox::question(this, tr("Render Movie"),
                            tr("A movie is still being rendered. Stop it "
                               "there and quit?"),
                            QMessageBox::Yes | QMessageBox::Cancel,
                            QMessageBox::Cancel) != QMessageBox::Yes) {
    event->ignore();
    return;
  }
  if (!confirmUnsavedChanges(tr("Save the changes before quitting?"))) {
    event->ignore();
    return;
  }
  saveSession();
  QMainWindow::closeEvent(event);
  // Closing this window is quitting, said outright: Qt's quit-on-last-window
  // does not fire while the tray icon is up on KDE, whose KStatusNotifierItem
  // holds a QEventLoopLocker. Queued, so this close finishes first.
  if (event->isAccepted())
    QMetaObject::invokeMethod(qApp, &QCoreApplication::quit,
                              Qt::QueuedConnection);
}

void PhMainWindow::saveSession() {
  persistOpenScenes();
  if (auto *ui = phUiState())
    ui->windowGeometry = saveGeometry().toBase64().toStdString();
  phFlushUiState();
}

void PhMainWindow::quitWithoutAsking() {
  auto &engine = PhEditor::engine();
  const auto modified =
      engine.getSubsystem<PhAssetServer>().modifiedAssets().size() +
      engine.getSubsystem<PhSceneServer>().modifiedScenes().size();
  if (modified > 0)
    PH_LOG_WARN("Quitting on a signal; {} unsaved file(s) left as they were "
                "last saved",
                modified);
  saveSession();
  // Not quit(): that closes the windows first, and closing this one asks.
  QMetaObject::invokeMethod(
      qApp, [] { QCoreApplication::exit(0); }, Qt::QueuedConnection);
}

PhTheme *PhMainWindow::theme() const { return PhEditor::instance().theme(); }

void PhMainWindow::setupStatusBar(QWidget *centre) {
  // With the bar: the menus are made after it.
  _actStatusBar = new QAction(tr("&Status Bar"), this);
  _actStatusBar->setCheckable(true);
  connect(_actStatusBar, &QAction::triggered, this, [](bool on) {
    auto *settings = PhSettingsServer::section<PhStatusBarSettings>();
    if (!settings)
      return;
    settings->visible = on;
    auto &server = PhEditor::engine().getSubsystem<PhSettingsServer>();
    server.notifyChanged(PhTypeRegistry::getType<PhStatusBarSettings>(),
                         "visible");
    server.saveScope(PhSettingsScope::User);
  });

  _statusBar = createQuickWidget();
  _statusBar->rootContext()->setContextProperty("statusBarModel",
                                                _statusBarModel);
  _statusBar->setSource(QUrl("qrc:/src/statusbar/StatusBar.qml"));
  if (_statusBar->status() == QQuickWidget::Error)
    for (const auto &e : _statusBar->errors())
      fprintf(stderr, "[QML:Status Bar] %s\n", qPrintable(e.toString()));
  centre->layout()->addWidget(_statusBar);
  connect(_statusBarModel, &PhStatusBarModel::panelRequested, this,
          [this](const QString &id) {
            // Nothing to show it in without a project.
            if (_workbenches->setCurrent(_dockWorkbenches->current()))
              _dockManager->activatePanel(id);
          });
  syncStatusBar();
}

void PhMainWindow::syncStatusBar() {
  const auto *settings = PhSettingsServer::section<PhStatusBarSettings>();
  const bool visible = !settings || settings->visible;
  _actStatusBar->setChecked(visible);
  if (_statusBar)
    _statusBar->setVisible(visible);
  _statusBarModel->setActive(visible);
}

void PhMainWindow::applyDockTheme() {
  if (!_dockManager || !theme())
    return;
  if (_statusBar)
    _statusBar->setFixedHeight(
        theme()->metric(QStringLiteral("rowHeight"), 20) + 4);

  QFlexDock::DockTheme dockTheme = _dockManager->theme();
  // No close button on the tabs themselves, which keeps them one width; the
  // header's closes the tab in front, and a middle click closes any.
  dockTheme.tabCloseButtons = false;
  dockTheme.titleButtons = QFlexDock::DockTitleButton::Menu |
                           QFlexDock::DockTitleButton::Float |
                           QFlexDock::DockTitleButton::Close;
  // The gap between two panels is the handle between them. Each panel keeps a
  // pixel of its own around it for its outline, on both sides of the gap and
  // towards the window's edge alike.
  const int padding = theme()->metric(QStringLiteral("panel.padding"), 4);
  dockTheme.splitHandleWidth = qMax(2, 2 * padding - 2);
  // A floating window keeps the same room around its panels as this one, and
  // has round corners around theirs (the style sheet draws them; these are
  // what makes room for them, in the windows floated from now on).
  const int margin = theme()->dockWindowMargin();
  dockTheme.floatingBorderWidth = margin;
  dockTheme.floatingCornerRadius = theme()->dockWindowRadius();
  // A drag is aimed at buttons: they are what tells joining a group's tabs
  // from docking beside it.
  dockTheme.overlay.guide = QFlexDock::DockGuide::Buttons;
  _dockManager->setTheme(dockTheme);
  _workbenches->setContentMargin(margin);

  // (The colours are not set here: the docking follows the application's
  // palette and style sheet, which PhTheme::applyToApplication puts in place.)

  for (DockPanel *panel : _dockManager->panels())
    applyPanelIcon(panel, panelIconName(panel));
  updateLogPanelBadge();
}

void PhMainWindow::updateLogPanelBadge() {
  if (!_logPanel)
    return;
  applyPanelIcon(_logPanel, panelIconName(_logPanel));
  _logPanel->setToolTip(
      _unseenLogErrors > 0 ? tr("%n unread error(s)", nullptr, _unseenLogErrors)
                           : QString());
  if (_unseenLogErrors == 0)
    return;

  QPixmap pixmap = _logPanel->icon().pixmap(QSize(32, 32));
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(theme() ? theme()->color(QStringLiteral("error"))
                           : QColor(0xf4, 0x47, 0x47));
  const qreal radius = pixmap.width() * 0.2;
  painter.drawEllipse(QPointF(pixmap.width() - radius, radius), radius, radius);
  painter.end();
  _logPanel->setIcon(QIcon(pixmap));
}

void PhMainWindow::activateSceneForId(const std::string &sceneId) {
  if (sceneId.empty())
    return;
  for (auto &[path, entry] : _sceneEntries)
    if (sceneIdForPath(path) == sceneId) {
      openSceneAsset(path); // brings the open scene's tab to the front
      return;
    }
}

std::string PhMainWindow::sceneIdForPath(const QString &assetPath) const {
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  std::string sceneId = ss.getSceneId(assetPath.toStdString());
  if (!sceneId.empty())
    return sceneId;
  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end())
    return it->second.sceneId;
  return {};
}

std::shared_ptr<PhSceneRuntime>
PhMainWindow::runtimeForPath(const QString &assetPath) const {
  return PhEditor::engine().getSubsystem<PhSceneServer>().findRuntimeForSceneId(
      sceneIdForPath(assetPath));
  return nullptr;
}

void PhMainWindow::openAssetEditor(const QString &assetPath,
                                   const QString &surface) {
  // A Graph is edited in the graph editor, as a Graph Scene is
  // (PhMeta::EditedIn).
  if (surface == QLatin1String("graph")) {
    requestSceneOpen(assetPath);
    return;
  }
  if (surface == QLatin1String("pianoRoll")) {
    if (_pianoRollModel->showAsset(assetPath))
      _dockManager->openPanel(kPianoRollPanel);
    return;
  }
  if (surface == QLatin1String("timeline")) {
    _timelineModel->showAsset(phResolveAssetResource(assetPath));
    _dockManager->openPanel(kTimelinePanel);
    return;
  }
  if (surface == QLatin1String("cueGrid")) {
    if (_cueGridModel->showAsset(assetPath))
      _dockManager->openPanel(kCueGridPanel);
    return;
  }
  // Text and script share one surface: a script is a text document that also
  // knows a language.
  if (surface != QLatin1String("text") && surface != QLatin1String("script"))
    return;

  // A configured external editor wins: someone who set one wants it for every
  // script, not only when they remember to ask.
  if (openInExternalEditor(assetPath))
    return;

  // Already open → just raise it.
  if (auto it = _textEntries.find(assetPath); it != _textEntries.end()) {
    _dockManager->activatePanel(it->second.panel->id());
    return;
  }

  auto *model = new PhTextEditorModel(this);
  if (!model->open(assetPath)) {
    delete model;
    return;
  }
  attachLanguageServer(*model);

  // Isolated: `textEditorModel` belongs to this one document, and a shared
  // engine means a shared root context -- publishing a second document would
  // overwrite the first, leaving every open editor showing the last one's
  // language and text.
  auto *qw = createQuickWidget(/*isolated*/ true);
  qw->rootContext()->setContextProperty("textEditorModel", model);
  qw->setSource(QUrl("qrc:/src/script/TextEditorPanel.qml"));
  if (qw->status() == QQuickWidget::Error)
    for (const auto &e : qw->errors())
      fprintf(stderr, "[QML:TextEditor] %s\n", qPrintable(e.toString()));

  showTextDocument(assetPath, kTextPanelPrefix + assetPath, model, qw);
}

void PhMainWindow::showTextDocument(const QString &key, const QString &panelId,
                                    PhTextEditorModel *model,
                                    QQuickWidget *content) {
  DockPanel *panel = createDocumentPanel(panelId, model->title(), {}, content);
  // Unsaved changes show on the tab, and are asked about before it closes.
  panel->setDirty(model->dirty());
  connect(model, &PhTextEditorModel::dirtyChanged, panel, [this, panel, model] {
    panel->setDirty(model->dirty());
    refreshWindowModified();
  });
  connect(panel, &DockPanel::closeRequested, this,
          [this, key] { closeTextDocument(key); });
  _textEntries.emplace(key, TextEntry{model, panel});
  showDocumentPanel(panel);
}

// A text document is done with when its tab is closed: the panel goes with
// the model, so opening the file again starts from the file.
void PhMainWindow::closeTextDocument(const QString &key) {
  auto it = _textEntries.find(key);
  if (it == _textEntries.end())
    return;
  DockPanel *panel = it->second.panel;
  PhTextEditorModel *model = it->second.model;

  // What is typed reaches the model when it is saved or run. Handed over now,
  // so that it is what gets asked about.
  if (auto *qw = qobject_cast<QQuickWidget *>(panel->widget()))
    if (auto *root = qw->rootObject())
      QMetaObject::invokeMethod(root, "commit");
  if (model->dirty()) {
    _dockManager->activatePanel(panel->id());
    const auto answer = QMessageBox::question(
        this, tr("Close Document"),
        tr("Save the changes to \"%1\"?").arg(model->title()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    // (The question ran an event loop: the document may be gone by now.)
    it = _textEntries.find(key);
    if (it == _textEntries.end() || it->second.model != model)
      return;
    if (answer == QMessageBox::Cancel)
      return;
    if (answer == QMessageBox::Save && !model->save())
      return;
    if (answer == QMessageBox::Discard)
      model->reloadFromDisk();
  }

  const QString id = panel->id();
  model->deleteLater();
  _textEntries.erase(it);
  _dockManager->unregisterPanel(
      id, QFlexDock::DockManager::PlacementMemory::Forget);
}

void PhMainWindow::requestSceneOpen(const QString &assetPath) {
  if (_sceneEntries.count(assetPath)) {
    openSceneAsset(assetPath);
    return;
  }
  PhEditor::engine().getSubsystem<PhSceneServer>().openSceneAssetInBackground(
      assetPath.toStdString());
}

void PhMainWindow::openSceneAsset(const QString &assetPath) {
  // Already open → the document the centre is about, its tab in front,
  // without taking the keyboard from whoever asked (a selection in the
  // outliner brings its scene up this way).
  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end()) {
    const QString panelId = it->second.panel->id();
    _dockManager->raisePanel(panelId);
    setCurrentDocument(panelId);
    return;
  }

  auto &engine = PhEditor::engine();
  auto &as = engine.getSubsystem<PhAssetServer>();
  auto &ss = engine.getSubsystem<PhSceneServer>();

  const PhAsset *asset = as.findByPath(assetPath.toStdString());
  if (!asset) {
    PH_LOG_WARN("No scene asset at '{}' to open", assetPath.toStdString());
    return;
  }
  _openingScene = true;
  const std::string sceneId = ss.openSceneAsset(assetPath.toStdString());
  _openingScene = false;
  std::shared_ptr<PhSceneRuntime> sceneRuntime =
      ss.findRuntimeForSceneId(sceneId);
  if (!sceneRuntime)
    return;
  // Runs on the calling thread until the threading policy is applied below,
  // so the editor's setup lands before the first frame.
  const PhSceneLifecycleSnapshot opened = sceneRuntime->lifecycleSnapshot();

  const QString sceneName = QFileInfo(assetPath).completeBaseName();
  // A saved layout knows the scene's tab by the asset's id, which a rename
  // leaves alone.
  const QString panelId = kScenePanelPrefix + QString::fromStdString(asset->id);

  // --- SceneComposite path ---
  if (opened.sceneType == PhScene::SceneType::SceneComposite) {
    const auto *saved = savedViewFor(assetPath);
    sceneRuntime->runTaskSync([saved, sceneRuntime](PhScene &taskScene) {
      auto &scene = static_cast<PhSceneComposite &>(taskScene);
      // A fresh scene (no file, or a file with no canvas) needs at least one
      // canvas to host content. It is how the scene opens, not an edit: a new
      // scene is not unsaved before anything is done to it.
      if (scene.canvases().empty()) {
        auto canvasNode = std::make_unique<PhLayer>("Canvas");
        canvasNode->setSize({1920.0f, 1080.0f});
        canvasNode->addComponent(std::make_shared<PhCanvasLayerComponent>());
        scene.rootLayer()->addChild(std::move(canvasNode));
        sceneRuntime->markSaved();
      }
      // Restore the saved canvas pan/zoom before the view first lays out: the
      // view only auto-fits a default (zoom 1, offset 0) view, so a restored
      // non-default value is preserved.
      if (saved && saved->kind == "composite") {
        scene.setViewOffset(saved->offset[0], saved->offset[1]);
        scene.setViewZoom(saved->zoom);
        if (saved->fitted)
          scene.fitView();
      }
    });
    applySceneThreadingPolicy(sceneRuntime);
    // Restore the saved running state (persisted via autoStart on save).
    if (opened.autoStart)
      sceneRuntime->start();

    auto *qw = createQuickWidget();
    qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
    qw->setSource(QUrl("qrc:/src/viewport/ViewportPanelComposite.qml"));
    DockPanel *panel = createScenePanel(panelId, sceneName, "square", qw);

    SceneEntry entry;
    entry.sceneId = sceneId;
    entry.sceneType = opened.sceneType;
    entry.panel = panel;
    _sceneEntries.emplace(assetPath, std::move(entry));
    noteSceneOpened(assetPath);

    auto applyScene = [this, qw, sceneId, assetPath]() {
      if (auto *root = qw->rootObject())
        if (auto *view = root->findChild<PhSceneCompositeView *>()) {
          view->setRuntime(runtimeForPath(assetPath));
          view->setSceneId(sceneId);
          view->setSelectionModel(_selection);
          // Persist (coalesced) whenever the user pans/zooms this canvas.
          connect(view, &PhSceneCompositeView::viewChanged, this,
                  &PhMainWindow::schedulePersist);
          if (auto it = _sceneEntries.find(assetPath);
              it != _sceneEntries.end()) {
            it->second.view = view;
            if (!_activeView)
              _activeView = view;
          }
        }
    };
    if (qw->rootObject())
      applyScene();
    else
      connect(qw, &QQuickWidget::statusChanged, this,
              [applyScene](QQuickWidget::Status s) {
                if (s == QQuickWidget::Ready)
                  applyScene();
              });

    showDocumentPanel(panel);
    persistOpenScenes();
    return;
  }

  // --- Scene2d path ---
  if (opened.sceneType == PhScene::SceneType::Scene2D) {
    const auto *saved = savedViewFor(assetPath);
    if (saved && saved->kind == "2d")
      sceneRuntime->runTaskSync([saved](PhScene &taskScene) {
        // Before the view first lays out: it only fits a view nobody moved.
        auto &scene = static_cast<PhScene2d &>(taskScene);
        scene.setViewCenter({saved->offset[0], saved->offset[1]});
        scene.setViewScale(saved->zoom);
        if (saved->fitted)
          scene.fitView();
      });
    applySceneThreadingPolicy(sceneRuntime);
    if (opened.autoStart)
      sceneRuntime->start();

    auto *qw = createQuickWidget();
    qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
    qw->setSource(QUrl("qrc:/src/viewport/ViewportPanel2d.qml"));
    DockPanel *panel =
        createScenePanel(panelId, sceneName, "square-rotated", qw);

    SceneEntry entry;
    entry.sceneId = sceneId;
    entry.sceneType = opened.sceneType;
    entry.panel = panel;
    _sceneEntries.emplace(assetPath, std::move(entry));
    noteSceneOpened(assetPath);

    auto applyScene = [this, qw, sceneId, assetPath]() {
      if (auto *root = qw->rootObject())
        if (auto *view = root->findChild<PhScene2dView *>()) {
          view->setRuntime(runtimeForPath(assetPath));
          view->setSceneId(sceneId);
          view->setSelectionModel(_selection);
          connect(view, &PhScene2dView::viewChanged, this,
                  &PhMainWindow::schedulePersist);
          if (auto it = _sceneEntries.find(assetPath);
              it != _sceneEntries.end()) {
            it->second.view = view;
            if (!_activeView)
              _activeView = view;
          }
        }
    };
    if (qw->rootObject())
      applyScene();
    else
      connect(qw, &QQuickWidget::statusChanged, this,
              [applyScene](QQuickWidget::Status s) {
                if (s == QQuickWidget::Ready)
                  applyScene();
              });

    showDocumentPanel(panel);
    persistOpenScenes();
    return;
  }

  // --- Graph scene path ---
  if (opened.sceneType == PhScene::SceneType::SceneGraph) {
    applySceneThreadingPolicy(sceneRuntime);

    // Isolated: `graphModel` is per graph panel, and a shared engine would
    // mean a shared root context.
    auto *qw = createQuickWidget(/*isolated*/ true);
    qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
    // Keyboard shortcuts (zoom, delete) need the widget to take focus.
    qw->setFocusPolicy(Qt::StrongFocus);

    auto *graphModel = new PhGraphModel(qw);
    graphModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
    graphModel->setSceneId(sceneId);
    graphModel->setSelectionModel(_selection);
    // A script node written from the graph's own menu is a new asset, and the
    // browser is not the panel that made it.
    connect(graphModel, &PhGraphModel::assetsChanged, this,
            [this]() { _assetModel->refresh(); });
    connect(graphModel, &PhGraphModel::graphOpenRequested, this,
            &PhMainWindow::requestSceneOpen);
    qw->rootContext()->setContextProperty("graphModel", graphModel);
    qw->rootContext()->setContextProperty("documentSceneId",
                                          QString::fromStdString(sceneId));
    qw->setSource(QUrl("qrc:/src/graph/GraphPanel.qml"));
    DockPanel *panel = createScenePanel(panelId, sceneName, "sitemap", qw);

    // Restore the saved node-graph pan/zoom once the QML is loaded by writing
    // the "world" layer's transform directly (these are plain mutable QML
    // properties, so the assignment sticks).
    auto restoreGraphView = [this, qw, assetPath]() {
      const auto *saved = savedViewFor(assetPath);
      if (!saved || saved->kind != "graph")
        return;
      if (auto *root = qw->rootObject())
        if (auto *world = root->findChild<QQuickItem *>("world")) {
          world->setProperty("x", saved->offset[0]);
          world->setProperty("y", saved->offset[1]);
          world->setProperty("scale", saved->zoom);
        }
    };
    if (qw->rootObject())
      restoreGraphView();
    else
      connect(qw, &QQuickWidget::statusChanged, this,
              [restoreGraphView](QQuickWidget::Status s) {
                if (s == QQuickWidget::Ready)
                  restoreGraphView();
              });

    SceneEntry entry;
    entry.sceneId = sceneId;
    entry.sceneType = PhScene::SceneType::SceneGraph;
    entry.panel = panel;
    _sceneEntries.emplace(assetPath, std::move(entry));
    noteSceneOpened(assetPath);

    showDocumentPanel(panel);

    // Restore the saved running state (persisted via autoStart on save).
    if (opened.autoStart)
      sceneRuntime->start();

    persistOpenScenes();
    return;
  }

  // --- Scene3d path ---
  // Resolve the editor camera view to bake into the camera node: the persisted
  // per-scene view if one exists, otherwise the default diagonal framing.
  PhVector3f camPos = defaultEditorCameraPosition();
  PhVector3f camTarget = kDefaultEditorCameraTarget;
  bool hasSavedCam = false;
  bool camOrthographic = false;
  PhViewQuality quality = PhViewQuality::Auto;
  if (const auto *saved = savedViewFor(assetPath);
      saved && saved->kind == "3d") {
    camPos =
        PhVector3f(saved->position[0], saved->position[1], saved->position[2]);
    camTarget =
        PhVector3f(saved->target[0], saved->target[1], saved->target[2]);
    camOrthographic = saved->orthographic;
    quality = saved->quality == "high"   ? PhViewQuality::High
              : saved->quality == "fast" ? PhViewQuality::Fast
                                         : PhViewQuality::Auto;
    hasSavedCam = true;
  }

  std::string cameraNodeId;
  sceneRuntime->runTaskSync([&cameraNodeId, camPos,
                             camTarget](PhScene &taskScene) {
    if (taskScene.sceneType() != PhScene::SceneType::Scene3D)
      return;
    auto *editorCameraNode = ensureSingleEditorCamera(
        static_cast<PhScene3d &>(taskScene), camPos, camTarget);
    ensureSingleEditorGrid(static_cast<PhScene3d &>(taskScene));
    cameraNodeId = editorCameraNode ? editorCameraNode->id() : std::string{};
  });
  applySceneThreadingPolicy(sceneRuntime);
  // Restore the saved running state (persisted via autoStart on save).
  if (opened.autoStart)
    sceneRuntime->start();

  auto *qw = createQuickWidget();
  qw->setSource(QUrl("qrc:/src/viewport/ViewportPanel3d.qml"));
  // Route touchpad pinch (native gesture) from the widget into the 3D view.
  qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
  DockPanel *panel = createScenePanel(panelId, sceneName, "cube", qw);

  SceneEntry entry;
  entry.sceneId = sceneId;
  entry.sceneType = PhScene::SceneType::Scene3D;
  entry.panel = panel;
  _sceneEntries.emplace(assetPath, std::move(entry));
  noteSceneOpened(assetPath);

  auto applyScene = [this, qw, sceneId, cameraNodeId, assetPath, camPos,
                     camTarget, hasSavedCam, camOrthographic, quality]() {
    if (auto *root = qw->rootObject())
      if (auto *view = root->findChild<PhScene3dView *>()) {
        view->setRuntime(runtimeForPath(assetPath));
        view->setSceneId(sceneId);
        view->setCameraNodeId(cameraNodeId);
        view->setSelectionModel(_selection);

        // The camera node is already framed at the saved view (baked in at
        // creation). Sync the controller's orbit pivot and the view's cached
        // state so orbiting resumes around the restored target and the next
        // persist keeps the value.
        if (hasSavedCam)
          view->applyCameraState(camPos, camTarget);
        // The projection is not baked into the camera node, so it has to be
        // pushed after setCameraNodeId (which resets the view to perspective
        // along with the freshly created camera).
        view->setOrthographic(camOrthographic);
        view->setQuality(static_cast<int>(quality));
        // Persist (coalesced) whenever the user moves this scene's camera.
        connect(view, &PhScene3dView::cameraStateChanged, this,
                &PhMainWindow::schedulePersist);
        connect(view, &PhScene3dView::projectionChanged, this,
                &PhMainWindow::schedulePersist);
        connect(view, &PhScene3dView::qualityChanged, this,
                &PhMainWindow::schedulePersist);

        if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end())
          it->second.view = view;
        _activeView = view;
      }
    // The camera preview is a second view onto the same scene, so it needs the
    // same runtime and the same selection. It has no camera of its own to set:
    // it follows whichever one is selected.
    if (auto *root = qw->rootObject())
      if (auto *preview = root->findChild<PhCameraPreview *>()) {
        preview->setRuntime(runtimeForPath(assetPath));
        preview->setSceneId(sceneId);
        preview->setSelectionModel(_selection);
      }
  };
  if (qw->rootObject())
    applyScene();
  else
    connect(qw, &QQuickWidget::statusChanged, this,
            [applyScene](QQuickWidget::Status s) {
              if (s == QQuickWidget::Ready)
                applyScene();
            });

  showDocumentPanel(panel);
  persistOpenScenes();
}

void PhMainWindow::onAssetRenamed(const QString &oldPath,
                                  const QString &newPath) {
  // Source-backed resources cache the asset's file name as their object name
  // (shown in reference fields / search). The asset id is stable across a
  // rename, so re-sync the loaded resource's name and refresh the Inspector.
  auto &engine = PhEditor::engine();
  auto &as = engine.getSubsystem<PhAssetServer>();
  auto &rs = engine.getSubsystem<PhResourceServer>();
  if (const PhAsset *asset = as.findByPath(newPath.toStdString()))
    if (auto res = rs.findById(asset->id))
      res->setName(asset->originalName);

  auto it = _sceneEntries.find(oldPath);
  if (it == _sceneEntries.end()) {
    _propertyModel->followAssetRename(oldPath, newPath);
    return;
  }

  const QString newSceneName = QFileInfo(newPath).completeBaseName();

  // The scene has followed its file already (PhSceneServer hears the
  // AssetServer's renames); the tab follows; its id is the asset's, which a
  // rename leaves alone.
  it->second.panel->setTitle(newSceneName);

  // Re-key the entry map.
  SceneEntry entry = std::move(it->second);
  _sceneEntries.erase(it);
  _sceneEntries.emplace(newPath, std::move(entry));
  if (auto renamed = _sceneEntries.find(newPath);
      renamed != _sceneEntries.end())
    if (auto *qw =
            qobject_cast<QQuickWidget *>(renamed->second.panel->widget()))
      if (auto *root = qw->rootObject())
        // Every view in the panel is looking at the scene that moved, the
        // camera preview as much as the main one.
        for (auto *view : root->findChildren<PhSceneView *>())
          view->setRuntime(runtimeForPath(newPath));

  // Substitute in place in the open-order list so the scene keeps its slot.
  if (int i = _sceneOpenOrder.indexOf(oldPath); i >= 0)
    _sceneOpenOrder[i] = newPath;
  else
    _sceneOpenOrder.push_back(newPath);

  // Re-key the persisted editor view (keyed by asset path) so it follows the
  // rename.
  const std::string oldKey = oldPath.toStdString();
  for (auto &v : _session.scenes.views)
    if (v.scene == oldKey) {
      v.scene = newPath.toStdString();
      break;
    }

  // Follow the rename in the outliner's active scene and rebuild the tree.
  // A plain refresh() is a no-op here: its dirty check keys on scene/object
  // pointers (unchanged by a rename), so force a full rebuild to pick up the
  // new scene name stored per item.
  if (_outlinerModel->activeSceneName() == oldPath)
    _outlinerModel->setActiveSceneName(newPath);
  // Re-prefix expansion keys (they embed the old path), then full-reset the
  // tree. A reset (not an incremental rebuild) is required here: renaming frees
  // and recreates the scene's items, and the incremental path would leave the
  // view with stale Item pointers in cached indexes (use-after-free on click).
  _outlinerModel->renameSceneKeys(oldPath, newPath);
  _outlinerModel->resetTree();

  // The scene's own name and the breadcrumb of a node in it.
  _propertyModel->followAssetRename(oldPath, newPath);

  persistOpenScenes();
}

void PhMainWindow::closeSceneByPath(const QString &assetPath) {
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();

  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end()) {
    const std::string closingSceneId = sceneIdForPath(assetPath);

    // Snapshot the editor view before teardown — clearScene() below resets the
    // view's cached state and the QML world item goes away, and the entry is
    // erased before persisting.
    captureSceneViewState(assetPath);

    if (auto *qw = qobject_cast<QQuickWidget *>(it->second.panel->widget())) {
      if (auto *root = qw->rootObject())
        for (auto *view : root->findChildren<PhSceneView *>())
          view->clearScene();
      // Graph panels keep a PhGraphModel bound to this scene id; clear it
      // before unregistering so queued refreshes do not resolve a closing
      // scene.
      if (auto *graphModel = qw->findChild<PhGraphModel *>())
        graphModel->setSceneId({});
    }

    // Drop model references while the scene is still registered; refresh paths
    // resolve through sceneId and should not survive the unregister below.
    _selection->clearForSceneId(closingSceneId);
    if (_propertyModel->isInspectingSceneId(closingSceneId)) {
      _propertyModel->setSceneId({});
    }
    if (_activeView == it->second.view)
      _activeView = nullptr;

    ss.unregisterScene(assetPath.toStdString());

    // A closed scene is a scene that is gone, so its panel goes too, content
    // and all: opening the asset again makes a new one.
    const QString panelId = it->second.panel->id();
    _sceneEntries.erase(it);
    _sceneOpenOrder.removeAll(assetPath);
    _dockManager->unregisterPanel(
        panelId, QFlexDock::DockManager::PlacementMemory::Forget);
  }

  // Rebuild now that the scene registration is gone so no stale id/directory
  // entry survives into the next data() query.
  _outlinerModel->rebuild();

  persistOpenScenes();
}

void PhMainWindow::revealSceneNode(const QString &nodeId,
                                   const QString &sceneId) {
  if (!_selection || nodeId.isEmpty())
    return;
  _selection->requestFocus(PhSelectionModel::Kind::Node, nodeId.toStdString(),
                           sceneId.toStdString());
}

void PhMainWindow::revealAsset(const QString &assetPath) {
  if (!hasAssetRow(assetPath))
    return;
  // Both halves of "go to it": the row is selected where it lives, and the
  // asset is opened the way double-clicking it in the browser would -- which
  // for a script is its text.
  _assetModel->revealPath(assetPath);
  _assetModel->openOrActivatePath(assetPath);
}

void PhMainWindow::openAsset(const QString &assetPath) {
  if (hasAssetRow(assetPath))
    _assetModel->openOrActivatePath(assetPath);
}

bool PhMainWindow::hasAssetRow(const QString &assetPath) {
  if (!_assetModel || assetPath.isEmpty())
    return false;
  // One just made from elsewhere (a property's New ...) has no row yet.
  if (!_assetModel->hasPath(assetPath))
    _assetModel->refresh();
  if (!_assetModel->hasPath(assetPath)) {
    PH_LOG_WARN("Cannot show '{}': the asset browser has no row for it",
                assetPath.toStdString());
    return false;
  }
  return true;
}

void PhMainWindow::moveSceneInOrder(const QString &sourcePath,
                                    const QString &targetPath, bool after) {
  int from = _sceneOpenOrder.indexOf(sourcePath);
  int to = _sceneOpenOrder.indexOf(targetPath);
  if (from < 0 || to < 0 || from == to)
    return;
  _sceneOpenOrder.removeAt(from);
  to = _sceneOpenOrder.indexOf(targetPath); // re-find after the removal
  _sceneOpenOrder.insert(after ? to + 1 : to, sourcePath);
  // sceneTabOrder() now reports the new order; rebuild to reorder the rows.
  _outlinerModel->rebuild();
  persistOpenScenes();
}

QString PhMainWindow::scenePathFor(const DockPanel *panel) const {
  if (panel)
    for (const auto &[path, entry] : _sceneEntries)
      if (entry.panel == panel)
        return path;
  return {};
}

DockPanel *PhMainWindow::currentDocument() const {
  for (const QString &id : _documentHistory) {
    DockPanel *panel = _dockManager->panel(id);
    if (!panel || !panel->isOpen())
      continue;
    const QString front = _dockManager->currentPanel(id);
    if (front == id || !_documentHistory.contains(front))
      return panel;
  }
  return nullptr;
}

void PhMainWindow::setCurrentDocument(const QString &panelId) {
  // (Not a document: a tool panel, which leaves the current one as it is.)
  if (_documentHistory.removeAll(panelId) == 0)
    return;
  _documentHistory.prepend(panelId);
  syncActiveScene();
}

void PhMainWindow::syncActiveScene() {
  setActiveScene(scenePathFor(currentDocument()));
}

void PhMainWindow::setActiveScene(const QString &assetPath) {
  auto it = _sceneEntries.find(assetPath);
  const bool known = it != _sceneEntries.end();
  if (known) {
    SceneEntry &entry = it->second;
    if (!entry.view)
      if (auto *qw = qobject_cast<QQuickWidget *>(entry.panel->widget()))
        if (auto *root = qw->rootObject())
          entry.view = root->findChild<PhSceneView *>(kSceneViewObjectName);
    _activeView = entry.view;
  }
  // Only a change of scene resets what the outliner and the properties show:
  // they may be on a node of this scene, or on an asset.
  const QString active = known ? assetPath : QString();
  if (_outlinerModel->activeSceneName() == active)
    return;

  const std::string sceneId = known ? sceneIdForPath(assetPath) : std::string();
  _statusBarModel->setSceneId(sceneId);
  _performanceModel->setSceneId(sceneId);
  if (!known) {
    _outlinerModel->setActiveSceneName({});
    _propertyModel->setSceneId({});
    _activeView = nullptr;
    return;
  }
  _outlinerModel->setActiveSceneName(assetPath);
  _outlinerModel->refresh();
  _propertyModel->setSceneId(sceneIdForPath(assetPath));
  // Track the active scene (debounced: serializing the layout and writing it
  // shouldn't run on every tab switch).
  schedulePersist();
}

void PhMainWindow::clearAllScenes() {
  // Every layout change below would be persisted; suppress that so switching
  // projects doesn't overwrite the outgoing project's session.
  _suspendScenePersist = true;

  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  const auto forget = QFlexDock::DockManager::PlacementMemory::Forget;

  // Move entries out first: unregistering a panel reports it closed, which
  // finds nothing left to tear down here.
  auto entries = std::move(_sceneEntries);
  _sceneEntries.clear();

  _selection->clear();
  _propertyModel->setSceneId({});
  _activeView = nullptr;

  for (auto &[path, entry] : entries) {
    if (auto *qw = qobject_cast<QQuickWidget *>(entry.panel->widget())) {
      if (auto *root = qw->rootObject())
        for (auto *view : root->findChildren<PhSceneView *>())
          view->clearScene();
      if (auto *graphModel = qw->findChild<PhGraphModel *>())
        graphModel->setSceneId({});
    }
    ss.unregisterScene(path.toStdString());
    // Gone with its place: the next project's layout has no use for it.
    _dockManager->unregisterPanel(entry.panel->id(), forget);
  }
  // Text documents are tabs in the same area and hold resources of the project
  // being closed, so they go with the scenes rather than outliving them.
  auto textEntries = std::move(_textEntries);
  _textEntries.clear();
  for (auto &[path, entry] : textEntries) {
    if (entry.model)
      entry.model->deleteLater();
    _dockManager->unregisterPanel(entry.panel->id(), forget);
  }

  _outlinerModel->setActiveSceneName({});
  _outlinerModel->rebuild();

  _suspendScenePersist = false;
}

void PhMainWindow::setupMenuBar() {
  auto *fileMenu = menuBar()->addMenu(tr("&File"));

  auto *actNew = new QAction(tr("&New Project..."), this);
  actNew->setShortcut(QKeySequence::New);
  connect(actNew, &QAction::triggered, this, &PhMainWindow::newProject);
  fileMenu->addAction(actNew);

  auto *actOpen = new QAction(tr("&Open Project..."), this);
  actOpen->setShortcut(QKeySequence::Open);
  connect(actOpen, &QAction::triggered, this, &PhMainWindow::openProject);
  fileMenu->addAction(actOpen);

  fileMenu->addSeparator();

  auto *actClose = new QAction(tr("&Close Project"), this);
  connect(actClose, &QAction::triggered, this, &PhMainWindow::closeProject);
  fileMenu->addAction(actClose);

  fileMenu->addSeparator();

  auto *actSave = new QAction(tr("&Save Project"), this);
  actSave->setShortcut(QKeySequence::Save);
  connect(actSave, &QAction::triggered, this, &PhMainWindow::saveProject);
  fileMenu->addAction(actSave);

  auto *actSaveAs = new QAction(tr("Save Project &As..."), this);
  actSaveAs->setShortcut(QKeySequence::SaveAs);
  connect(actSaveAs, &QAction::triggered, this, &PhMainWindow::saveProjectAs);
  fileMenu->addAction(actSaveAs);

  auto *actExport = new QAction(tr("&Export Project..."), this);
  connect(actExport, &QAction::triggered, this, &PhMainWindow::exportProject);
  fileMenu->addAction(actExport);

  auto *actRender = new QAction(tr("&Render Movie..."), this);
  connect(actRender, &QAction::triggered, this, &PhMainWindow::renderMovie);
  fileMenu->addAction(actRender);

  fileMenu->addSeparator();

  auto *actSettings = new QAction(tr("Se&ttings..."), this);
  actSettings->setShortcut(QKeySequence::Preferences);
  actSettings->setMenuRole(QAction::PreferencesRole); // macOS app menu
  connect(actSettings, &QAction::triggered, this,
          [this] { phShowSettingsDialog(this); });
  fileMenu->addAction(actSettings);

  fileMenu->addSeparator();

  // The editor out of the way for a show; the tray brings it back.
  _trayMode = new PhTrayMode(this, [this] { presentWindow(); });
  // Quitting from the tray closes the window without showing it again, and the
  // layout is only captured from a window on screen (persistOpenScenes) -- so
  // it is captured on the way in, or the panel sizes of this sitting are lost.
  connect(_trayMode, &PhTrayMode::aboutToEnter, this,
          &PhMainWindow::persistOpenScenes);
  auto *actTray = new QAction(tr("Hide to &Tray"), this);
  actTray->setEnabled(_trayMode->isAvailable());
  connect(actTray, &QAction::triggered, this, [this] { hideToTray(); });
  fileMenu->addAction(actTray);

  auto *actQuit = new QAction(tr("&Quit"), this);
  actQuit->setShortcut(QKeySequence::Quit);
  connect(actQuit, &QAction::triggered, this, &QWidget::close);
  fileMenu->addAction(actQuit);
}

bool PhMainWindow::hideToTray(bool announce) {
  if (!_trayMode || !_trayMode->isAvailable())
    return false;
  _trayMode->enter(announce);
  return true;
}

// Built last, so Help sits where it belongs: at the right end of the menu bar,
// after every menu any other setup adds.
void PhMainWindow::setupHelpMenu() {
  auto *helpMenu = menuBar()->addMenu(tr("&Help"));

  auto *actAbout = new QAction(tr("&About"), this);
  actAbout->setMenuRole(QAction::AboutRole); // macOS app menu
  connect(actAbout, &QAction::triggered, this,
          [this] { phShowAboutDialog(this); });
  helpMenu->addAction(actAbout);
}

void PhMainWindow::setupWindowMenu() {
  // The editor above the outputs, for a machine whose every screen is one.
  // Remembered: there the editor would come up underneath them again. An
  // application shortcut, so it works from a floating panel too, and from the
  // editor switched to by keyboard while the outputs still cover it.
  _onTop = new PhEditorOnTop(this);
  _actOnTop = new QAction(tr("Keep Editor on &Top"), this);
  _actOnTop->setCheckable(true);
  _actOnTop->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
  _actOnTop->setShortcutContext(Qt::ApplicationShortcut);
  addAction(_actOnTop); // the menu holding it is cleared and rebuilt
  if (const auto *ui = phUiState()) {
    _actOnTop->setChecked(ui->editorOnTop);
    _onTop->setEnabled(ui->editorOnTop);
  }
  connect(_actOnTop, &QAction::toggled, this, [this](bool on) {
    _onTop->setEnabled(on);
    if (auto *ui = phUiState()) {
      ui->editorOnTop = on;
      phPersistUiState();
    }
  });
  // Hidden to the tray, there is no editor for the outputs to give way to.
  connect(_trayMode, &PhTrayMode::activeChanged, _onTop,
          [this](bool active) { _onTop->setEditorShown(!active); });

  _windowMenu = menuBar()->addMenu(tr("&Window"));
  connect(_windowMenu, &QMenu::aboutToShow, this,
          &PhMainWindow::rebuildWindowMenu);
  rebuildWindowMenu();
}

void PhMainWindow::rebuildWorkbenchActions() {
  qDeleteAll(_workbenchActions);
  _workbenchActions.clear();
  const QString current = _editorState->currentWorkbench();
  for (const QVariant &entry : _editorState->workbenches()) {
    const QVariantMap workbench = entry.toMap();
    const QString id = workbench.value("id").toString();
    auto *act = new QAction(workbench.value("title").toString(), this);
    act->setCheckable(true);
    act->setData(id);
    act->setChecked(id == current);
    act->setEnabled(workbench.value("enabled").toBool());
    // Ctrl+<n> is the viewport's (its view presets).
    if (const int n = _workbenchActions.size() + 1; n <= 9)
      act->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | (Qt::Key_0 + n)));
    act->setShortcutContext(Qt::ApplicationShortcut);
    connect(act, &QAction::triggered, this, [this, id] {
      _workbenches->setCurrent(id);
      checkCurrentWorkbench(); // a check undone, if it could not be chosen
    });
    addAction(act);
    _workbenchActions.append(act);
  }
}

void PhMainWindow::checkCurrentWorkbench() {
  const QString current = _editorState->currentWorkbench();
  for (QAction *act : std::as_const(_workbenchActions))
    act->setChecked(act->data().toString() == current);
}

void PhMainWindow::rebuildWindowMenu() {
  if (!_windowMenu)
    return;
  _windowMenu->clear();

  auto *workbenchMenu = _windowMenu->addMenu(tr("Workbench"));
  workbenchMenu->addActions(_workbenchActions);
  workbenchMenu->addSeparator();
  workbenchMenu
      ->addAction(tr("New Workbench..."), this, &PhMainWindow::newWorkbench)
      ->setEnabled(!_phantomTomlPath.isEmpty());
  // Of the one in front, as its button's menu in the bar.
  if (const QString current = _workbenches->current();
      _dockWorkbenches->contains(current)) {
    workbenchMenu->addSeparator();
    addWorkbenchActions(workbenchMenu, current);
  }
  _windowMenu->addSeparator();

  // Fixed panels: each panel's own action shows and closes it, checked while
  // it is open.
  for (const QString &id : std::as_const(_panelIds))
    if (DockPanel *panel = _dockManager->panel(id))
      _windowMenu->addAction(panel->toggleViewAction());

  // Currently open scenes: a submenu with a checkbox per scene; unchecking
  // closes it.
  _windowMenu->addSeparator();
  auto *scenesMenu = _windowMenu->addMenu(tr("Scenes"));
  if (_sceneEntries.empty()) {
    auto *none = scenesMenu->addAction(tr("No Open Scenes"));
    none->setEnabled(false);
  } else {
    for (auto &[path, entry] : _sceneEntries) {
      auto *act = scenesMenu->addAction(QFileInfo(path).completeBaseName());
      act->setCheckable(true);
      act->setChecked(true);
      connect(act, &QAction::triggered, this, [this, path](bool checked) {
        if (!checked)
          closeSceneByPath(path);
      });
    }
  }

  // What the project opens at launch: the scenes open now, or none. Kept in
  // the project (PhLaunchSettings), so a show machine opens them whatever
  // became of its session, and the runtime opens the same ones.
  scenesMenu->addSeparator();
  const auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  const bool hasProject = !_phantomTomlPath.isEmpty();
  auto *atLaunch =
      scenesMenu->addAction(tr("Open These at Launch"), this,
                            [this] { setLaunchScenes(sceneTabOrder()); });
  atLaunch->setEnabled(hasProject && launch && !_sceneEntries.empty());
  QStringList launchNames;
  if (launch)
    for (const auto &scene : launch->scenes)
      launchNames.push_back(
          QFileInfo(QString::fromStdString(scene)).completeBaseName());
  atLaunch->setToolTip(launchNames.isEmpty()
                           ? tr("No scenes are opened at launch")
                           : tr("Opened at launch: %1")
                                 .arg(launchNames.join(QStringLiteral(", "))));
  auto *noneAtLaunch = scenesMenu->addAction(tr("Open None at Launch"), this,
                                             [this] { setLaunchScenes({}); });
  noneAtLaunch->setEnabled(hasProject && launch && !launch->scenes.empty());
  scenesMenu->setToolTipsVisible(true);

  _windowMenu->addSeparator();
  _windowMenu->addAction(_actStatusBar);
  _windowMenu->addAction(_actOnTop);
}

void PhMainWindow::newProject() {
  _workbenches->setCurrent(kHomeWorkbench);
  emit _editorState->newProjectFormShown();
}

void PhMainWindow::createProject(const QString &location, const QString &name,
                                 const QString &templateId) {
  if (!confirmUnsavedChanges(tr("Save the changes before closing this "
                                "project?")))
    return;
  std::string root;
  try {
    root = PhEditor::engine().createProject(
        QDir(location).filePath(name).toStdString(), name.toStdString(),
        templateId.toStdString());
  } catch (const std::exception &e) {
    _editorState->setCreateError(QString::fromUtf8(e.what()));
    return;
  }
  _editorState->setCreateError({});
  loadProject(QDir(QString::fromStdString(root)).filePath("phantom.toml"));
}

void PhMainWindow::closeProject() {
  if (!PhEditor::engine().project() ||
      !confirmUnsavedChanges(tr("Save the changes before closing this "
                                "project?")))
    return;
  // Off the stack of the click, as loadProject is: closing tears the
  // documents' views down.
  QTimer::singleShot(0, this, [] { PhEditor::engine().closeProject(); });
}

void PhMainWindow::openProject() {
  const QString startDir = lastBrowseDir();
  const QString projectDir =
      QFileDialog::getExistingDirectory(this, tr("Open Project"), startDir);
  if (projectDir.isEmpty())
    return;

  const QString tomlPath = QDir(projectDir).filePath("phantom.toml");
  if (!QFileInfo::exists(tomlPath)) {
    QMessageBox::warning(this, tr("Not a Phantom Project"),
                         tr("phantom.toml not found in:\n%1").arg(projectDir));
    return;
  }
  if (!confirmUnsavedChanges(tr("Save the changes before closing this "
                                "project?")))
    return;
  loadProject(tomlPath);
}

bool PhMainWindow::saveProject() {
  if (_phantomTomlPath.isEmpty()) {
    saveProjectAs();
    return !_phantomTomlPath.isEmpty();
  }

  auto &engine = PhEditor::engine();
  const PhProject *project = engine.project();
  const bool ok = project && project->save();

  auto &as = engine.getSubsystem<PhAssetServer>();
  as.saveAssets();
  // Ctrl+S in a document is this too: the menu takes the key first. One that
  // could not be saved says so itself.
  commitTextDocuments();
  for (const auto &[_, entry] : _textEntries)
    if (entry.model->dirty())
      entry.model->save();
  QStringList failedScenes;
  for (const auto &[assetPath, entry] : _sceneEntries)
    if (!engine.getSubsystem<PhSceneServer>().saveSceneAsset(
            assetPath.toStdString()))
      failedScenes << QFileInfo(assetPath).completeBaseName();

  saveSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));

  if (!ok)
    QMessageBox::warning(
        this, tr("Save Failed"),
        tr("Failed to save project:\n%1").arg(_phantomTomlPath));
  if (!failedScenes.isEmpty())
    QMessageBox::warning(this, tr("Save Failed"),
                         tr("Failed to save scenes:\n%1")
                             .arg(failedScenes.join(QStringLiteral("\n"))));
  return ok && failedScenes.isEmpty();
}

namespace {

// What an export did, in the words of its report: a line to read and the
// whole account behind "Show Details".
void showExportReport(QWidget *parent, const PhExportReport &report) {
  QStringList details;
  for (const auto &plugin : report.plugins) {
    details << QObject::tr("Ships %1").arg(QString::fromStdString(plugin.id));
    for (const auto &reason : plugin.reasons)
      details << QStringLiteral("    ") + QString::fromStdString(reason);
  }
  if (!report.leftOut.empty()) {
    QStringList ids;
    for (const auto &id : report.leftOut)
      ids << QString::fromStdString(id);
    details << QObject::tr("Leaves out %1").arg(ids.join(QStringLiteral(", ")));
  }
  for (const auto &file : report.copied)
    details << QObject::tr("Copies in %1").arg(QString::fromStdString(file));
  if (report.compressed > 0)
    details << QObject::tr("Compresses %n picture(s) for the GPU", nullptr,
                           static_cast<int>(report.compressed));
  for (const auto &file : report.inModels)
    details << QObject::tr("In its model, not shipped: %1")
                   .arg(QString::fromStdString(file));
  // What anybody can still open is worth knowing to who had it encrypted.
  const bool isEncrypted = report.encryption != PhExportEncryption::None;
  if (isEncrypted)
    for (const auto &file : report.loose)
      details
          << QObject::tr("Not encrypted: %1").arg(QString::fromStdString(file));
  if (!report.keyFile.empty())
    details << QObject::tr("Its key: %1")
                   .arg(QDir::toNativeSeparators(
                       QString::fromStdString(report.keyFile)));
  if (!report.installer.empty())
    details << QObject::tr("Its installer: %1")
                   .arg(QDir::toNativeSeparators(
                       QString::fromStdString(report.installer)));
  for (const auto &warning : report.warnings)
    details << QObject::tr("Warning: %1").arg(QString::fromStdString(warning));
  for (const auto &error : report.errors)
    details << QObject::tr("Error: %1").arg(QString::fromStdString(error));

  QMessageBox box(parent);
  box.setWindowTitle(QObject::tr("Export Project"));
  if (report.succeeded) {
    box.setIcon(report.warnings.empty() ? QMessageBox::Information
                                        : QMessageBox::Warning);
    box.setText(QObject::tr("Exported with %n plugin(s), %1 MB.", nullptr,
                            static_cast<int>(report.plugins.size()))
                    .arg(report.bytes >> 20));
    QStringList told;
    told << (report.warnings.empty()
                 ? QObject::tr("Start %1 in the folder to run it.")
                       .arg(QString::fromStdString(report.program))
                 : QObject::tr("%n warning(s): see the details.", nullptr,
                               static_cast<int>(report.warnings.size())));
    if (!report.installer.empty())
      told << QObject::tr("%1, beside the folder, installs it.")
                  .arg(QFileInfo(QString::fromStdString(report.installer))
                           .fileName());
    if (!report.keyFile.empty())
      told << QObject::tr("It runs only with its key, %1, which is beside the "
                          "folder: give that to the machines it is for, and "
                          "keep it.")
                  .arg(QFileInfo(QString::fromStdString(report.keyFile))
                           .fileName());
    if (isEncrypted && !report.loose.empty())
      told << QObject::tr("%n file(s) are beside the pack and not encrypted: "
                          "see the details.",
                          nullptr, static_cast<int>(report.loose.size()));
    box.setInformativeText(told.join(QStringLiteral("\n\n")));
  } else {
    box.setIcon(QMessageBox::Critical);
    box.setText(QObject::tr("The project was not exported."));
    box.setInformativeText(QString::fromStdString(
        report.errors.empty() ? std::string() : report.errors.front()));
  }
  box.setDetailedText(details.join(QLatin1Char('\n')));
  QPushButton *show = nullptr;
  if (report.succeeded)
    show = box.addButton(QObject::tr("Show Folder"), QMessageBox::ActionRole);
  box.addButton(QMessageBox::Close);
  box.exec();
  if (show && box.clickedButton() == show)
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QString::fromStdString(report.folder)));
}

} // namespace

bool PhMainWindow::offerToSave(const QString &title, const QString &question) {
  auto &engine = PhEditor::engine();
  if (engine.getSubsystem<PhSceneServer>().modifiedScenes().empty() &&
      engine.getSubsystem<PhAssetServer>().modifiedAssets().empty())
    return true;
  const auto answer = QMessageBox::question(
      this, title, question,
      QMessageBox::Save | QMessageBox::Ignore | QMessageBox::Cancel,
      QMessageBox::Save);
  return answer == QMessageBox::Ignore ||
         (answer == QMessageBox::Save && saveProject());
}

void PhMainWindow::renderMovie() {
  if (_phantomTomlPath.isEmpty())
    return;
  if (!_renderDialog)
    _renderDialog = new PhMovieRenderDialog(this, [this] {
      return offerToSave(tr("Render Movie"),
                         tr("The project has unsaved changes, which would not "
                            "be in the movie. Save them first?"));
    });
  _renderDialog->present(_outlinerModel->activeSceneName());
}

void PhMainWindow::exportProject() {
  if (_phantomTomlPath.isEmpty())
    return;

  if (!_exportDialog)
    _exportDialog = new PhExportDialog(this, [this](const QString &folder) {
      if (!offerToSave(tr("Export Project"),
                       tr("The project has unsaved changes, which an export "
                          "does not include. Save them first?")))
        return false;
      // On a clean stack: this is called from the dialog's own QML.
      QTimer::singleShot(0, this, [this, folder] { writeExport(folder); });
      return true;
    });
  _exportDialog->present(lastBrowseDir());
}

void PhMainWindow::writeExport(const QString &folder) {
  const QString name = QFileInfo(_phantomTomlPath).absoluteDir().dirName();
  PhExportReport plan = phPlanExport();
  if (!plan.succeeded) {
    showExportReport(this, plan);
    return;
  }

  QPointer<QProgressDialog> progress = new QProgressDialog(
      tr("Exporting %1...").arg(name), QString(), 0, 0, this);
  progress->setWindowTitle(tr("Export Project"));
  progress->setWindowModality(Qt::WindowModal);
  progress->setMinimumDuration(0);
  progress->show();

  QPointer<PhMainWindow> self(this);
  std::thread([self, progress, plan = std::move(plan),
               folder = folder.toStdString()]() mutable {
    PhExportReport report = phWriteExport(std::move(plan), folder);
    QMetaObject::invokeMethod(
        qApp,
        [self, progress, report = std::move(report)] {
          if (progress)
            progress->deleteLater();
          if (self)
            showExportReport(self, report);
        },
        Qt::QueuedConnection);
  }).detach();
}

void PhMainWindow::saveProjectAs() {
  const PhProject *project = PhEditor::engine().project();
  if (!project) {
    newProject();
    return;
  }
  const QString startPath =
      QDir(lastBrowseDir())
          .filePath(QString::fromStdString(PhFilePath::toUtf8(
              PhFilePath::fromUtf8(project->root()).filename())));
  const QString projectDir =
      QFileDialog::getSaveFileName(this, tr("Save Project As"), startPath);
  // Saved where it is first: the copy is made from its files.
  if (projectDir.isEmpty() || !saveProject())
    return;
  std::string error;
  if (!PhProject::createFrom(projectDir.toStdString(),
                             QFileInfo(projectDir).fileName().toStdString(),
                             project->root(), &error)) {
    QMessageBox::critical(this, tr("Save Project As"),
                          QString::fromStdString(error));
    return;
  }
  loadProject(QDir(projectDir).filePath("phantom.toml"));
}

void PhMainWindow::loadProject(const QString &phantomTomlPath) {
  // The switch tears down the viewport QQuickWidgets and re-lays out the
  // panels. That is unsafe to run synchronously from within an event handler:
  // Home's recent-project click is delivered while its
  // QQuickWidget still holds the pointer grab, and tearing the docks down here
  // leaves the QtQuick pointer delivery dereferencing a freed QQuickItem on the
  // pending mouse release. Defer to a clean stack so the in-flight event
  // finishes first.
  QTimer::singleShot(0, this, [this, phantomTomlPath] {
    performLoadProject(phantomTomlPath);
  });
}

void PhMainWindow::reopenProject() {
  if (_phantomTomlPath.isEmpty() ||
      !confirmUnsavedChanges(tr("Save the changes before opening this "
                                "project again?")))
    return;
  loadProject(_phantomTomlPath);
}

bool PhMainWindow::settleMissingPlugins(const QString &phantomTomlPath,
                                        bool atLaunch) {
  // A show machine starting into the tray has nobody to answer: it opens what
  // it can, and the log says what is not there.
  const bool unattended =
      _launchMode == PhStartupMode::Tray ||
      (atLaunch && !_launchMode && projectStartsInTray(phantomTomlPath));
  if (!unattended)
    return PhMissingPluginsDialog::settle(this, phantomTomlPath);
  if (auto *server = PhEditor::engine().findSubsystem<PhPluginServer>())
    for (const PhMissingPlugin &plugin :
         server->missingFor(phantomTomlPath.toStdString()))
      PH_LOG_WARN("The project uses {}: {}", plugin.id, plugin.reason);
  return true;
}

void PhMainWindow::performLoadProject(const QString &phantomTomlPath) {
  // Taken now, so that a launch project that fails to load does not leave it
  // for the next project opened by hand.
  const bool modePending = std::exchange(_startupModePending, false);
  const auto notOpened = [&] {
    _launchProjectPending = false;
    // The editor was waiting on this project to say how to come up; it has
    // nothing to say, and what follows needs a window to be read in.
    if (_phantomTomlPath.isEmpty())
      putPanelsAway();
    if (modePending)
      comeUp(PhStartupMode::Editor);
  };

  // Before anything of it opens: a scene saved without the plugins its
  // components are from would lose them.
  if (!settleMissingPlugins(phantomTomlPath, modePending)) {
    notOpened();
    return;
  }

  // The unsaved changes were asked about before this was queued. The window
  // follows the engine from here (projectClosing / projectOpened).
  if (!PhEditor::engine().openProject(phantomTomlPath.toStdString(),
                                      PhUnsavedChanges::Discard)) {
    notOpened();
    QMessageBox::critical(
        this, tr("Load Failed"),
        tr("Failed to load project:\n%1").arg(phantomTomlPath));
    return;
  }

  // After the scenes are open: a show that goes to the tray still has to run.
  if (modePending) {
    const auto *startup = PhSettingsServer::section<PhStartupSettings>();
    comeUp(startup ? startup->mode : PhStartupMode::Editor);
  }
}

void PhMainWindow::projectClosing() {
  // While project:// still names the project going: its session is written
  // into it, and its documents go before their scenes do.
  persistOpenScenes();
  clearAllScenes();
  _phantomTomlPath.clear();
  // Closed and nothing opened in its place (a switch opens on this same
  // stack): Home.
  QTimer::singleShot(0, this, [this] {
    if (PhEditor::engine().project())
      return;
    putPanelsAway();
    refreshEditorState();
    updateWindowTitle();
    refreshWindowModified();
  });
}

void PhMainWindow::projectOpened(const PhProjectEvent &event) {
  const bool atLaunch = std::exchange(_launchProjectPending, false);

  // A project from before it listed its plugins lists them now, from what it
  // is found to use; the rest goes. Before any of its scenes opens.
  PhEditor::engine().getSubsystem<PhPluginServer>().adoptLegacyProject();

  // A project open since launch closed nothing: what an earlier one left is
  // cleared all the same.
  clearAllScenes();
  if (_agentModel)
    _agentModel->projectChanged();

  const QString root = QString::fromStdString(event.root);
  _phantomTomlPath = QDir(root).filePath("phantom.toml");
  PhRecentProjects::remember(event.root);
  if (auto *ui = phUiState()) {
    ui->lastBrowseDir = QFileInfo(root).absolutePath().toStdString();
    phPersistUiState();
  }

  // Reset before loading: the backend merges into the existing config, which
  // would otherwise leak the previous project's session into this one.
  _session = PhEditorSession{};
  _unopenedScenes.clear();
  // Never opened on this machine (made from a template, cloned): nothing
  // to go on but what the project says it opens at launch.
  const bool firstHere = !std::filesystem::exists(
      PhFilePath::resolve(PhEditorSessionBackend::standardPath()));
  loadSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));

  applyProjectToUi();
  // From the default arrangement, which brings the tool panels back from being
  // put away.
  _dockWorkbenches->showDefaultArrangement();
  restoreOpenScenes(atLaunch || firstHere);
  const auto *startup = PhSettingsServer::section<PhStartupSettings>();
  const QString preferred =
      startup ? QString::fromStdString(startup->workbench) : QString();
  _dockWorkbenches->openSession(preferred);
  // Persist only after both the scene panels and their saved arrangement have
  // been restored. Saving from restoreOpenScenes() would keep the temporary
  // default arrangement in place of the saved one before it is applied.
  persistOpenScenes();
  refreshEditorState();
  if (!_workbenches->setCurrent(preferred))
    _workbenches->setCurrent(_dockWorkbenches->current());

  updateWindowTitle();
  refreshWindowModified();
}

void PhMainWindow::showAtLaunch() {
  _launchShowRequested = true;
  // The project opening now says how to come up; its load does it.
  if (_startupModePending)
    return;
  comeUp(_launchMode.value_or(PhStartupMode::Editor));
}

void PhMainWindow::comeUp(PhStartupMode mode) {
  // Before PhEditor asked to be shown, it is not this window's to show.
  if (!std::exchange(_launchShowRequested, false))
    return;
  // Quietly: whoever set the machine up to start in the tray knows it does.
  if (mode == PhStartupMode::Tray && hideToTray(/*announce=*/false))
    return;
  presentWindow();
}

void PhMainWindow::presentWindow() {
  // Maximised the first time, as the editor always comes up; as it was after.
  if (_everShown) {
    show();
    return;
  }
#ifdef Q_OS_WIN
  // Windows has a window draw itself in the middle of being shown, before it
  // has told it the size it is maximised to. Drawn then, the editor came up as
  // its panels at the size they had hidden, in the corner of a window
  // otherwise black, and drew every panel once more before the real size
  // arrived and it drew them all again. So nothing is drawn until that size
  // has arrived (resizeEvent); until then the window shows its backdrop
  // (PhWindowBackdrop).
  setUpdatesEnabled(false);
  // The panels stay out of the window until then, too. A QQuickWidget renders
  // on the spot each time it is resized, and shown with the window each one
  // was: at the size it had hidden, then a pixel or two narrower every time a
  // splitter above it was shown and made room for its handles, then at the
  // real size -- some twenty-five renders for six panels, where one each will
  // do.
  for (QQuickWidget *panel : findChildren<QQuickWidget *>())
    if (!panel->isHidden()) {
      panel->hide();
      _panelsAwaitingSize.append(panel);
    }
  showMaximized();
  // Only now: showing the window resizes it too, to the size it already has.
  _awaitingShownSize = true;
  if (size() == windowHandle()->size())
    drawAtShownSize();
  else // Should the size never arrive, as it is.
    QTimer::singleShot(500, Qt::CoarseTimer, this,
                       &PhMainWindow::drawAtShownSize);
#else
  showMaximized();
#endif
}

void PhMainWindow::drawAtShownSize() {
  if (!std::exchange(_awaitingShownSize, false))
    return;
  for (const auto &panel : std::exchange(_panelsAwaitingSize, {}))
    if (panel)
      panel->show();
  // Hidden, the workbench in front let go of the keyboard.
  _workbenches->setCurrent(_workbenches->current());
  setUpdatesEnabled(true);
}

void PhMainWindow::applyProjectToUi() {
  auto &engine = PhEditor::engine();
  _assetModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _assetModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _assetModel->setPreviewServer(engine.findSubsystem<PhPreviewServer>());
  _outlinerModel->setSceneServer(engine.findSubsystem<PhSceneServer>());
  _outlinerModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _outlinerModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _outlinerModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
  _outlinerModel->refresh();
  _propertyModel->setAssetServer(engine.findSubsystem<PhAssetServer>());
  _propertyModel->setResourceServer(engine.findSubsystem<PhResourceServer>());
  _propertyModel->setCommandServer(engine.findSubsystem<PhCommandServer>());
  _historyModel->setCommandServer(engine.findSubsystem<PhCommandServer>());

  const QString projectRoot = openProjectRoot();
  if (!projectRoot.isEmpty()) {
    const QString assetRoot = QDir(projectRoot).filePath("assets");
    QStringList expandedPaths;
    if (_session.assets.treeStateSaved) {
      for (const auto &path : _session.assets.expanded)
        expandedPaths.push_back(QString::fromStdString(path));
    } else {
      // Sessions written before asset-tree persistence have no explicit state.
      // Start with the everyday project root open instead of an empty panel.
      expandedPaths.push_back(QDir(assetRoot).absolutePath());
    }
    _assetTreeModel->setExpandedPaths(expandedPaths);
    _assetModel->setRootPath(assetRoot);

    writeScriptStubs(projectRoot);

    // The built-in editor's completion. Per project, because a server reads
    // the project it is pointed at; absent when none is installed, in which
    // case documents keep the engine's own completer.
    refreshLanguageServers(projectRoot);
  }
}

void PhMainWindow::writeScriptStubs(const QString &projectRoot) {
  auto *settings = PhSettingsServer::section<PhScriptEditorSettings>();
  if (settings && !settings->generateTypeStubs)
    return;
  if (!PhScriptStubGenerator::writePython(projectRoot.toStdString()))
    PH_LOG_WARN("Could not write the script type stubs for {}",
                projectRoot.toStdString());
  // Generated stubs nobody can find are no better than none.
  PhScriptToolingConfig::writeAll(projectRoot);
}

std::vector<std::string> PhMainWindow::sceneTabOrder() const {
  // The explicit open-order list, filtered to currently-open scenes. Decoupled
  // from the order of their tabs, which a restored layout decides.
  std::vector<std::string> order;
  for (const QString &path : _sceneOpenOrder)
    if (_sceneEntries.count(path))
      order.push_back(path.toStdString());
  // Backstop: include any open scene missing from the list (shouldn't happen).
  for (const auto &[path, entry] : _sceneEntries)
    if (!_sceneOpenOrder.contains(path))
      order.push_back(path.toStdString());
  return order;
}

void PhMainWindow::noteSceneOpened(const QString &assetPath) {
  if (!_sceneOpenOrder.contains(assetPath))
    _sceneOpenOrder.push_back(assetPath);
  // Changes from here on are told (setSceneModified); what is already so is
  // asked.
  if (auto runtime = runtimeForPath(assetPath))
    setSceneModified(assetPath, runtime->isModified());
}

void PhMainWindow::setSceneModified(const QString &assetPath, bool modified) {
  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end())
    it->second.panel->setDirty(modified);
  // Saved, it may look otherwise.
  if (!modified)
    _assetModel->renewThumbnail(assetPath);
  refreshWindowModified();
}

void PhMainWindow::refreshWindowModified() {
  bool modified = !_assetModel->modifiedPaths().isEmpty();
  for (const auto &[_, entry] : _sceneEntries)
    modified = modified || entry.panel->isDirty();
  for (const auto &[_, entry] : _textEntries)
    modified = modified || entry.model->dirty();
  setWindowModified(modified);
}

void PhMainWindow::updateWindowTitle() {
  // [*] is where Qt puts the unsaved mark (setWindowModified).
  if (_phantomTomlPath.isEmpty())
    setWindowTitle(QStringLiteral("Phantom Studio[*]"));
  else
    setWindowTitle(
        QStringLiteral("Phantom Studio — %1[*]")
            .arg(QFileInfo(_phantomTomlPath).absoluteDir().dirName()));
}

void PhMainWindow::requestCloseScene(const QString &assetPath) {
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  if (ss.isSceneModified(assetPath.toStdString())) {
    if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end())
      _dockManager->activatePanel(it->second.panel->id());
    const auto answer = QMessageBox::question(
        this, tr("Close Scene"),
        tr("Save the changes to \"%1\"?")
            .arg(QFileInfo(assetPath).completeBaseName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    // (The question ran an event loop: the scene may be gone by now.)
    if (answer == QMessageBox::Cancel || !_sceneEntries.contains(assetPath))
      return;
    if (answer == QMessageBox::Save &&
        !ss.saveSceneAsset(assetPath.toStdString())) {
      QMessageBox::warning(this, tr("Save Failed"),
                           tr("Failed to save scene:\n%1").arg(assetPath));
      return;
    }
  }
  closeSceneByPath(assetPath);
}

void PhMainWindow::commitTextDocuments() {
  for (const auto &[_, entry] : _textEntries)
    if (auto *qw = qobject_cast<QQuickWidget *>(entry.panel->widget()))
      if (auto *root = qw->rootObject())
        QMetaObject::invokeMethod(root, "commit");
}

bool PhMainWindow::confirmUnsavedChanges(const QString &question) {
  commitTextDocuments();

  auto &engine = PhEditor::engine();
  auto &ss = engine.getSubsystem<PhSceneServer>();
  auto &as = engine.getSubsystem<PhAssetServer>();
  const auto unsavedFiles = [&] {
    QStringList names;
    std::set<QString> listed;
    for (const auto &modified : as.modifiedAssets()) {
      const QString path = QString::fromStdString(modified);
      listed.insert(path);
      names << QFileInfo(path).completeBaseName();
    }
    for (const auto &[path, entry] : _textEntries)
      if (entry.model->dirty() && !listed.contains(path))
        names << entry.model->title();
    return names;
  };
  QStringList names = unsavedFiles();
  for (const auto &path : ss.modifiedScenes())
    names << QFileInfo(QString::fromStdString(path)).completeBaseName();
  if (names.isEmpty())
    return true;

  // From the tray, the window is not on screen to ask from.
  if (!isVisible())
    presentWindow();
  constexpr int kListed = 12;
  QString list = names.mid(0, kListed).join(QStringLiteral("\n"));
  if (names.size() > kListed)
    list += tr("\n... and %1 more").arg(names.size() - kListed);
  QMessageBox box(
      QMessageBox::Question, tr("Unsaved Changes"), question,
      QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
  box.setDefaultButton(QMessageBox::Save);
  box.setInformativeText(list);
  const int answer = box.exec();
  if (answer == QMessageBox::Cancel)
    return false;
  if (answer == QMessageBox::Discard)
    return true;

  const bool saved = saveProject();
  // A save that failed has already said so; staying keeps what it could not
  // write. The scenes are not asked again: one that is running may have moved
  // on already (a body falling), and no save would ever satisfy the question.
  return saved && unsavedFiles().isEmpty();
}

// Hand a file to the editor the user configured. False when none is set, which
// is what falls back to the built-in one.
bool PhMainWindow::openInExternalEditor(const QString &assetPath, int line) {
  auto *settings = PhSettingsServer::section<PhScriptEditorSettings>();
  if (!settings || !settings->useExternalEditor ||
      settings->externalEditorCommand.empty())
    return false;

  // The asset points at the file; opening the .asset itself would show the
  // metadata rather than the script.
  QString file = assetPath;
  auto &as = PhEditor::engine().getSubsystem<PhAssetServer>();
  if (auto resource = std::dynamic_pointer_cast<PhTextResource>(
          as.openAsset(assetPath.toStdString()))) {
    if (!resource->sourcePath().empty())
      file = QString::fromStdString(
          PhFilePath::toUtf8(PhFilePath::resolve(resource->sourcePath())));
    else
      return false; // nothing on disk to open
  }

  return launchExternalEditor(file, line, true);
}

void PhMainWindow::openSourceLocation(const QString &file, int line) {
  const QString canonical = QFileInfo(file).canonicalFilePath();
  if (canonical.isEmpty())
    return;

  // A file that is an asset's source opens where that asset opens, so a script
  // error lands in the same editor the script is written in.
  auto &as = PhEditor::engine().getSubsystem<PhAssetServer>();
  for (const std::string &path : as.assetPaths()) {
    const PhAsset *asset = as.findByPath(path);
    if (!asset || asset->source.empty())
      continue;
    const std::string &surface = PhAssetTypes::describe(*asset).editorSurface;
    if (surface.empty())
      continue;
    const QString source = QString::fromStdString(
        PhFilePath::resolveString(PhAssetServer::resolveSource(*asset)));
    if (QFileInfo(source).canonicalFilePath() != canonical)
      continue;

    const QString assetPath = QString::fromStdString(path);
    if (openInExternalEditor(assetPath, line))
      return;
    openAssetEditor(assetPath, QString::fromStdString(surface));
    if (auto it = _textEntries.find(assetPath); it != _textEntries.end())
      it->second.model->revealLine(line);
    return;
  }

  // Anything else -- an engine source, most likely -- has no editor here.
  if (!launchExternalEditor(canonical, line, false))
    QDesktopServices::openUrl(QUrl::fromLocalFile(canonical));
}

bool PhMainWindow::launchExternalEditor(const QString &file, int line,
                                        bool asWorkspace) {
  auto *settings = PhSettingsServer::section<PhScriptEditorSettings>();
  if (!settings || settings->externalEditorCommand.empty())
    return false;

  const QString command =
      QString::fromStdString(settings->externalEditorCommand);

  // Split BEFORE substituting. The other way round, a path containing a space
  // ("New Script.py") is torn into two arguments and the editor opens a file
  // called "New".
  QStringList parts = QProcess::splitCommand(command);
  if (parts.isEmpty())
    return false;

  // {project} lets the command open the folder as a workspace. That matters
  // for completion: an editor with no workspace never reads the project's
  // .vscode/settings.json, and so never finds the generated stubs.
  const QString projectRoot = openProjectRoot();

  bool namesFile = false;
  bool namesProject = false;
  for (QString &part : parts) {
    if (part.contains(QLatin1String("{file}")))
      namesFile = true;
    if (part.contains(QLatin1String("{project}")))
      namesProject = true;
    part.replace(QLatin1String("{file}"), file);
    part.replace(QLatin1String("{line}"), QString::number(std::max(1, line)));
    part.replace(QLatin1String("{project}"), projectRoot);
  }

  // Open the project as a workspace unless the command already says where it
  // goes. Without a workspace the editor never reads the project's
  // pyrightconfig.json, and completion for the engine API silently does not
  // work -- which is worth more than honouring a command that says nothing
  // about it. Writing {project} anywhere in the command takes back control.
  if (asWorkspace && !namesProject && !projectRoot.isEmpty())
    parts.insert(1, projectRoot);
  // A command that never says where the file goes still gets it, as the last
  // argument -- which is what every editor does with a bare path.
  if (!namesFile)
    parts.append(file);

  // Detached on purpose: the editor is someone else's process and outlives
  // this call. (PhProcess is for children we talk to; this one we do not.)
  if (!QProcess::startDetached(parts.first(), parts.mid(1))) {
    PH_LOG_ERROR("Could not start the external editor: {}",
                 command.toStdString());
    return false;
  }
  return true;
}

// Externally edited scripts, applied on a clean stack. A language with a build
// step compiles off this thread and returns nothing until it is done, so a save
// costs the frame nothing and the change lands when the compiler finishes.
// Rebuilding the objects is marshalled into each scene's runtime, because a
// script instance may only be touched on the thread that owns its object.
void PhMainWindow::pollScriptReloads() {
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();

  scripting.pollWatchedFiles();
  const std::vector<std::string> changed = scripting.reloadQueuedModules();
  if (changed.empty())
    return;

  for (const auto &[assetPath, entry] : _sceneEntries) {
    auto runtime = ss.findRuntimeForSceneId(entry.sceneId);
    if (!runtime)
      continue;
    runtime->runTaskSync([&scripting, &changed](PhScene &scene) {
      scripting.rebuildHosts(changed, [&scene](PhScriptHost *host) {
        // Only the objects this scene owns: everyone else's belong to another
        // runtime thread.
        PhObject &owner = host->owner();
        return scene.findObjectByIdString(owner.id()) == &owner;
      });
    });
  }

  // The type behind the selection may have gained or lost properties.
  if (_propertyModel)
    _propertyModel->refreshSelection();
  if (_outlinerModel)
    _outlinerModel->refresh();
}

void PhMainWindow::schedulePersist() {
  if (!_persistTimer) {
    _persistTimer = new QTimer(this);
    _persistTimer->setSingleShot(true);
    _persistTimer->setInterval(400);
    connect(_persistTimer, &QTimer::timeout, this,
            &PhMainWindow::persistOpenScenes);
  }
  _persistTimer
      ->start(); // restart: coalesces a burst of switches into one write
}

void PhMainWindow::persistOpenScenes() {
  if (_suspendScenePersist || _phantomTomlPath.isEmpty())
    return;

  _session.scenes.open = sceneTabOrder();
  for (const QString &path : std::as_const(_unopenedScenes))
    if (!_sceneEntries.count(path))
      _session.scenes.open.push_back(path.toStdString());

  // The scene in front, or -- with none open because it would not -- the one
  // that was, so that it is in front again when it opens.
  const std::string active = _outlinerModel->activeSceneName().toStdString();
  if (!active.empty() ||
      !_unopenedScenes.contains(QString::fromStdString(_session.scenes.active)))
    _session.scenes.active = active;

  _session.scenes.expanded.clear();
  for (const QString &key : _outlinerModel->expandedKeys())
    _session.scenes.expanded.push_back(key.toStdString());

  _session.assets.treeStateSaved = true;
  _session.assets.expanded.clear();
  for (const QString &path : _assetTreeModel->expandedPaths())
    _session.assets.expanded.push_back(path.toStdString());

  // Refresh editor views (camera / pan-zoom) for currently-open scenes,
  // preserving saved views of scenes that aren't open right now so reopening
  // restores them.
  for (const auto &[path, entry] : _sceneEntries)
    captureSceneViewState(path);

  if (_dockManager)
    _dockWorkbenches->keep();

  saveSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));
}

const PhSceneViewState *
PhMainWindow::savedViewFor(const QString &assetPath) const {
  const std::string key = assetPath.toStdString();
  for (const auto &v : _session.scenes.views)
    if (v.scene == key)
      return &v;
  return nullptr;
}

namespace {
// The node-graph "world" layer (panned + zoomed) inside a graph panel's QML.
QQuickItem *graphWorldItem(const DockPanel *panel) {
  if (!panel)
    return nullptr;
  auto *qw = qobject_cast<QQuickWidget *>(panel->widget());
  if (!qw || !qw->rootObject())
    return nullptr;
  return qw->rootObject()->findChild<QQuickItem *>("world");
}
} // namespace

void PhMainWindow::captureSceneViewState(const QString &assetPath) {
  auto it = _sceneEntries.find(assetPath);
  if (it == _sceneEntries.end())
    return;
  const SceneEntry &entry = it->second;
  const std::string key = assetPath.toStdString();

  PhSceneViewState state;
  state.scene = key;
  bool valid = false;

  switch (entry.sceneType) {
  case PhScene::SceneType::Scene3D:
    if (auto *v = qobject_cast<PhScene3dView *>(entry.view))
      if (v->hasCameraState()) {
        state.kind = "3d";
        const PhVector3f pos = v->cameraPosition();
        const PhVector3f tgt = v->cameraTarget();
        state.position = {pos.x(), pos.y(), pos.z()};
        state.target = {tgt.x(), tgt.y(), tgt.z()};
        state.orthographic = v->isOrthographic();
        state.quality = v->quality() == PhScene3dView::High   ? "high"
                        : v->quality() == PhScene3dView::Fast ? "fast"
                                                              : "";
        valid = true;
      }
    break;
  case PhScene::SceneType::SceneComposite:
    if (auto *v = qobject_cast<PhSceneCompositeView *>(entry.view)) {
      state.kind = "composite";
      const QPointF offset = v->viewOffset();
      state.offset = {static_cast<float>(offset.x()),
                      static_cast<float>(offset.y())};
      state.zoom = v->viewZoom();
      state.fitted = v->isViewFitted();
      valid = true;
    }
    break;
  case PhScene::SceneType::Scene2D:
    if (auto *v = qobject_cast<PhScene2dView *>(entry.view)) {
      state.kind = "2d";
      const QPointF center = v->viewCenter();
      state.offset = {static_cast<float>(center.x()),
                      static_cast<float>(center.y())};
      state.zoom = v->viewScale();
      state.fitted = v->isViewFitted();
      valid = true;
    }
    break;
  case PhScene::SceneType::SceneGraph:
    if (auto *world = graphWorldItem(entry.panel)) {
      state.kind = "graph";
      state.offset = {static_cast<float>(world->property("x").toReal()),
                      static_cast<float>(world->property("y").toReal())};
      state.zoom = static_cast<float>(world->property("scale").toReal());
      valid = true;
    }
    break;
  default:
    break;
  }

  if (!valid)
    return;

  auto found =
      std::find_if(_session.scenes.views.begin(), _session.scenes.views.end(),
                   [&](const PhSceneViewState &v) { return v.scene == key; });
  if (found != _session.scenes.views.end())
    *found = std::move(state);
  else
    _session.scenes.views.push_back(std::move(state));
}

// Every settings property that says which language server it starts, whichever
// section declares it. Found by the mark rather than by name, so a language
// that arrives with a plugin brings its own setting and is honoured with no
// change here.
void PhMainWindow::refreshLanguageServers(const QString &projectRoot) {
  auto &settings = PhEditor::engine().getSubsystem<PhSettingsServer>();

  std::map<QString, QString> commands;
  for (PhTypeInfo *type : settings.sectionTypes()) {
    void *section = settings.findSection(type);
    // A language of a plugin the project does not use has no server here.
    if (!section || !PhTypeRegistry::isOffered(type))
      continue;
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *property = type->getPropertyAt(i);
      const std::string language = property->meta(PhMeta::ScriptLanguageServer);
      if (language.empty())
        continue;
      const std::string command = property->getValue(section).toString();
      if (!command.empty())
        commands[QString::fromStdString(language)] =
            QString::fromStdString(command);
    }
  }

  // A language whose command was cleared, or whose plugin is gone, keeps no
  // server running.
  for (auto it = _lspClients.begin(); it != _lspClients.end();) {
    if (commands.contains(it->first)) {
      ++it;
      continue;
    }
    it->second->stop();
    delete it->second;
    it = _lspClients.erase(it);
  }

  for (const auto &[language, command] : commands) {
    auto &client = _lspClients[language];
    if (client && client->isServing(command, projectRoot))
      continue;
    // A new one for a new server: the documents tell it what they hold.
    delete client;
    client = new PhLspClient(this);
    if (!client->start(command, projectRoot, language)) {
      // Not installed: no server rather than a broken one.
      delete client;
      _lspClients.erase(language);
      continue;
    }
    connect(client, &PhLspClient::ready, this,
            [this, language] { tellLanguageServer(language.toStdString()); });
    connect(client, &PhLspClient::failed, this, [this, language, client] {
      if (const auto it = _lspClients.find(language);
          it != _lspClients.end() && it->second == client)
        _lspClients.erase(it);
      // Not from inside its own signal.
      client->deleteLater();
    });
  }
  for (const auto &[_, entry] : _textEntries)
    attachLanguageServer(*entry.model);
}

// Only a server that speaks this document's language. Handing a C# file to a
// Python server does not degrade into "no completion" -- it reports every line
// as an error, starting with `using`. Anything else keeps the engine's own
// completion, which is language-agnostic.
void PhMainWindow::attachLanguageServer(PhTextEditorModel &model) {
  const auto server = _lspClients.find(model.language());
  model.setLspClient(server == _lspClients.end() ? nullptr : server->second);
}

void PhMainWindow::tellLanguageServer(const std::string &language) {
  const auto server = _lspClients.find(QString::fromStdString(language));
  if (server == _lspClients.end())
    return;
  if (const auto domain =
          PhEditor::engine().getSubsystem<PhScriptingServer>().domain(language))
    server->second->setProjectFiles(domain->buildFiles());
}

void PhMainWindow::restoreOpenScenes(bool withLaunchScenes) {
  // Copy: openSceneAsset() mutates _session.scenes via persistence.
  const std::vector<std::string> open = _session.scenes.open;
  const QString active = QString::fromStdString(_session.scenes.active);

  _suspendScenePersist = true;
  _sceneOpenOrder.clear(); // rebuilt in saved order via noteSceneOpened()
  // What all of them draw on is read side by side first; each then opens
  // here, in the saved order, without parsing a model on this thread.
  {
    std::vector<std::string> wanted = open;
    if (withLaunchScenes)
      if (const auto *launch = PhSettingsServer::section<PhLaunchSettings>())
        for (const auto &scene : launch->scenes)
          wanted.push_back(PhEditorSessionBackend::scenePathFromSaved(scene));
    PhEditor::engine()
        .getSubsystem<PhSceneServer>()
        .preloadScenes(wanted)
        .wait();
  }
  for (const auto &path : open)
    openSceneAsset(QString::fromStdString(path));

  // The ones the session named and that did not open are kept for the next
  // launch -- unless the file is gone, which is a scene deleted rather than one
  // that could not be opened today.
  _unopenedScenes.clear();
  for (const auto &raw : open) {
    const QString path = QString::fromStdString(raw);
    if (_sceneEntries.count(path) || _unopenedScenes.contains(path))
      continue;
    if (QFileInfo::exists(path)) {
      _unopenedScenes.push_back(path);
      PH_LOG_WARN("The scene '{}' the editor was left with did not open; it "
                  "stays in the session for the next launch",
                  raw);
    } else {
      PH_LOG_WARN("The scene '{}' the editor was left with no longer exists",
                  raw);
    }
  }

  // Then the ones the project says it opens at launch: a show machine's
  // scenes, whatever became of its session.
  if (withLaunchScenes)
    if (const auto *launch = PhSettingsServer::section<PhLaunchSettings>())
      for (const auto &scene : launch->scenes) {
        const QString path = QString::fromStdString(
            PhEditorSessionBackend::scenePathFromSaved(scene));
        if (!_sceneEntries.count(path))
          openSceneAsset(path);
        if (!_sceneEntries.count(path))
          PH_LOG_ERROR("The scene '{}' this project opens at launch did not "
                       "open (Settings > Project > Scenes at Launch)",
                       scene);
      }

  if (!active.isEmpty())
    openSceneAsset(active); // raises the tab when already open

  // Restore outliner expansion, dropping keys of scenes that didn't reopen.
  // Keys are "scene:<name>" or "<name>:<kind>:<id>" with name = asset path.
  QStringList expandedKeys;
  for (const auto &raw : _session.scenes.expanded) {
    const QString key = QString::fromStdString(raw);
    for (const auto &[path, entry] : _sceneEntries)
      if (key == "scene:" + path || key.startsWith(path + ":")) {
        expandedKeys.push_back(key);
        break;
      }
  }
  _outlinerModel->setExpandedKeys(expandedKeys);

  _suspendScenePersist = false;
}

void PhMainWindow::setLaunchScenes(const std::vector<std::string> &assetPaths) {
  auto &settings = PhEditor::engine().getSubsystem<PhSettingsServer>();
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  if (!launch)
    return;
  std::vector<std::string> scenes;
  for (const auto &path : assetPaths)
    scenes.push_back(PhEditorSessionBackend::savedScenePath(path));
  launch->scenes = std::move(scenes);
  settings.notifyChanged(PhTypeRegistry::getType<PhLaunchSettings>(), "scenes");
  settings.saveScope(PhSettingsScope::Project);
}

void PhMainWindow::setupWorkbenchRequests() {
  // Off the stack of the click: each opens a dialog or a menu, and what they
  // do rebuilds the bar the click is still being delivered to.
  connect(_editorState, &PhEditorState::dockWorkbenchRequested, this,
          [this] { _workbenches->setCurrent(_dockWorkbenches->current()); });
  connect(_editorState, &PhEditorState::newWorkbenchRequested, this,
          &PhMainWindow::newWorkbench, Qt::QueuedConnection);
  connect(
      _editorState, &PhEditorState::workbenchMenuRequested, this,
      [this](const QString &id) {
        if (!_dockWorkbenches->contains(id))
          return;
        auto *menu = new QMenu(this);
        addWorkbenchActions(menu, id);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->popup(QCursor::pos());
      },
      Qt::QueuedConnection);
  // Written at once: what a session's own layouts became is about to go from
  // the session.
  connect(_dockWorkbenches, &PhDockWorkbenches::savedChanged, this, [this] {
    if (auto *ui = phUiState()) {
      ui->dockWorkbenches = _dockWorkbenches->saved();
      phFlushUiState();
    }
  });
}

void PhMainWindow::addWorkbenchActions(QMenu *menu, const QString &id) {
  const bool hasProject = !_phantomTomlPath.isEmpty();
  // What changes how the panels are now, which is the project's to keep.
  const auto rearrange = [&](const QString &text, auto change) {
    menu->addAction(text, this,
                    [this, id, change] {
                      (_dockWorkbenches->*change)(id);
                      persistOpenScenes();
                    })
        ->setEnabled(hasProject);
  };
  rearrange(tr("Save Arrangement"), &PhDockWorkbenches::keepAsStart);
  rearrange(tr("Reset to Saved Arrangement"), &PhDockWorkbenches::reset);
  rearrange(tr("Reset to Default Arrangement"),
            &PhDockWorkbenches::resetToDefault);

  menu->addSeparator();
  menu->addAction(tr("Duplicate..."), this,
                  [this, id] {
                    const QString title =
                        askWorkbenchTitle(tr("Duplicate Workbench"),
                                          _dockWorkbenches->freeTitle(
                                              _dockWorkbenches->title(id)));
                    if (!title.isEmpty())
                      showNewWorkbench(_dockWorkbenches->duplicate(id, title));
                  })
      ->setEnabled(hasProject);
  if (!_dockWorkbenches->isOwn(id))
    return;
  menu->addAction(tr("Rename..."), this, [this, id] {
    const QString title =
        askWorkbenchTitle(tr("Rename Workbench"), _dockWorkbenches->title(id));
    if (!title.isEmpty())
      _dockWorkbenches->rename(id, title);
  });
  menu->addAction(tr("Delete..."), this, [this, id] {
    if (QMessageBox::question(
            this, tr("Delete Workbench"),
            tr("Delete the workbench \"%1\"? It goes from every project; "
               "the panels and the scenes stay.")
                .arg(_dockWorkbenches->title(id)),
            QMessageBox::Yes | QMessageBox::Cancel,
            QMessageBox::Cancel) != QMessageBox::Yes)
      return;
    _dockWorkbenches->remove(id);
    persistOpenScenes();
  });
}

QString PhMainWindow::askWorkbenchTitle(const QString &caption,
                                        const QString &title) {
  bool ok = false;
  const QString answer = QInputDialog::getText(this, caption, tr("Name:"),
                                               QLineEdit::Normal, title, &ok);
  return ok ? answer.trimmed() : QString();
}

void PhMainWindow::newWorkbench() {
  if (_phantomTomlPath.isEmpty())
    return;
  const QString title = askWorkbenchTitle(
      tr("New Workbench"), _dockWorkbenches->freeTitle(tr("Workbench")));
  if (!title.isEmpty())
    showNewWorkbench(_dockWorkbenches->create(title));
}

void PhMainWindow::showNewWorkbench(const QString &id) {
  _workbenches->setCurrent(id);
  persistOpenScenes();
}

void PhMainWindow::refreshEditorState() {
  auto &engine = PhEditor::engine();
  QVariantList recent;
  for (const PhRecentProject &project : engine.recentProjects())
    recent.push_back(QVariantMap{{"name", QString::fromStdString(project.name)},
                                 {"path", QString::fromStdString(project.root)},
                                 {"exists", project.exists}});
  _editorState->setRecentProjects(recent);

  QVariantList templates;
  for (const PhProjectTemplate &entry : engine.projectTemplates())
    templates.push_back(
        QVariantMap{{"id", QString::fromStdString(entry.id)},
                    {"name", QString::fromStdString(entry.name)},
                    {"description", QString::fromStdString(entry.description)},
                    {"plugin", QString::fromStdString(entry.plugin)}});
  _editorState->setTemplates(templates);
  // Beside the projects opened before, or else among the documents rather
  // than loose in the home folder.
  const bool browsedBefore = phUiState() && !phUiState()->lastBrowseDir.empty();
  _editorState->setNewProjectLocation(
      browsedBefore ? lastBrowseDir()
                    : QStandardPaths::writableLocation(
                          QStandardPaths::DocumentsLocation));

  const PhProject *project = engine.project();
  _editorState->setProject(
      project != nullptr,
      project ? QString::fromStdString(project->name()) : QString(),
      project ? QString::fromStdString(project->root()) : QString());
  _workbenches->setProjectOpen(project != nullptr);
  refreshProjectScenes();
  refreshSceneStates();
  scheduleStartPanelSync();
}

void PhMainWindow::refreshSceneStates() {
  QVariantMap states;
  for (const auto &info :
       PhEditor::engine().getSubsystem<PhSceneServer>().sceneInfos()) {
    // A model is never played: no controls to play it with.
    const char *state = info.plays ? "Stopped" : "Model";
    if (info.state == PhScene::SceneState::Running)
      state = "Running";
    else if (info.state == PhScene::SceneState::Paused)
      state = "Paused";
    states.insert(QString::fromStdString(info.id), QString(state));
  }
  _editorState->setSceneStates(states);
}

void PhMainWindow::controlScenePlayback(const QString &sceneId,
                                        const QString &action) {
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  const std::string id = sceneId.toStdString();
  const auto state = ss.findSceneStateForId(id);
  if (!state)
    return;
  if (action == "play") {
    if (*state == PhScene::SceneState::Paused)
      ss.resumeScene(id);
    else
      ss.startScene(id);
  } else if (action == "pause") {
    ss.pauseScene(id);
  } else if (action == "stop") {
    ss.stopScene(id);
  } else if (action == "step") {
    ss.stepScene(id);
  }
  // The state signal says it too, but from the scene's thread and later.
  refreshSceneStates();
}

void PhMainWindow::refreshProjectScenes() {
  auto &as = PhEditor::engine().getSubsystem<PhAssetServer>();

  // The engine's kinds first, in the order they are usually reached for; a
  // plugin's after them.
  static const QStringList kOrder = {"Scene3d", "Scene2d", "SceneComposite",
                                     "GraphScene"};
  QStringList typeNames;
  for (const std::string &name : as.availableAssetTypes())
    if (PhAssetTypes::describe(name).isScene)
      typeNames << QString::fromStdString(name);
  std::ranges::stable_sort(typeNames, {}, [](const QString &name) {
    const qsizetype at = kOrder.indexOf(name);
    return at < 0 ? kOrder.size() : at;
  });
  QVariantList types;
  for (const QString &name : typeNames) {
    const PhAssetTypeDesc &desc = PhAssetTypes::describe(name.toStdString());
    const PhTypeInfo *type = PhTypeRegistry::findType(name.toStdString());
    types.push_back(QVariantMap{
        {"type", name},
        {"name", _assetModel->displayTypeName(name)},
        {"description",
         type ? QString::fromStdString(type->meta(PhMeta::Description))
              : QString()},
        {"icon", QString::fromStdString(desc.icon)},
        {"color", QString::fromStdString(desc.color)}});
  }
  _editorState->setSceneTypes(types);

  // The project's own, not a plugin's: those open read-only.
  QVariantList scenes;
  const QString root = _assetModel->rootPath();
  if (PhEditor::engine().project() && !root.isEmpty()) {
    const QDir rootDir(root);
    for (const std::string &path : as.assetPaths()) {
      const QString assetPath = QString::fromStdString(path);
      const PhAsset *asset = as.findByPath(path);
      if (!asset || !assetPath.startsWith(root + u'/'))
        continue;
      const PhAssetTypeDesc &desc = PhAssetTypes::describe(*asset);
      if (!desc.isScene)
        continue;
      QString name = rootDir.relativeFilePath(assetPath);
      name.chop(QStringLiteral(".asset").size());
      scenes.push_back(
          QVariantMap{{"name", name},
                      {"path", assetPath},
                      {"icon", QString::fromStdString(desc.icon)},
                      {"color", QString::fromStdString(desc.color)}});
    }
  }
  _editorState->setScenes(scenes);
}

void PhMainWindow::createSceneAsset(const QString &typeName) {
  const QString root = _assetModel->rootPath();
  if (!PhEditor::engine().project() || root.isEmpty())
    return;
  auto &as = PhEditor::engine().getSubsystem<PhAssetServer>();
  const std::string base = as.uniqueNewAssetName(
      typeName.toStdString(), root.toStdString(),
      _assetModel->defaultAssetName(typeName).toStdString());
  const QString path = QDir(root).filePath(QString::fromStdString(base) +
                                           QStringLiteral(".asset"));
  if (!as.createAsset(typeName.toStdString(), path.toStdString())) {
    QMessageBox::warning(this, tr("New Scene"),
                         tr("Could not make the scene:\n%1").arg(path));
    return;
  }
  _assetModel->refresh();
  refreshProjectScenes();
  openSceneAsset(path);
}

void PhMainWindow::scheduleStartPanelSync() {
  if (std::exchange(_startSyncQueued, true))
    return;
  QTimer::singleShot(0, this, [this] {
    _startSyncQueued = false;
    syncStartPanel();
  });
}

void PhMainWindow::syncStartPanel() {
  DockPanel *start = _dockManager->panel(kStartPanel);
  if (!start)
    return;
  const bool documentOpen =
      std::ranges::any_of(_documentHistory, [this](const QString &id) {
        const DockPanel *panel = _dockManager->panel(id);
        return panel && panel->isOpen();
      });
  const bool wanted = PhEditor::engine().project() && !documentOpen;
  if (wanted == start->isOpen())
    return;
  if (wanted) {
    // Where the documents were, so that the next one opens there too.
    start->setDefaultPlacement(documentPlacement({}));
    _dockManager->openPanel(kStartPanel);
  } else {
    _dockManager->closePanel(kStartPanel);
  }
}

QString PhMainWindow::lastBrowseDir() const {
  const QString saved = phUiState()
                            ? QString::fromStdString(phUiState()->lastBrowseDir)
                            : QString();
  if (!saved.isEmpty() && QFileInfo::exists(saved))
    return saved;
  return QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
}

bool PhMainWindow::loadSession(const QString &path) {
  // No theme here any more: it is a preference of this user, not of whichever
  // project happens to be open, so it is already in force from startup.
  return PhEditorSessionBackend::load(_session, path.toStdString());
}

bool PhMainWindow::saveSession(const QString &path) const {
  return PhEditorSessionBackend::save(_session, path.toStdString());
}

void PhMainWindow::resizeEvent(QResizeEvent *event) {
  QMainWindow::resizeEvent(event);
  // The size the window was shown at, if it was waiting for it.
  drawAtShownSize();
}

QQuickWidget *PhMainWindow::createQuickWidget(bool isolated) {
  QQuickWidget *qw = nullptr;
  if (isolated) {
    qw = new QQuickWidget();
    prepareQmlEngine(qw->engine());
    publishSharedContext(qw->rootContext(), _editorState);
  } else {
    if (!_qmlEngine) {
      _qmlEngine = std::make_unique<QQmlEngine>();
      prepareQmlEngine(_qmlEngine.get());
      publishSharedContext(_qmlEngine->rootContext(), _editorState);
    }
    qw = new QQuickWidget(_qmlEngine.get(), nullptr);
  }
  qw->setResizeMode(QQuickWidget::SizeRootObjectToView);
  qw->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  // Clear to what Qt's Direct3D 12 backend bakes into the widget's offscreen
  // target: anything else is a mismatched clear, which the debug layer (on for
  // the engine's device, so for the whole process) warns about on every frame
  // of every panel. Invisible either way -- each panel's QML paints its own
  // background over all of it.
  qw->setClearColor(Qt::transparent);
  qw->installEventFilter(new PhQuickWidgetFocusFilter(qw));
  return qw;
}

DockPanel *PhMainWindow::createDocumentPanel(const QString &id,
                                             const QString &title,
                                             const QString &iconName,
                                             QQuickWidget *content) {
  // Never a second panel of one id: whatever is left of an earlier one goes.
  if (_dockManager->hasPanel(id))
    _dockManager->unregisterPanel(
        id, QFlexDock::DockManager::PlacementMemory::Forget);
  DockPanel *panel = _dockManager->registerPanel(id, content, title);
  // Documents dock anywhere: which of them was worked in last is what the
  // rest of the editor follows.
  _documentHistory.append(id);
  panel->setDefaultPlacement(documentPlacement(id));
  // A closed document is gone, not put away: closing it is the editor's to do
  // (closeSceneByPath, closeTextDocument).
  panel->setClosesOnRequest(false);
  applyPanelIcon(panel, iconName);
  return panel;
}

DockPanel *PhMainWindow::createScenePanel(const QString &id,
                                          const QString &title,
                                          const QString &iconName,
                                          QQuickWidget *content) {
  DockPanel *panel = createDocumentPanel(id, title, iconName, content);
  // By the panel, not by the path of today: a rename moves the scene's entry.
  connect(panel, &DockPanel::closeRequested, this,
          [this, panel] { requestCloseScene(scenePathFor(panel)); });
  return panel;
}

void PhMainWindow::showDocumentPanel(DockPanel *panel) {
  // Where a restored layout kept a place for it, or among the documents as
  // they are now.
  panel->setDefaultPlacement(documentPlacement(panel->id()));
  _dockManager->openPanel(panel->id());
  // Said outright: opening activates the panel only while the window has the
  // user's attention.
  setCurrentDocument(panel->id());
  refreshSceneStates();
}

QFlexDock::DockPlacement
PhMainWindow::documentPlacement(const QString &except) const {
  // A tab beside the document worked in last, wherever it was docked...
  for (const QString &id : _documentHistory) {
    const DockPanel *panel = id == except ? nullptr : _dockManager->panel(id);
    if (panel && panel->isOpen() && !panel->isAutoHidden())
      return besidePanel(id, DockArea::Center);
  }
  // ...or in the Start page's place, which goes once a document is open...
  if (const DockPanel *start = _dockManager->panel(kStartPanel);
      start && start->isOpen() && !start->isAutoHidden())
    return besidePanel(kStartPanel, DockArea::Center);
  // ...or above the tool tabs, where the default arrangement has room.
  return besidePanel(kLogPanel, DockArea::Top, 0.75);
}

void PhMainWindow::putPanelsAway() { _dockManager->closePanels(_panelIds); }

DockPanel *
PhMainWindow::createPanel(const QString &id, const QString &title,
                          const QString &qmlFile,
                          const QList<QPair<QString, QObject *>> &props,
                          const QFlexDock::DockPlacement &placement) {
  // Fixed panels: their context objects are editor-wide singletons, so the
  // shared engine's root context can carry them.
  auto *qw = createQuickWidget();
  auto *ctx = qw->rootContext();
  for (const auto &[name, obj] : props)
    ctx->setContextProperty(name, obj);

  qw->setSource(QUrl(qmlFile));

  // Straight to stderr, not qDebug: the app routes Qt logging into the
  // in-app Log panel, so a panel that fails to load would report its
  // failure into a panel that may itself have failed to load.
  if (qw->status() == QQuickWidget::Error)
    for (const auto &e : qw->errors())
      fprintf(stderr, "[QML:%s] %s\n", qPrintable(title),
              qPrintable(e.toString()));

  DockPanel *panel = _dockManager->registerPanel(id, qw, title);
  panel->setDefaultPlacement(placement);
  applyPanelIcon(panel, panelIconName(id));
  // Every fixed panel is listed: this is what the Window menu is built from,
  // so a panel missing from it could be closed and never reopened.
  _panelIds.append(id);
  endWaitsOfHiddenPanels();
  return panel;
}
