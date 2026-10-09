#include "PhMainWindow.hpp"
#include "PhAboutDialog.hpp"
#include "PhAgentModel.hpp"
#include "PhAssetBrowserModel.hpp"
#include "PhAssetTreeModel.hpp"
#include "PhCameraPreview.hpp"
#include "PhCommandHistoryModel.hpp"
#include "sceneflow/PhSceneFlowModel.hpp"
#include "window/PhTrayMode.hpp"
#include "PhConsoleModel.hpp"
#include "PhEditor.hpp"
#include "PhEditorSessionBackend.hpp"
#include "PhEditorState.hpp"
#include "PhEditorUiState.hpp"
#include "PhGraphModel.hpp"
#include "PhIconProvider.hpp"
#include "PhLiveImageProvider.hpp"
#include "PhLogPanelModel.hpp"
#include "PhLspClient.hpp"
#include "PhMcpSettings.hpp"
#include "PhOutlinerModel.hpp"
#include "PhPropertyModel.hpp"
#include "PhQtLogSink.hpp"
#include "PhScene2dView.hpp"
#include "PhScene3dView.hpp"
#include "PhSceneView.hpp"
#include "PhSelectionModel.hpp"
#include "PhSequencerModel.hpp"
#include "PhSettingsDialog.hpp"
#include "PhTextEditorModel.hpp"
#include "PhTheme.hpp"
#include "PhTimelineModel.hpp"
#include <PhAssetServer.hpp>
#include <PhAssetTypeDesc.hpp>
#include <PhCameraComponent3d.hpp>
#include <PhCanvasComponent2d.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhGraphArchive.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphScene.hpp>
#include <PhGridRendererComponent3d.hpp>
#include <PhLog.hpp>
#include <PhMcpServer.hpp>
#include <PhMeta.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhPreviewServer.hpp>
#include <PhPropertyInfo.hpp>
#include <PhResourceServer.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScriptEditorSettings.hpp>
#include <PhScriptHost.hpp>
#include <PhScriptStubGenerator.hpp>
#include <PhScriptToolingConfig.hpp>
#include <PhScriptingServer.hpp>
#include <PhSettingsServer.hpp>
#include <QApplication>
#include <utility>
#include <PhTextResource.hpp>
#include <PhTypeInfo.hpp>
#include <PhVector.hpp>
#include <QAction>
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
#include <QPainterPath>
#include <QPalette>
#include <QProcess>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWidget>
#include <QResizeEvent>
#include <QShortcut>
#include <QShowEvent>
#include <QSizePolicy>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringList>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>
#include <QWindow>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "DockAreaWidget.h"
#include "DockManager.h"
#include "DockSplitter.h"
#include "DockWidget.h"
#include "DockWidgetTab.h"
#include "ads_globals.h"

namespace {

// ADS normally follows QApplication::focusChanged, but clicking a dock tab
// updates ADS's focused dock without moving QWidget focus. If focus was already
// in another QQuickWidget, clicking that QML panel again emits no focusChanged
// signal and leaves the ADS focus frame on the tab-selected dock. Synchronize
// the dock explicitly at the QQuickWidget mouse boundary.
class PhQuickWidgetFocusFilter : public QObject {
public:
  using QObject::QObject;

protected:
  bool eventFilter(QObject *o, QEvent *e) override {
    if (e->type() == QEvent::MouseButtonPress) {
      auto *qw = qobject_cast<QQuickWidget *>(o);
      clearFieldFocusOutsidePress(qw, static_cast<QMouseEvent *>(e));
      auto *dock =
          qw ? ads::internal::findParent<ads::CDockWidget *>(qw) : nullptr;
      if (dock)
        if (auto *dockManager = dock->dockManager())
          dockManager->setDockWidgetFocused(dock);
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
  // plain Tab moves the dock focus and never reaches the QML scene. This filter
  // sits on the QQuickWidget, ahead of that, and gives QML first refusal:
  // accepted (a panel bound Tab to something, e.g. the 2D viewport's
  // Select/Edit toggle) means consume it, otherwise traversal proceeds as
  // usual. Returns true when the event was consumed.
  static bool offerTabToQml(QObject *o, QEvent *e) {
    auto *key = static_cast<QKeyEvent *>(e);
    if (key->key() != Qt::Key_Tab && key->key() != Qt::Key_Backtab)
      return false;
    // Ctrl/Alt+Tab belong to the window manager and the dock switcher.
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

// Per-scene threaded runtimes are the default: each opened scene runs on its
// own runtime thread. Set PH_SCENE_THREADED=0 to opt out (fall back to driving
// the scenes from the editor frame loop). Must be applied before start().
bool sceneThreadingEnabled() {
  static const bool enabled = [] {
    const char *v = std::getenv("PH_SCENE_THREADED");
    return !(v && std::string_view(v) == "0");
  }();
  return enabled;
}

void applySceneThreadingPolicy(const std::shared_ptr<PhSceneRuntime> &runtime) {
  if (runtime && sceneThreadingEnabled())
    runtime->setThreaded(true);
}

// OBS-style panel chrome painted on top of an ADS dock area: the area stays
// rectangular (tiles cleanly), and the content is inset by a padding and given
// anti-aliased rounded corners. The overlay fills the area with the backdrop
// colour except for a rounded inset "hole" that reveals the content beneath —
// this masks the opaque QQuickWidget's square edges with AA (QSS border-radius
// can't, and a 1-bit QRegion mask aliases). When the area is focused it also
// strokes a rounded accent border along the inset. Transparent to mouse input;
// kept on top and sized to its parent area.
class PhPanelOverlay : public QWidget {
public:
  // All geometry and colour comes from the theme (metric.panel.* / color.*) so
  // the panel chrome, the dock stylesheet and the QML panels stay in step.
  // metric.panel.focusInset is the distance from the panel's outer edge to the
  // focus accent border; being smaller than padding puts the border outside
  // the content with a (padding - focusInset) px gap rather than hugging it.
  PhPanelOverlay(QWidget *area, PhTheme *theme) : QWidget(area) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
    setGeometry(area->rect());
    area->installEventFilter(this);
    if (theme) {
      readTokens(theme);
      connect(theme, &PhTheme::changed, this, [this, theme] {
        readTokens(theme);
        update();
      });
    }
    raise();
    show();
  }

protected:
  void readTokens(PhTheme *theme) {
    _radius = theme->metric(QStringLiteral("panel.radius"), 6);
    _padding = theme->metric(QStringLiteral("panel.padding"), 4);
    _focusInset = theme->metric(QStringLiteral("panel.focusInset"), 1);
    // The backdrop fills the gutter between panels, so it must match the base
    // the QML panels sit on rather than palette(window).
    _backdrop =
        theme->color(QStringLiteral("background"), QColor(0x1e, 0x1e, 0x1e));
    _accent =
        theme->color(QStringLiteral("focusFrame"), QColor(0x5a, 0x7d, 0xa0));
  }

  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF full(rect());
    const QRectF inner =
        full.adjusted(_padding, _padding, -_padding, -_padding);
    if (inner.width() <= 0 || inner.height() <= 0)
      return;

    // Backdrop everywhere except the rounded inset hole (which shows content).
    QPainterPath outer;
    outer.addRect(full);
    QPainterPath hole;
    hole.addRoundedRect(inner, _radius, _radius);
    p.fillPath(outer.subtracted(hole), _backdrop);

    if (parentWidget() && parentWidget()->property("focused").toBool()) {
      // Draw the accent border further out than the content hole (concentric,
      // so the gap to the content is uniform) — keeps it clear of the inner
      // widgets.
      const qreal b = _focusInset;
      const QRectF border = full.adjusted(b, b, -b, -b);
      const qreal r = _radius + (_padding - _focusInset);
      QPen pen(_accent);
      pen.setWidthF(1.0);
      p.setPen(pen);
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(border.adjusted(0.5, 0.5, -0.5, -0.5), r, r);
    }
  }

  bool eventFilter(QObject *o, QEvent *e) override {
    if (o == parentWidget()) {
      switch (e->type()) {
      case QEvent::Resize:
        setGeometry(parentWidget()->rect());
        raise();
        break;
      case QEvent::ChildAdded:
        raise();
        break;
      // ADS toggles the area's dynamic `focused` property (then repolishes the
      // style) on focus change — repaint the accent border in response.
      case QEvent::DynamicPropertyChange:
      case QEvent::StyleChange:
        update();
        break;
      default:
        break;
      }
    }
    return QWidget::eventFilter(o, e);
  }

private:
  int _radius = 6;
  int _padding = 4;
  int _focusInset = 1;
  QColor _backdrop{0x1e, 0x1e, 0x1e};
  QColor _accent{0x5a, 0x7d, 0xa0};
};

// Bundled Tabler icon name for each fixed panel (empty = no tab icon).
QString dockIconName(const QString &title) {
  if (title == "Outliner")
    return "binary-tree";
  if (title == "Properties")
    return "adjustments";
  if (title == "Assets")
    return "folder";
  if (title == "Log")
    return "report";
  if (title == "History")
    return "history";
  if (title == "Console")
    return "terminal-2";
  if (title == "Mapping")
    return "layout-board-split";
  if (title == "Timeline")
    return "keyframe-align-horizontal";
  if (title == "Sequencer")
    return "stack";
  if (title == "Agent")
    return "message";
  if (title == "Scene Flow")
    return "sitemap";
  return {};
}

// Image providers and warning routing. Per engine, not per widget — panels
// that share an engine share these.
void prepareQmlEngine(QQmlEngine *engine) {
  PhIconProvider::install(engine);
  PhLiveImageProvider::install(engine);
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
  ctx->setContextProperty("editor", &PhEditor::getInstance());
  ctx->setContextProperty("theme", PhEditor::getInstance().theme());
  ctx->setContextProperty("editorState", editorState);
}

void applyDockIcon(ads::CDockWidget *dock, const QString &name) {
  if (!dock || name.isEmpty())
    return;
  auto *theme = PhEditor::getInstance().theme();
  const QColor tint =
      theme ? theme->color(QStringLiteral("icon")) : QColor(0xb4, 0xb8, 0xc2);
  dock->setIcon(PhIconProvider::icon(name, tint));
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

  if (node->getName() == name && node->hasFlag(PhNodeFlag::EditorOnly))
    out.push_back(node);

  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectNodesNamed(node->getChild(i), name, out);
}

void deleteDetachedNode(PhNode3d *node) {
  if (!node)
    return;
  if (auto *parent = node->getParent())
    parent->removeChild(node);
  delete node;
}

// Default editor camera framing for a fresh 3D scene: look down at the origin
// from a diagonal vantage point. The position keeps a norm of 5 (the same
// distance the controller's initTarget assumes) so the orbit pivot lands
// exactly on the origin.
PhVector3f defaultEditorCameraPosition() {
  return PhVector3f(1.0f, 1.0f, -1.0f).normalized() * 5.0f;
}
const PhVector3f kDefaultEditorCameraTarget(0.0f, 0.0f, 0.0f);

PhNode3d *createEditorCameraNode(const PhVector3f &position,
                                 const PhVector3f &target) {
  auto *camNode = new PhNode3d(kEditorCameraName);
  camNode->setFlags(kEditorCameraFlags);
  camNode->transform().setPosition(position);
  camNode->transform().lookAt(target);
  auto cam = std::make_shared<PhCameraComponent3d>();
  cam->setFlag(PhComponentFlag::EditorOnly);
  cam->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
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
  collectNodesNamed(scene.getRootNode(), kEditorCameraName, editorCameras);

  PhNode3d *keep = nullptr;
  for (auto *node : editorCameras)
    if (node->getComponent<PhCameraComponent3d>()) {
      keep = node;
      break;
    }

  if (!keep)
    keep = editorCameras.empty() ? createEditorCameraNode(position, target)
                                 : editorCameras.front();

  for (auto it = editorCameras.rbegin(); it != editorCameras.rend(); ++it) {
    auto *node = *it;
    if (node != keep)
      deleteDetachedNode(node);
  }

  if (keep) {
    if (!keep->getParent())
      scene.getRootNode()->addChild(keep);
    keep->setFlags(kEditorCameraFlags);
    keep->transform().setPosition(position);
    keep->transform().lookAt(target);
    auto *camera = keep->getComponent<PhCameraComponent3d>();
    if (!camera) {
      auto newCamera = std::make_shared<PhCameraComponent3d>();
      newCamera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
      keep->addComponent(newCamera);
      camera = newCamera.get();
    }
    camera->setFlag(PhComponentFlag::EditorOnly);
  }

  return keep;
}

void ensureSingleEditorGrid(PhScene3d &scene) {
  std::vector<PhNode3d *> editorGrids;
  collectNodesNamed(scene.getRootNode(), kEditorGridName, editorGrids);

  for (auto it = editorGrids.rbegin(); it != editorGrids.rend(); ++it)
    deleteDetachedNode(*it);

  auto *gridNode = new PhNode3d(kEditorGridName);
  gridNode->setFlags(kEditorGridFlags);
  auto grid = std::make_shared<PhGridRendererComponent3d>();
  grid->setFlag(PhComponentFlag::EditorOnly);
  gridNode->addComponent(grid);
  scene.getRootNode()->addChild(gridNode);
}

bool saveSceneToFile(PhScene &scene, const std::string &path) {
  scene.setAutoStart(scene.isRunning());
  switch (scene.getSceneType()) {
  case PhScene::SceneType::Scene2D:
    if (auto *scene2d = dynamic_cast<PhScene2d *>(&scene))
      return PhScene2dArchive::saveToFile(*scene2d, path);
    return false;
  case PhScene::SceneType::SceneGraph:
    if (auto *graphScene = dynamic_cast<PhGraphScene *>(&scene))
      return PhGraphArchive::saveToFile(*graphScene, path);
    return false;
  case PhScene::SceneType::Scene3D:
    if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene))
      return PhScene3dArchive::saveToFile(*scene3d, path);
    return false;
  case PhScene::SceneType::Custom:
    return false;
  }
  return false;
}

// Render a bundled Tabler icon for native widgets (the QML side uses the
// phicon image provider; the menu bar is native and needs a QIcon).
QIcon menuBarIcon(const QString &name, const QColor &color) {
  QImage img(32, 32, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QSvgRenderer renderer(QStringLiteral(":/icons/%1.svg").arg(name));
  if (renderer.isValid()) {
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    renderer.render(&p);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(img.rect(), color);
  }
  return QIcon(QPixmap::fromImage(img));
}

} // namespace

PhMainWindow::PhMainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle("Phantom Studio");
  setMinimumSize(1280, 720);
  setupMenuBar();

  setCentralWidget(new QWidget());

  _outlinerModel = new PhOutlinerModel(this);
  _outlinerModel->setSceneOrderProvider([this] { return sceneTabOrder(); });
  _propertyModel = new PhPropertyModel(this);
  _logModel = new PhLogPanelModel(this);
  _historyModel = new PhCommandHistoryModel(this);
  _sceneFlowModel = new PhSceneFlowModel(this);
  _consoleModel = new PhConsoleModel(this);
  _editorState = new PhEditorState(this);
  connect(_editorState, &PhEditorState::newProjectRequested, this,
          &PhMainWindow::newProject);
  connect(_editorState, &PhEditorState::openProjectRequested, this,
          &PhMainWindow::openProject);
  connect(_editorState, &PhEditorState::openRecentRequested, this,
          [this](const QString &path) {
            if (QFileInfo::exists(path))
              loadProject(path);
          });
  PhLog::addSink(std::make_shared<PhQtLogSink>(_logModel));

  _assetModel = new PhAssetBrowserModel(this);
  _assetTreeModel = new PhAssetTreeModel(_assetModel, this);
  auto &engine = PhEngine::getInstance();
  _assetModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _assetModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _assetModel->setPreviewServer(engine.getSubsystem<PhPreviewServer>());
  _outlinerModel->setSceneServer(engine.getSubsystem<PhSceneServer>());
  _outlinerModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _outlinerModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _outlinerModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  _propertyModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _propertyModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _propertyModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  _historyModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  const QString projectRoot = QString::fromStdString(engine.getProjectRoot());
  if (!projectRoot.isEmpty()) {
    _assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
  }
  connect(_assetModel, &PhAssetBrowserModel::sceneAssetActivated, this,
          &PhMainWindow::openSceneAsset);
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
          });
  connect(_assetTreeModel, &PhAssetTreeModel::expandedPathsChanged, this,
          &PhMainWindow::schedulePersist);
  // Single point that turns a selection into Inspector content + a raised
  // scene tab. Every panel/viewport reports its picks to _selection and
  // reflects the result itself, so this is the only place that fans selection
  // out to the Inspector — adding a new scene type needs no change here.
  _timelineModel = new PhTimelineModel(this);
  _timelineModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  _sequencerModel = new PhSequencerModel(this);
  _sequencerModel->setCommandServer(engine.getSubsystem<PhCommandServer>());

  _selection = new PhSelectionModel(this);
  _outlinerModel->setSelectionModel(_selection);
  connect(_selection, &PhSelectionModel::changed, this,
          [this](const PhSelectionModel::Selection &sel) {
            activateSceneForId(sel.sceneId);
            _timelineModel->setSelection(sel);
            _sequencerModel->setSelection(sel);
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
  connect(_outlinerModel, &PhOutlinerModel::requestRenameScene, this,
          &PhMainWindow::renameSceneByPath);
  connect(_outlinerModel, &PhOutlinerModel::requestMoveScene, this,
          &PhMainWindow::moveSceneInOrder);
  connect(_propertyModel, &PhPropertyModel::node2dChanged, this, [this]() {
    if (_activeView)
      _activeView->update();
  });
  connect(_propertyModel, &PhPropertyModel::sceneChanged, this,
          [this]() { _outlinerModel->refreshData(); });
  connect(_propertyModel, &PhPropertyModel::assetsChanged, this,
          [this]() { _assetModel->refresh(); });
  connect(_propertyModel, &PhPropertyModel::scriptEditRequested, this,
          &PhMainWindow::openObjectScriptEditor);
  // Inspector edits (lock/active/name/...) must mirror into the Outliner, and
  // Outliner edits back into the Inspector, so both views of one object agree.
  for (auto sig :
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::node2dChanged,
        &PhPropertyModel::objectChanged})
    connect(_propertyModel, sig, this,
            [this]() { _outlinerModel->refreshData(); });
  connect(_outlinerModel, &PhOutlinerModel::objectEdited, this,
          [this]() { _propertyModel->refreshSelection(); });

  // Undo/Redo shortcuts
  auto *undoShortcut = new QShortcut(QKeySequence::Undo, this);
  connect(undoShortcut, &QShortcut::activated, this, [&engine]() {
    if (auto *cs = engine.getSubsystem<PhCommandServer>())
      cs->undo();
  });
  auto *redoShortcut = new QShortcut(QKeySequence::Redo, this);
  connect(redoShortcut, &QShortcut::activated, this, [&engine]() {
    if (auto *cs = engine.getSubsystem<PhCommandServer>())
      cs->redo();
  });

  // Highlight the panel that currently has focus so it's clear which one edits
  // act on. FocusHighlighting must be set before the manager is constructed (it
  // selects the focus stylesheet and creates the focus controller). ADS styles
  // the focused tab + a title-bar underline natively; we add an accent frame
  // around the whole dock area (tab bar included) via an overlay, since the
  // dock area's 0-margin layout hides any QSS border behind the content.
  ads::CDockManager::setConfigFlag(ads::CDockManager::FocusHighlighting, true);
  // No per-tab close button: keeps every tab the same width (the active tab no
  // longer grows to fit a button, so switching tabs doesn't resize them). The
  // dock area's corner close button instead closes the current tab.
  ads::CDockManager::setConfigFlag(ads::CDockManager::ActiveTabHasCloseButton,
                                   false);
  ads::CDockManager::setConfigFlag(
      ads::CDockManager::DockAreaCloseButtonClosesTab, true);
  // ...and let a middle-click close a tab, since there's no per-tab button.
  ads::CDockManager::setConfigFlag(
      ads::CDockManager::MiddleMouseButtonClosesTab, true);
  // Don't undock a widget on a double-click of its tab or title bar; floating
  // should only happen via an explicit drag.
  ads::CDockManager::setConfigFlag(ads::CDockManager::DoubleClickUndocksWidget,
                                   false);
  _dockManager = new ads::CDockManager(this);

  // Soften every panel with an OBS-style inset rounded content area + focus
  // accent (see PhPanelOverlay). Connected before the docks are added so the
  // initial areas are covered; restoreState() re-emits dockAreaCreated.
  connect(_dockManager, &ads::CDockManager::dockAreaCreated, this,
          [this](ads::CDockAreaWidget *area) {
            if (area)
              new PhPanelOverlay(area, theme());
          });

  // Taller tabs with vertically-centred content. ADS pins the tab layout's
  // top/bottom margins to 0 (and ignores QSS vertical padding / min-height
  // centring), so set symmetric margins on the tab layout in code instead.
  // Per dock widget (not per area) so tabs added to an existing area are
  // covered too. CDockWidget::tabWidget() creates the tab on demand, so this
  // runs synchronously — deferring it to the event loop made every tab visibly
  // resize a frame after the window appeared.
  connect(_dockManager, &ads::CDockManager::dockWidgetAdded, this,
          [this](ads::CDockWidget *dw) { applyTabMetrics(dw); });

  applyDockTheme();
  // Re-theme in place when the theme changes: no restart, and the QML panels
  // rebind off the same tokens.
  if (auto *th = theme())
    connect(th, &PhTheme::changed, this, [this] {
      applyDockTheme();
      for (auto *dw : _dockManager->dockWidgetsMap())
        applyTabMetrics(dw);
    });

  auto *hierarchyDock =
      createPanelDock("Outliner", "qrc:/src/outliner/OutlinerPanel.qml",
                      {{"outlinerModel", _outlinerModel},
                       {"propertyModel", _propertyModel},
                       {"assetModel", _assetModel}});
  if (auto *qw = qobject_cast<QQuickWidget *>(hierarchyDock->widget()))
    qw->setAcceptDrops(true);

  // Placeholder dock: hidden tab, hosts the welcome page while no project is
  // open and otherwise serves as an empty viewport background.
  _placeholderDock = _dockManager->createDockWidget("Viewport");
  auto *welcomeWidget = createQuickWidget();
  welcomeWidget->setSource(QUrl("qrc:/src/welcome/WelcomePanel.qml"));
  _placeholderDock->setWidget(welcomeWidget);
  _placeholderDock->setFeatures(ads::CDockWidget::NoTab |
                                ads::CDockWidget::NoDockWidgetFeatures);

  auto *propertiesDock =
      createPanelDock("Properties", "qrc:/src/property/PropertiesPanel.qml",
                      {{"propertyModel", _propertyModel}});

  auto *assetDock = createPanelDock(
      "Assets", "qrc:/src/asset/AssetPanel.qml",
      {{"assetModel", _assetModel}, {"assetTreeModel", _assetTreeModel}});
  if (auto *qw = qobject_cast<QQuickWidget *>(assetDock->widget()))
    qw->setAcceptDrops(true);

  auto *logDock = createPanelDock("Log", "qrc:/src/log/LogPanel.qml",
                                  {{"logModel", _logModel}});
  _logDock = logDock;
  connect(_logModel, &PhLogPanelModel::sourceRequested, this,
          &PhMainWindow::openSourceLocation);
  // Counted only while the panel is out of sight: an error the user watched
  // arrive needs no reminder.
  connect(_logModel, &PhLogPanelModel::errorAppended, this, [this] {
    if (_logDock->widget() && _logDock->widget()->isVisible())
      return;
    // The icon is re-rendered only when the dot appears; a burst of errors
    // just moves the count.
    if (++_unseenLogErrors == 1)
      updateLogDockBadge();
    else if (auto *tab = _logDock->tabWidget())
      tab->setToolTip(tr("%n unread error(s)", nullptr, _unseenLogErrors));
  });
  connect(logDock, &ads::CDockWidget::visibilityChanged, this,
          [this](bool visible) {
            if (visible && _unseenLogErrors > 0) {
              _unseenLogErrors = 0;
              updateLogDockBadge();
            }
          });
  connect(_logModel, &PhLogPanelModel::levelCountsChanged, this, [this] {
    if (_unseenLogErrors > 0 && _logModel->errorCount() == 0) {
      _unseenLogErrors = 0;
      updateLogDockBadge();
    }
  });

  auto *historyDock =
      createPanelDock("History", "qrc:/src/history/CommandHistoryPanel.qml",
                      {{"historyModel", _historyModel}});

  auto *consoleDock =
      createPanelDock("Console", "qrc:/src/console/ConsolePanel.qml",
                      {{"consoleModel", _consoleModel}});

  auto *timelineDock =
      createPanelDock("Timeline", "qrc:/src/timeline/TimelinePanel.qml",
                      {{"timelineModel", _timelineModel}});
  auto *sequencerDock =
      createPanelDock("Sequencer", "qrc:/src/timeline/SequencerPanel.qml",
                      {{"sequencerModel", _sequencerModel}});
  auto *sceneFlowDock =
      createPanelDock("Scene Flow", "qrc:/src/sceneflow/SceneFlowPanel.qml",
                      {{"sceneFlowModel", _sceneFlowModel}});

  // Script files edited outside the editor. A second is well under the
  // "did it take?" threshold and costs a stat per watched file.
  auto *scriptReloadTimer = new QTimer(this);
  scriptReloadTimer->setInterval(1000);
  connect(scriptReloadTimer, &QTimer::timeout, this,
          &PhMainWindow::pollScriptReloads);
  scriptReloadTimer->start();

  _agentModel = new PhAgentModel(_selection, this);
  auto *agentDock = createPanelDock("Agent", "qrc:/src/agent/AgentPanel.qml",
                                    {{"agentModel", _agentModel}});
  // Files and assets are attached by dropping them on the conversation; a
  // QQuickWidget delivers no drag to its scene until it takes them itself.
  if (auto *qw = qobject_cast<QQuickWidget *>(agentDock->widget()))
    qw->setAcceptDrops(true);

  _viewportArea =
      _dockManager->addDockWidget(ads::CenterDockWidgetArea, _placeholderDock);
  _dockManager->addDockWidget(ads::LeftDockWidgetArea, hierarchyDock,
                              _viewportArea);
  _dockManager->addDockWidget(ads::RightDockWidgetArea, propertiesDock,
                              _viewportArea);
  auto *assetsArea = _dockManager->addDockWidget(ads::BottomDockWidgetArea,
                                                 assetDock, _viewportArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, logDock, assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, historyDock,
                              assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, consoleDock,
                              assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, timelineDock,
                              assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, sequencerDock,
                              assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, sceneFlowDock,
                              assetsArea);
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, agentDock, assetsArea);
  // Tabbing raises the last added dock; the browser is the everyday tab.
  assetDock->setAsCurrentTab();

  // Every fixed panel belongs here: this is the list the Window menu is built
  // from, so a panel missing from it can be closed and never reopened.
  _panelDocks = {hierarchyDock, propertiesDock, assetDock,
                 logDock,       historyDock,    consoleDock,
                 timelineDock,  sequencerDock,  sceneFlowDock,
                 agentDock};
  _outlinerDock = hierarchyDock;
  _assetsDock = assetDock;
  setupWindowMenu();
  setupHelpMenu();

  connect(_viewportArea, &ads::CDockAreaWidget::currentChanged, this,
          &PhMainWindow::onViewportAreaCurrentChanged);

  // Baseline for "Reset Layout": the freshly assembled default arrangement.
  _defaultLayoutState = _dockManager->saveState();
  setupLayoutButton();

  // Structural layout changes (dock/undock/float) auto-save the session.
  // Splitter resizes have no signal; they are captured on app close instead.
  connect(_dockManager, &ads::CDockManager::dockAreaCreated, this,
          [this](ads::CDockAreaWidget *) { persistOpenScenes(); });
  connect(_dockManager, &ads::CDockManager::dockWidgetRemoved, this,
          [this](ads::CDockWidget *) { persistOpenScenes(); });
  connect(_dockManager, &ads::CDockManager::floatingWidgetCreated, this,
          [this](ads::CFloatingDockContainer *) { persistOpenScenes(); });

  // Dock layouts are saved relative to the window, so restore its geometry
  // before any layout state gets applied.
  if (const auto *ui = phUiState())
    restoreGeometry(
        QByteArray::fromBase64(QByteArray::fromStdString(ui->windowGeometry)));

  const QString lastProject =
      phUiState() ? QString::fromStdString(phUiState()->lastProjectPath)
                  : QString();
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
  if (!lastProject.isEmpty() && QFileInfo::exists(lastProject)) {
    _startupModePending = !_launchMode.has_value();
    loadProject(lastProject);
  }

  refreshEditorState();

  // Host the MCP server so external AI tools can drive the editor.
  applyMcpConfig();

  // Editing the MCP settings takes effect at once, like every other setting.
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    settings->addChangedCallback([this](PhTypeInfo *type, const std::string &) {
      if (type == PhTypeRegistry::getType<PhMcpSettings>())
        applyMcpConfig();
    });

  // PhEditor attaches this window as host after construction, once the dock
  // manager exists and plugin-contributed panels can be realized.
}

void PhMainWindow::realizePanel(const PhPanelDescriptor &desc) {
  if (!_dockManager)
    return;

  auto *dock = createPanelDock(desc.title, desc.qmlUrl, desc.contextObjects);

  ads::DockWidgetArea area;
  switch (desc.area) {
  case PhPanelDescriptor::Area::Left:
    area = ads::LeftDockWidgetArea;
    break;
  case PhPanelDescriptor::Area::Bottom:
    area = ads::BottomDockWidgetArea;
    break;
  case PhPanelDescriptor::Area::Center:
    area = ads::CenterDockWidgetArea;
    break;
  case PhPanelDescriptor::Area::Right:
  default:
    area = ads::RightDockWidgetArea;
    break;
  }
  _dockManager->addDockWidget(area, dock, _viewportArea);
  _panelDocks.append(dock); // toggleable from the Window menu
}

PhMainWindow::~PhMainWindow() {
  // Stop the MCP server first so no HTTP worker is blocked waiting on the GUI
  // thread while we tear the window down.
  if (auto *mcp = PhEngine::getInstance().getSubsystem<PhMcpServer>())
    mcp->stop();

  // Dock teardown emits `closed` per scene; don't let that clobber the
  // persisted session.
  _suspendScenePersist = true;

  // Explicitly destroy the dock manager (and its QQuickWidget/QML engines)
  // before the model objects are destroyed.  Without this, Qt's LIFO
  // child-deletion order can leave QML bindings alive when the models are
  // freed, causing a SIGSEGV inside QQmlBinding::update via QObject::~QObject
  // notifications.
  delete _dockManager;
  _dockManager = nullptr;
}

void PhMainWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  _everShown = true;
  // Heuristic default sizes only apply while no saved layout took over.
  if (!_layoutRestored)
    applyInitialPanelSizes();
}

void PhMainWindow::closeEvent(QCloseEvent *event) {
  // Final capture: splitter resizes don't pass through persistOpenScenes.
  persistOpenScenes();
  if (auto *ui = phUiState()) {
    ui->windowGeometry = saveGeometry().toBase64().toStdString();
  }
  // Now, not coalesced: the event loop is about to stop.
  phFlushUiState();
  QMainWindow::closeEvent(event);
  // Closing this window is quitting, said outright: Qt's quit-on-last-window
  // does not fire while the tray icon is up on KDE, whose KStatusNotifierItem
  // holds a QEventLoopLocker. Queued, so this close finishes first.
  if (event->isAccepted())
    QMetaObject::invokeMethod(qApp, &QCoreApplication::quit,
                              Qt::QueuedConnection);
}

PhTheme *PhMainWindow::theme() const { return PhEditor::getInstance().theme(); }

void PhMainWindow::applyDockTheme() {
  if (!_dockManager || !theme())
    return;
  // Match the soft rounded panels: taller, fully-rounded "chip" tabs with a
  // subtle active/hover fill, and no hard title-bar underline (the panel
  // overlay already indicates focus). ADS tabs are QSS-painted (no custom
  // paintEvent), so this styles cleanly. ADS loads its own base stylesheet,
  // hence appending to it rather than replacing; _dockBaseStyleSheet keeps
  // that base around so re-theming doesn't stack our rules over and over.
  //
  // Which base it loads is ours to say. Left at FollowPalette, ADS reloads it
  // from an ApplicationPaletteChange — which is exactly what applyToApplication
  // posts, *after* changed() has already brought us here, so a dark<->light
  // switch dropped every rule below until something else re-themed. Naming the
  // scheme both silences that handler and reloads the base for the theme we are
  // about to append to, which is the only moment styleSheet() is pristine.
  const bool dark = theme()->isDark();
  if (_dockBaseStyleSheet.isNull() || dark != _dockBaseIsDark) {
    _dockBaseIsDark = dark;
    _dockManager->setColorSchemeMode(
        dark ? ads::CDockManager::ColorSchemeMode::Dark
             : ads::CDockManager::ColorSchemeMode::Light);
    _dockBaseStyleSheet = _dockManager->styleSheet();
  }
  _dockManager->setStyleSheet(_dockBaseStyleSheet + theme()->dockStyleSheet());

  // Dock tab icons are rasterized with a baked-in tint, so they have to be
  // re-rendered rather than repainted.
  for (auto *dw : _dockManager->dockWidgetsMap())
    applyDockIcon(dw, dockIconName(dw->windowTitle()));
  updateLogDockBadge();
}

void PhMainWindow::updateLogDockBadge() {
  if (!_logDock)
    return;
  applyDockIcon(_logDock, dockIconName(_logDock->windowTitle()));
  if (auto *tab = _logDock->tabWidget())
    tab->setToolTip(_unseenLogErrors > 0
                        ? tr("%n unread error(s)", nullptr, _unseenLogErrors)
                        : QString());
  if (_unseenLogErrors == 0)
    return;

  QPixmap pixmap = _logDock->icon().pixmap(QSize(32, 32));
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(theme() ? theme()->color(QStringLiteral("error"))
                           : QColor(0xf4, 0x47, 0x47));
  const qreal radius = pixmap.width() * 0.2;
  painter.drawEllipse(QPointF(pixmap.width() - radius, radius), radius, radius);
  painter.end();
  _logDock->setIcon(QIcon(pixmap));
}

void PhMainWindow::applyTabMetrics(ads::CDockWidget *dock) const {
  if (!dock || !theme())
    return;
  auto *tab = dock->tabWidget();
  auto *layout = tab ? tab->layout() : nullptr;
  if (!layout)
    return;
  const int h = theme()->metric(QStringLiteral("tab.paddingH"), 10);
  const int v = theme()->metric(QStringLiteral("tab.paddingV"), 7);
  layout->setContentsMargins(h, v, h, v);
  tab->updateGeometry();
}

void PhMainWindow::applyInitialPanelSizes() {
  // Resolve areas through the docks: restoreState (Reset Layout) recreates
  // the dock areas, so cached area pointers would dangle.
  if (auto *area = _outlinerDock ? _outlinerDock->dockAreaWidget() : nullptr) {
    auto *s = ads::internal::findParent<ads::CDockSplitter *>(area);
    if (s && s->orientation() == Qt::Horizontal) {
      const int total = s->width();
      const int side = total / 5;
      const QList<int> sizes = s->sizes();
      if (sizes.size() == 3)
        s->setSizes({side, total - 2 * side, side});
    }
  }
  if (auto *area = _assetsDock ? _assetsDock->dockAreaWidget() : nullptr) {
    auto *s = ads::internal::findParent<ads::CDockSplitter *>(area);
    if (s && s->orientation() == Qt::Vertical) {
      const int total = s->height();
      const int bottom = total / 4;
      const QList<int> sizes = s->sizes();
      if (sizes.size() == 2)
        s->setSizes({total - bottom, bottom});
    }
  }
}

void PhMainWindow::activateSceneForId(const std::string &sceneId) {
  if (sceneId.empty())
    return;
  for (auto &[path, entry] : _sceneEntries)
    if (sceneIdForPath(path) == sceneId) {
      openSceneAsset(path); // raises the existing tab (or reopens the dock)
      return;
    }
}

std::string PhMainWindow::sceneIdForPath(const QString &assetPath) const {
  if (auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>()) {
    std::string sceneId = ss->getSceneId(assetPath.toStdString());
    if (!sceneId.empty())
      return sceneId;
  }
  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end())
    return it->second.sceneId;
  return {};
}

std::shared_ptr<PhSceneRuntime>
PhMainWindow::runtimeForPath(const QString &assetPath) const {
  if (auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>())
    return ss->getRuntimeForSceneId(sceneIdForPath(assetPath));
  return nullptr;
}

void PhMainWindow::openAssetEditor(const QString &assetPath,
                                   const QString &surface) {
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
    if (it->second.dock)
      it->second.dock->setAsCurrentTab();
    return;
  }

  auto *model = new PhTextEditorModel(this);
  // Only a server that speaks this document's language. Handing a C# file to a
  // Python server does not degrade into "no completion" -- it reports every
  // line as an error, starting with `using`. Anything else keeps the engine's
  // own completion, which is language-agnostic.
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  const QString documentLanguage =
      scripting ? QString::fromStdString(
                      scripting->getLanguageForPath(assetPath.toStdString()))
                : QString();
  const auto server = _lspClients.find(documentLanguage);
  model->setLspClient(documentLanguage.isEmpty() || server == _lspClients.end()
                          ? nullptr
                          : server->second);
  if (!model->open(assetPath)) {
    delete model;
    return;
  }

  auto *dock = _dockManager->createDockWidget(model->title());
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
  dock->setWidget(qw);

  connect(dock, &ads::CDockWidget::closed, this, [this, assetPath]() {
    if (_restoringLayout)
      return;
    if (auto it = _textEntries.find(assetPath); it != _textEntries.end()) {
      it->second.model->deleteLater();
      _textEntries.erase(it);
    }
  });

  _textEntries.emplace(assetPath, TextEntry{model, dock});
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, _viewportArea);
  dock->setAsCurrentTab();
}

void PhMainWindow::openObjectScriptEditor(const QString &sceneId,
                                          const QString &objectId) {
  const QString key = QStringLiteral("embedded:") + objectId;
  if (auto it = _textEntries.find(key); it != _textEntries.end()) {
    if (it->second.dock)
      it->second.dock->setAsCurrentTab();
    return;
  }

  auto *model = new PhTextEditorModel(this);
  if (!model->openObjectScript(sceneId, objectId)) {
    delete model;
    return;
  }
  // The server for this document's language. An embedded script has no file of
  // its own, so the model writes one under .phantom for the server to read --
  // set after opening, because the language is only known once it has.
  const auto server = _lspClients.find(model->language());
  if (server != _lspClients.end())
    model->setLspClient(server->second);

  auto *dock = _dockManager->createDockWidget(model->title());
  auto *qw = createQuickWidget(/*isolated*/ true);
  qw->rootContext()->setContextProperty("textEditorModel", model);
  qw->setSource(QUrl("qrc:/src/script/TextEditorPanel.qml"));
  dock->setWidget(qw);

  connect(dock, &ads::CDockWidget::closed, this, [this, key]() {
    if (_restoringLayout)
      return;
    if (auto it = _textEntries.find(key); it != _textEntries.end()) {
      it->second.model->deleteLater();
      _textEntries.erase(it);
    }
  });

  _textEntries.emplace(key, TextEntry{model, dock});
  _dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, _viewportArea);
  dock->setAsCurrentTab();
}

void PhMainWindow::openSceneAsset(const QString &assetPath) {
  // Already open → just activate
  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end()) {
    if (it->second.dock)
      it->second.dock->setAsCurrentTab();
    return;
  }

  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  auto *rs = engine.getSubsystem<PhResourceServer>();
  auto *ss = engine.getSubsystem<PhSceneServer>();
  if (!as || !ss)
    return;

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  const QString sceneName = QFileInfo(assetPath).completeBaseName();

  // --- Scene2d path ---
  if (asset->typeName == "Scene2d") {
    auto scene = std::make_shared<PhScene2d>();
    scene->setAutoStart(false);

    const QString sourcePath2d =
        QString::fromStdString(PhAssetServer::resolveSource(*asset));
    if (sourcePath2d.endsWith(".scene") && QFileInfo::exists(sourcePath2d))
      PhScene2dArchive::loadFromFile(*scene, sourcePath2d.toStdString(), as);

    // A fresh scene (no file, or a file with no canvas) needs at least one
    // canvas to host content.
    if (scene->getCanvases().empty()) {
      auto *canvasNode = new PhNode2d("Canvas");
      canvasNode->setSize({1920.0f, 1080.0f});
      canvasNode->addComponent(std::make_shared<PhCanvasComponent2d>());
      scene->getRootNode()->addChild(canvasNode);
    }

    // After load: the archive's reflection pass overwrites the scene name, so
    // set the editor display name (asset basename) afterwards.
    scene->setName(sceneName.toStdString());

    // Restore the saved canvas pan/zoom before the view first lays out: the
    // view only auto-fits a default (zoom 1, offset 0) view, so a restored
    // non-default value is preserved.
    if (const auto *saved = savedViewFor(assetPath);
        saved && saved->kind == "2d") {
      scene->setViewOffset(saved->offset[0], saved->offset[1]);
      scene->setViewZoom(saved->zoom);
    }

    ss->registerScene(assetPath.toStdString(), scene);
    ss->loadScene(scene->getId());
    std::shared_ptr<PhSceneRuntime> sceneRuntime = runtimeForPath(assetPath);
    applySceneThreadingPolicy(sceneRuntime);
    // Restore the saved running state (persisted via autoStart on save). New
    // scenes default to OFF: setAutoStart(false) above is not overwritten when
    // there is no .scene file to load.
    if (scene->autoStart()) {
      if (sceneRuntime)
        sceneRuntime->start();
    }

    auto *dock = _dockManager->createDockWidget(sceneName);
    // Layout save/restore matches docks by objectName; the title (basename)
    // is not unique across folders, the asset path is.
    dock->setObjectName(assetPath);
    dock->setFeature(ads::CDockWidget::DockWidgetClosable, true);

    auto *qw = createQuickWidget();
    qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
    qw->setSource(QUrl("qrc:/src/viewport/ViewportPanel2d.qml"));
    applyDockIcon(dock, "square");
    dock->setWidget(qw);

    const std::string sceneId = scene->getId();

    SceneEntry entry;
    entry.sceneId = sceneId;
    // Taken from the scene, not assumed: an output layout opens through this
    // same path and is a 2D scene of a different type.
    entry.sceneType = scene->getSceneType();
    entry.dock = dock;
    _sceneEntries.emplace(assetPath, std::move(entry));
    noteSceneOpened(assetPath);

    auto applyScene = [this, qw, sceneId, assetPath]() {
      if (auto *root = qw->rootObject())
        if (auto *view = root->findChild<PhScene2dView *>()) {
          view->setRuntime(runtimeForPath(assetPath));
          view->setSceneId(sceneId);
          view->setSelectionModel(_selection);
          // Persist (coalesced) whenever the user pans/zooms this canvas.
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

    connect(dock, &ads::CDockWidget::closed, this,
            [this, assetPath]() { onSceneDockClosed(assetPath); });

    _dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, _viewportArea);
    dock->setAsCurrentTab();

    _outlinerModel->setActiveSceneName(assetPath);
    _outlinerModel->refresh();
    _propertyModel->setSceneId(sceneId);
    persistOpenScenes();
    return;
  }

  // --- Graph scene path ---
  if (asset->typeName == "GraphScene") {
    auto scene = std::make_shared<PhGraphScene>();
    scene->setAutoStart(false);

    const QString sourcePathGraph =
        QString::fromStdString(PhAssetServer::resolveSource(*asset));
    if (sourcePathGraph.endsWith(".scene") &&
        QFileInfo::exists(sourcePathGraph))
      PhGraphArchive::loadFromFile(*scene, sourcePathGraph.toStdString(), as);

    // After load: the archive's reflection pass overwrites the scene name, so
    // set the editor display name (asset basename) afterwards.
    scene->setName(sceneName.toStdString());

    ss->registerScene(assetPath.toStdString(), scene);
    ss->loadScene(scene->getId());
    std::shared_ptr<PhSceneRuntime> sceneRuntime = runtimeForPath(assetPath);
    applySceneThreadingPolicy(sceneRuntime);

    auto *dock = _dockManager->createDockWidget(sceneName);
    // Layout save/restore matches docks by objectName; the title (basename)
    // is not unique across folders, the asset path is.
    dock->setObjectName(assetPath);
    dock->setFeature(ads::CDockWidget::DockWidgetClosable, true);

    // Isolated: `graphModel` is per graph panel, and a shared engine would
    // mean a shared root context.
    auto *qw = createQuickWidget(/*isolated*/ true);
    qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
    // Keyboard shortcuts (zoom, delete) need the widget to take focus.
    qw->setFocusPolicy(Qt::StrongFocus);

    const std::string sceneId = scene->getId();
    const bool shouldAutoStart = scene->autoStart();

    auto *graphModel = new PhGraphModel(qw);
    graphModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
    graphModel->setSceneId(sceneId);
    graphModel->setSelectionModel(_selection);
    // A script node written from the graph's own menu is a new asset, and the
    // browser is not the panel that made it.
    connect(graphModel, &PhGraphModel::assetsChanged, this,
            [this]() { _assetModel->refresh(); });
    // A node's embedded script opens in the same editor a script asset does.
    connect(graphModel, &PhGraphModel::scriptEditRequested, this,
            &PhMainWindow::openObjectScriptEditor);
    qw->rootContext()->setContextProperty("graphModel", graphModel);
    qw->setSource(QUrl("qrc:/src/graph/GraphPanel.qml"));
    applyDockIcon(dock, "sitemap");
    dock->setWidget(qw);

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
    entry.dock = dock;
    _sceneEntries.emplace(assetPath, std::move(entry));
    noteSceneOpened(assetPath);

    connect(dock, &ads::CDockWidget::closed, this,
            [this, assetPath]() { onSceneDockClosed(assetPath); });

    _dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, _viewportArea);
    dock->setAsCurrentTab();

    // Restore the saved running state (persisted via autoStart on save).
    if (shouldAutoStart) {
      if (sceneRuntime)
        sceneRuntime->start();
    }

    // Show the graph scene (incl. unified playback controls) in the Inspector.
    _outlinerModel->setActiveSceneName(assetPath);
    _outlinerModel->refresh();
    _propertyModel->setSceneId(sceneId);
    persistOpenScenes();
    return;
  }

  // --- Scene3d path ---
  auto scene = std::make_shared<PhScene3d>();
  scene->setAutoStart(false);

  const QString sourcePath =
      QString::fromStdString(PhAssetServer::resolveSource(*asset));
  if (sourcePath.endsWith(".scene") && QFileInfo::exists(sourcePath))
    PhScene3dArchive::loadFromFile(*scene, sourcePath.toStdString(), rs, as);

  // After load: the archive's reflection pass overwrites the scene name, so
  // set the editor display name (asset basename) afterwards.
  scene->setName(sceneName.toStdString());

  ss->registerScene(assetPath.toStdString(), scene);
  ss->loadScene(scene->getId());
  std::shared_ptr<PhSceneRuntime> sceneRuntime = runtimeForPath(assetPath);

  // Resolve the editor camera view to bake into the camera node: the persisted
  // per-scene view if one exists, otherwise the default diagonal framing.
  PhVector3f camPos = defaultEditorCameraPosition();
  PhVector3f camTarget = kDefaultEditorCameraTarget;
  bool hasSavedCam = false;
  bool camOrthographic = false;
  if (const auto *saved = savedViewFor(assetPath);
      saved && saved->kind == "3d") {
    camPos =
        PhVector3f(saved->position[0], saved->position[1], saved->position[2]);
    camTarget =
        PhVector3f(saved->target[0], saved->target[1], saved->target[2]);
    camOrthographic = saved->orthographic;
    hasSavedCam = true;
  }

  std::string cameraNodeId;
  if (sceneRuntime) {
    sceneRuntime->postTask(
        [&cameraNodeId, camPos, camTarget](PhScene &taskScene) {
          if (taskScene.getSceneType() != PhScene::SceneType::Scene3D)
            return;
          auto *editorCameraNode = ensureSingleEditorCamera(
              static_cast<PhScene3d &>(taskScene), camPos, camTarget);
          ensureSingleEditorGrid(static_cast<PhScene3d &>(taskScene));
          cameraNodeId =
              editorCameraNode ? editorCameraNode->getId() : std::string{};
        });
    sceneRuntime->flush();
    // Threading is applied after the synchronous editor-camera setup above so
    // that flush() still drains it on the calling thread.
    applySceneThreadingPolicy(sceneRuntime);
    // Restore the saved running state (persisted via autoStart on save). New
    // scenes default to OFF: setAutoStart(false) above is not overwritten when
    // there is no .scene file to load.
    if (scene->autoStart())
      sceneRuntime->start();
  }

  auto *dock = _dockManager->createDockWidget(sceneName);
  dock->setObjectName(assetPath);
  applyDockIcon(dock, "cube");
  dock->setFeature(ads::CDockWidget::DockWidgetClosable, true);

  auto *qw = createQuickWidget();
  qw->setSource(QUrl("qrc:/src/viewport/ViewportPanel3d.qml"));
  // Route touchpad pinch (native gesture) from the widget into the 3D view.
  qw->installEventFilter(new PhNativeZoomGestureFilter(qw));
  dock->setWidget(qw);

  const std::string sceneId = scene->getId();

  SceneEntry entry;
  entry.sceneId = sceneId;
  entry.sceneType = PhScene::SceneType::Scene3D;
  entry.dock = dock;
  _sceneEntries.emplace(assetPath, std::move(entry));
  noteSceneOpened(assetPath);

  auto applyScene = [this, qw, sceneId, cameraNodeId, assetPath, camPos,
                     camTarget, hasSavedCam, camOrthographic]() {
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
        // Persist (coalesced) whenever the user moves this scene's camera.
        connect(view, &PhScene3dView::cameraStateChanged, this,
                &PhMainWindow::schedulePersist);
        connect(view, &PhScene3dView::projectionChanged, this,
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

  connect(dock, &ads::CDockWidget::closed, this,
          [this, assetPath]() { onSceneDockClosed(assetPath); });

  _dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, _viewportArea);
  dock->setAsCurrentTab();

  _outlinerModel->setActiveSceneName(assetPath);
  _outlinerModel->refresh();
  _propertyModel->setSceneId(sceneId);
  persistOpenScenes();
}

void PhMainWindow::onAssetRenamed(const QString &oldPath,
                                  const QString &newPath) {
  // Source-backed resources cache the asset's file name as their object name
  // (shown in reference fields / search). The asset id is stable across a
  // rename, so re-sync the loaded resource's name and refresh the Inspector.
  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  auto *rs = engine.getSubsystem<PhResourceServer>();
  if (as && rs)
    if (const PhAsset *asset = as->getByPath(newPath.toStdString()))
      if (auto res = rs->getById(asset->id)) {
        res->setName(asset->originalName);
        _propertyModel->refreshSelection();
      }

  auto it = _sceneEntries.find(oldPath);
  if (it == _sceneEntries.end())
    return;

  const QString newSceneName = QFileInfo(newPath).completeBaseName();

  // Update the scene's display name (shown in the Inspector breadcrumb).
  if (auto runtime = runtimeForPath(oldPath))
    runtime->runTaskSync([name = newSceneName.toStdString()](PhScene &scene) {
      scene.setName(name);
    });

  // Re-key the scene server registration so the outliner picks up the new name.
  if (auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>()) {
    ss->renameScene(oldPath.toStdString(), newPath.toStdString());
  }

  // Update the viewport tab title.
  if (it->second.dock) {
    it->second.dock->setWindowTitle(newSceneName);
    // The dock's `closed` lambda captured the old path; rebind it to the new
    // key so closing the tab still cleans up the right entry.
    disconnect(it->second.dock, &ads::CDockWidget::closed, this, nullptr);
    connect(it->second.dock, &ads::CDockWidget::closed, this,
            [this, newPath]() { onSceneDockClosed(newPath); });
  }

  // Re-key the entry map.
  SceneEntry entry = std::move(it->second);
  _sceneEntries.erase(it);
  _sceneEntries.emplace(newPath, std::move(entry));
  if (auto renamed = _sceneEntries.find(newPath);
      renamed != _sceneEntries.end() && renamed->second.dock)
    if (auto *qw = qobject_cast<QQuickWidget *>(renamed->second.dock->widget()))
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

  // Refresh the Inspector breadcrumb if a node of this scene is selected.
  _propertyModel->refreshHeader();

  persistOpenScenes();
}

void PhMainWindow::onSceneDockClosed(const QString &assetPath) {
  // restoreState closes docks missing from the target layout;
  // applyLayoutState re-docks them afterwards, so keep their scenes alive.
  if (_restoringLayout)
    return;

  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();

  if (auto it = _sceneEntries.find(assetPath); it != _sceneEntries.end()) {
    const std::string closingSceneId = sceneIdForPath(assetPath);

    // Snapshot the editor view before teardown — clearScene() below resets the
    // view's cached state and the QML world item goes away, and the entry is
    // erased before persisting.
    captureSceneViewState(assetPath);

    if (auto *qw = qobject_cast<QQuickWidget *>(it->second.dock->widget())) {
      if (auto *root = qw->rootObject())
        for (auto *view : root->findChildren<PhSceneView *>())
          view->clearScene();
      // Graph docks keep a PhGraphModel bound to this scene id; clear it before
      // unregistering so queued refreshes do not resolve a closing scene.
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

    if (ss)
      ss->unregisterScene(assetPath.toStdString());

    // Remove the dock from the manager, not just hide it. A closed-but-retained
    // dock keeps its objectName (the asset path) registered, so reopening the
    // scene creates a second dock with the same name. saveState() then writes
    // duplicate <Widget> entries and restoreState() later places the single
    // live dock multiple times, desyncing the area's tab bar and crashing.
    // deleteDockWidget() removes it now (object deletion is deferred) so the
    // layout captured by the persistOpenScenes() below stays clean.
    auto *closingDock = it->second.dock;
    _sceneEntries.erase(it);
    _sceneOpenOrder.removeAll(assetPath);
    if (closingDock)
      closingDock->deleteDockWidget();
  }

  // Rebuild now that the scene registration is gone so no stale id/directory
  // entry survives into the next data() query.
  _outlinerModel->rebuild();

  onViewportAreaCurrentChanged(_viewportArea ? _viewportArea->currentIndex()
                                             : -1);

  persistOpenScenes();
}

void PhMainWindow::closeSceneByPath(const QString &assetPath) {
  // Mirror the tab close button: closing the dock fires `closed`, which runs
  // onSceneDockClosed for the full teardown.
  auto it = _sceneEntries.find(assetPath);
  if (it == _sceneEntries.end() || !it->second.dock)
    return;
  it->second.dock->closeDockWidget();
}

void PhMainWindow::revealSceneNode(const QString &nodeId,
                                   const QString &sceneId, bool is3d) {
  if (!_selection || nodeId.isEmpty())
    return;
  _selection->requestFocus(is3d ? PhSelectionModel::Kind::Node3d
                                : PhSelectionModel::Kind::Node2d,
                           nodeId.toStdString(), sceneId.toStdString());
}

void PhMainWindow::revealAsset(const QString &assetPath) {
  if (!_assetModel || assetPath.isEmpty())
    return;
  if (!_assetModel->hasPath(assetPath)) {
    PH_LOG_WARN("Cannot show '{}': the asset browser has no row for it",
                assetPath.toStdString());
    return;
  }
  // Both halves of "go to it": the row is selected where it lives, and the
  // asset is opened the way double-clicking it in the browser would -- which
  // for a script is its text.
  _assetModel->revealPath(assetPath);
  _assetModel->openOrActivatePath(assetPath);
}

void PhMainWindow::renameSceneByPath(const QString &assetPath,
                                     const QString &newName) {
  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!as)
    return;
  const QString oldPath = assetPath;
  const QString dir = QFileInfo(oldPath).dir().absolutePath();
  // Collision-free base name (excluding this asset so a no-op keeps its name).
  const QString base = QString::fromStdString(as->uniqueAssetBaseName(
      dir.toStdString(), newName.toStdString(), oldPath.toStdString()));
  if (base == QFileInfo(oldPath).completeBaseName())
    return; // unchanged
  const QString newPath = QDir(dir).filePath(base + ".asset");
  if (!as->renameAsset(oldPath.toStdString(), base.toStdString()))
    return;
  // Reuse the asset-rename flow (re-keys scene server, docks, outliner) and
  // refresh the asset browser so its row follows the new file name.
  _assetModel->refresh();
  onAssetRenamed(oldPath, newPath);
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

void PhMainWindow::onViewportAreaCurrentChanged(int index) {
  auto clearScene = [this]() {
    _outlinerModel->setActiveSceneName({});
    _propertyModel->setSceneId({});
    _activeView = nullptr;
  };

  if (!_viewportArea || index < 0) {
    clearScene();
    return;
  }
  auto *dock = _viewportArea->dockWidget(index);
  if (!dock) {
    clearScene();
    return;
  }

  for (auto &[path, entry] : _sceneEntries) {
    if (entry.dock != dock)
      continue;

    _outlinerModel->setActiveSceneName(path);
    _outlinerModel->refresh();
    _propertyModel->setSceneId(sceneIdForPath(path));

    if (!entry.view) {
      if (auto *qw = qobject_cast<QQuickWidget *>(entry.dock->widget()))
        if (auto *root = qw->rootObject())
          entry.view = root->findChild<PhSceneView *>(kSceneViewObjectName);
    }
    _activeView = entry.view;
    schedulePersist(); // track the active tab (debounced: layout serialize +
                       // disk write shouldn't run on every tab switch)
    return;
  }

  clearScene();
}

void PhMainWindow::clearAllScenes() {
  // Closing docks below re-enters onSceneDockClosed; suppress persistence so
  // switching projects doesn't overwrite the outgoing project's session.
  _suspendScenePersist = true;

  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();

  // Move entries out first: closing a dock emits `closed`, which re-enters
  // onSceneDockClosed and erases from _sceneEntries — iterating it directly
  // would invalidate the iterator.
  auto entries = std::move(_sceneEntries);
  _sceneEntries.clear();

  _selection->clear();
  _propertyModel->setSceneId({});
  _activeView = nullptr;

  for (auto &[path, entry] : entries) {
    if (auto *qw = qobject_cast<QQuickWidget *>(entry.dock->widget())) {
      if (auto *root = qw->rootObject())
        for (auto *view : root->findChildren<PhSceneView *>())
          view->clearScene();
      if (auto *graphModel = qw->findChild<PhGraphModel *>())
        graphModel->setSceneId({});
    }
    if (ss)
      ss->unregisterScene(path.toStdString());
    // Delete, don't just close: a retained closed dock would linger in the
    // manager and pollute the next project's serialized layout.
    if (entry.dock)
      entry.dock->deleteDockWidget();
  }
  // Text documents are tabs in the same area and hold resources of the project
  // being closed, so they go with the scenes rather than outliving them.
  auto textEntries = std::move(_textEntries);
  _textEntries.clear();
  for (auto &[path, entry] : textEntries) {
    if (entry.model)
      entry.model->deleteLater();
    if (entry.dock)
      entry.dock->deleteDockWidget();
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

  auto *actSave = new QAction(tr("&Save Project"), this);
  actSave->setShortcut(QKeySequence::Save);
  connect(actSave, &QAction::triggered, this, &PhMainWindow::saveProject);
  fileMenu->addAction(actSave);

  auto *actSaveAs = new QAction(tr("Save Project &As..."), this);
  actSaveAs->setShortcut(QKeySequence::SaveAs);
  connect(actSaveAs, &QAction::triggered, this, &PhMainWindow::saveProjectAs);
  fileMenu->addAction(actSaveAs);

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
  connect(actTray, &QAction::triggered, this, &PhMainWindow::hideToTray);
  fileMenu->addAction(actTray);

  auto *actQuit = new QAction(tr("&Quit"), this);
  actQuit->setShortcut(QKeySequence::Quit);
  connect(actQuit, &QAction::triggered, this, &QWidget::close);
  fileMenu->addAction(actQuit);
}

bool PhMainWindow::hideToTray() {
  if (!_trayMode || !_trayMode->isAvailable())
    return false;
  _trayMode->enter();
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
  _windowMenu = menuBar()->addMenu(tr("&Window"));
  connect(_windowMenu, &QMenu::aboutToShow, this,
          &PhMainWindow::rebuildWindowMenu);
  rebuildWindowMenu();
}

void PhMainWindow::rebuildWindowMenu() {
  if (!_windowMenu)
    return;
  _windowMenu->clear();

  // Fixed panels: ADS toggle actions handle show/hide + checkmark.
  for (auto *dock : _panelDocks)
    if (dock)
      _windowMenu->addAction(dock->toggleViewAction());

  // Currently open scene docks: a submenu with a checkbox per scene; unchecking
  // closes it. Mirrors the "Layouts" submenu style.
  _windowMenu->addSeparator();
  auto *scenesMenu = _windowMenu->addMenu(tr("Scenes"));
  if (_sceneEntries.empty()) {
    auto *none = scenesMenu->addAction(tr("No Open Scenes"));
    none->setEnabled(false);
  } else {
    for (auto &[path, entry] : _sceneEntries) {
      if (!entry.dock)
        continue;
      ads::CDockWidget *dock = entry.dock;
      auto *act = scenesMenu->addAction(QFileInfo(path).completeBaseName());
      act->setCheckable(true);
      act->setChecked(true);
      connect(act, &QAction::triggered, this, [dock](bool checked) {
        if (checked)
          return;
        // Defer: closing re-lays out ADS widgets, which is unsafe to do
        // synchronously from within the menu's triggered handler.
        QTimer::singleShot(0, dock, [dock]() { dock->closeDockWidget(); });
      });
    }
  }

  // Same entries as the corner button; the only access on platforms with a
  // native menu bar (macOS), where corner widgets don't exist.
  populateLayoutMenu(_windowMenu->addMenu(tr("Layouts")));
}

void PhMainWindow::newProject() {
  const QString startPath = QDir(lastBrowseDir()).filePath(tr("NewProject"));
  const QString projectDir =
      QFileDialog::getSaveFileName(this, tr("New Project"), startPath);
  if (projectDir.isEmpty())
    return;
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets")) {
    QMessageBox::critical(
        this, tr("Error"),
        tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  PhEngine::createProject(dir.filePath("phantom.toml").toStdString(),
                          QFileInfo(projectDir).fileName().toStdString());

  loadProject(dir.filePath("phantom.toml"));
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
  loadProject(tomlPath);
}

void PhMainWindow::saveProject() {
  if (_phantomTomlPath.isEmpty()) {
    saveProjectAs();
    return;
  }

  auto &engine = PhEngine::getInstance();
  const bool ok = engine.save(_phantomTomlPath.toStdString());

  auto *as = engine.getSubsystem<PhAssetServer>();
  if (as)
    as->saveInstanceAssets();
  if (as) {
    for (auto &[assetPath, entry] : _sceneEntries) {
      const PhAsset *asset = as->getByPath(assetPath.toStdString());
      if (!asset || asset->source.empty())
        continue;
      const std::string dest = PhAssetServer::resolveSource(*asset);
      if (auto runtime = runtimeForPath(assetPath)) {
        runtime->runTaskSync(
            [dest](PhScene &scene) { saveSceneToFile(scene, dest); });
      }
    }
  }

  saveSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));

  if (!ok)
    QMessageBox::warning(
        this, tr("Save Failed"),
        tr("Failed to save project:\n%1").arg(_phantomTomlPath));
}

void PhMainWindow::saveProjectAs() {
  const QString defaultName =
      _phantomTomlPath.isEmpty()
          ? tr("NewProject")
          : QFileInfo(_phantomTomlPath).absoluteDir().dirName();
  const QString startPath = QDir(lastBrowseDir()).filePath(defaultName);
  const QString projectDir =
      QFileDialog::getSaveFileName(this, tr("Save Project As"), startPath);
  if (projectDir.isEmpty())
    return;
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets")) {
    QMessageBox::critical(
        this, tr("Error"),
        tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  PhEngine::createProject(dir.filePath("phantom.toml").toStdString(),
                          QFileInfo(projectDir).fileName().toStdString());

  _phantomTomlPath = dir.filePath("phantom.toml");

  auto &engine = PhEngine::getInstance();
  engine.load(_phantomTomlPath.toStdString());

  saveSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));
  saveLastProjectPath(_phantomTomlPath);

  setWindowTitle(
      QString("Phantom Studio — %1").arg(QFileInfo(projectDir).fileName()));
}

void PhMainWindow::loadProject(const QString &phantomTomlPath) {
  // The switch tears down the viewport QQuickWidgets and re-lays out ADS docks.
  // That is unsafe to run synchronously from within an event handler: the
  // welcome screen's recent-project click is delivered while its QQuickWidget
  // still holds the pointer grab, and tearing the docks down here leaves the
  // QtQuick pointer delivery dereferencing a freed QQuickItem on the pending
  // mouse release. Defer to a clean stack so the in-flight event finishes first
  // (mirrors the deferred dock-close in setupWindowMenu).
  QTimer::singleShot(0, this, [this, phantomTomlPath] {
    performLoadProject(phantomTomlPath);
  });
}

void PhMainWindow::performLoadProject(const QString &phantomTomlPath) {
  // Taken now, so that a launch project that fails to load does not leave it
  // for the next project opened by hand.
  const bool atLaunch = std::exchange(_startupModePending, false);

  // Capture the outgoing project's session (incl. final layout) before the
  // engine switches roots — project:// would already resolve into the new one.
  persistOpenScenes();

  auto &engine = PhEngine::getInstance();
  if (!engine.load(phantomTomlPath.toStdString())) {
    // The editor was waiting on this project to say how to come up; it has
    // nothing to say, and the failure needs a window to be read in.
    if (atLaunch)
      comeUp(PhStartupMode::Editor);
    QMessageBox::critical(
        this, tr("Load Failed"),
        tr("Failed to load project:\n%1").arg(phantomTomlPath));
    return;
  }

  clearAllScenes();
  if (_agentModel)
    _agentModel->projectChanged();

  _phantomTomlPath = phantomTomlPath;
  saveLastProjectPath(phantomTomlPath);

  // Reset before loading: the backend merges into the existing config, which
  // would otherwise leak the previous project's session into this one.
  _session = PhEditorSession{};
  loadSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));
  applyMcpConfig();

  applyProjectToUi();
  restoreOpenScenes();
  applyLayoutState(QByteArray::fromBase64(
      QByteArray::fromStdString(_session.layout.current)));
  // Persist only after both the scene docks and their saved ADS layout have
  // been restored. Saving from restoreOpenScenes() would capture the temporary
  // default arrangement and overwrite layout.current before it is applied.
  persistOpenScenes();
  refreshEditorState();

  setWindowTitle(QString("Phantom Studio — %1")
                     .arg(QFileInfo(phantomTomlPath).absoluteDir().dirName()));

  // After the scenes are open: a show that goes to the tray still has to run.
  if (atLaunch) {
    const auto *startup = PhSettingsServer::section<PhStartupSettings>();
    comeUp(startup ? startup->mode : PhStartupMode::Editor);
  }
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
  if (mode == PhStartupMode::Tray && hideToTray())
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
    QTimer::singleShot(500, this, &PhMainWindow::drawAtShownSize);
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
  setUpdatesEnabled(true);
}

void PhMainWindow::applyProjectToUi() {
  auto &engine = PhEngine::getInstance();
  _assetModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _assetModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _assetModel->setPreviewServer(engine.getSubsystem<PhPreviewServer>());
  _outlinerModel->setSceneServer(engine.getSubsystem<PhSceneServer>());
  _outlinerModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _outlinerModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _outlinerModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  _outlinerModel->refresh();
  _propertyModel->setAssetServer(engine.getSubsystem<PhAssetServer>());
  _propertyModel->setResourceServer(engine.getSubsystem<PhResourceServer>());
  _propertyModel->setCommandServer(engine.getSubsystem<PhCommandServer>());
  _historyModel->setCommandServer(engine.getSubsystem<PhCommandServer>());

  const QString projectRoot = QString::fromStdString(engine.getProjectRoot());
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

    // Refresh the API stubs for this project. Done on load rather than on
    // demand because whichever editor the author uses reads the file directly,
    // and the loaded plugins -- which decide what the API even is -- are known
    // exactly now.
    auto *scriptSettings = PhSettingsServer::section<PhScriptEditorSettings>();
    if (!scriptSettings || scriptSettings->generateTypeStubs) {
      if (!PhScriptStubGenerator::writePython(projectRoot.toStdString()))
        PH_LOG_WARN("Could not write the script type stubs for {}",
                    projectRoot.toStdString());
      // Generated stubs nobody can find are no better than none.
      PhScriptToolingConfig::writeAll(projectRoot);
    }

    // The built-in editor's completion. Per project, because a server reads
    // the project it is pointed at; absent when none is installed, in which
    // case documents keep the engine's own completer.
    refreshLanguageServers(projectRoot);
  }
}

std::vector<std::string> PhMainWindow::sceneTabOrder() const {
  // The explicit open-order list, filtered to currently-open scenes. Decoupled
  // from ADS dock order, which restoreState() reshuffles on project reopen.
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
  if (auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>()) {
    if (auto resource = std::dynamic_pointer_cast<PhTextResource>(
            as->openAsset(assetPath.toStdString()))) {
      if (!resource->sourcePath().empty())
        file = QString::fromStdString(
            PhFilePath::toUtf8(PhFilePath::resolve(resource->sourcePath())));
      else
        return false; // nothing on disk to open
    }
  }

  return launchExternalEditor(file, line, true);
}

void PhMainWindow::openSourceLocation(const QString &file, int line) {
  const QString canonical = QFileInfo(file).canonicalFilePath();
  if (canonical.isEmpty())
    return;

  // A file that is an asset's source opens where that asset opens, so a script
  // error lands in the same editor the script is written in.
  if (auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>()) {
    for (const std::string &path : as->assetPaths()) {
      const PhAsset *asset = as->getByPath(path);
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
  const QString projectRoot =
      QString::fromStdString(PhEngine::getInstance().getProjectRoot());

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
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scripting)
    return;

  scripting->pollWatchedFiles();
  const std::vector<std::string> changed = scripting->reloadQueuedModules();
  if (changed.empty())
    return;

  for (const auto &[assetPath, entry] : _sceneEntries) {
    auto runtime = ss ? ss->getRuntimeForSceneId(entry.sceneId) : nullptr;
    if (!runtime)
      continue;
    runtime->runTaskSync([scripting, &changed](PhScene &scene) {
      scripting->rebuildHosts(changed, [&scene](PhScriptHost *host) {
        // Only the objects this scene owns: everyone else's belong to another
        // runtime thread.
        PhObject *owner = host ? host->scriptOwnerObject() : nullptr;
        return owner && scene.findObjectByIdString(owner->getId()) == owner;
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
  if (_suspendScenePersist || _restoringLayout || _phantomTomlPath.isEmpty())
    return;

  _session.scenes.open = sceneTabOrder();

  _session.scenes.active = _outlinerModel->activeSceneName().toStdString();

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

  // Capture the layout only once the window is on screen: before the first
  // show the splitters still sit at sizeHint defaults, and persisting that
  // would bake a degenerate layout into the session.
  if (_dockManager && isVisible())
    _session.layout.current =
        _dockManager->saveState().toBase64().toStdString();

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
// The node-graph "world" layer (panned + zoomed) inside a graph dock's QML.
QQuickItem *graphWorldItem(ads::CDockWidget *dock) {
  if (!dock)
    return nullptr;
  auto *qw = qobject_cast<QQuickWidget *>(dock->widget());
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
        valid = true;
      }
    break;
  case PhScene::SceneType::Scene2D:
    if (auto *v = qobject_cast<PhScene2dView *>(entry.view)) {
      state.kind = "2d";
      const QPointF offset = v->viewOffset();
      state.offset = {static_cast<float>(offset.x()),
                      static_cast<float>(offset.y())};
      state.zoom = v->viewZoom();
      valid = true;
    }
    break;
  case PhScene::SceneType::SceneGraph:
    if (auto *world = graphWorldItem(entry.dock)) {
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
  auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  if (!settings)
    return;

  std::map<QString, QString> commands;
  for (PhTypeInfo *type : settings->getSections()) {
    void *section = settings->getSection(type);
    if (!section)
      continue;
    for (size_t i = 0; i < type->getPropertyCount(); ++i) {
      const PhPropertyInfo *property = type->getPropertyAt(i);
      const std::string language =
          property->metaString(PhMeta::ScriptLanguageServer);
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
    if (!client)
      client = new PhLspClient(this);
    client->stop();
    if (!client->start(command, projectRoot, language)) {
      // Not installed: no server rather than a broken one.
      delete client;
      _lspClients.erase(language);
    }
  }
}

void PhMainWindow::restoreOpenScenes() {
  // Copy: openSceneAsset() mutates _session.scenes via persistence.
  const std::vector<std::string> open = _session.scenes.open;
  const QString active = QString::fromStdString(_session.scenes.active);

  _suspendScenePersist = true;
  _sceneOpenOrder.clear(); // rebuilt in saved order via noteSceneOpened()
  for (const auto &path : open)
    openSceneAsset(QString::fromStdString(path));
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

void PhMainWindow::setupLayoutButton() {
  auto *btn = new QToolButton(menuBar());
  btn->setIcon(menuBarIcon("layout-board-split",
                           theme()->color(QStringLiteral("iconActive"))));
  btn->setToolTip(tr("Layouts"));
  btn->setAutoRaise(true);
  btn->setPopupMode(QToolButton::InstantPopup);
  btn->setStyleSheet("QToolButton::menu-indicator { image: none; }");

  auto *menu = new QMenu(btn);
  connect(menu, &QMenu::aboutToShow, this,
          [this, menu]() { populateLayoutMenu(menu); });
  btn->setMenu(menu);

  menuBar()->setCornerWidget(btn, Qt::TopRightCorner);
}

void PhMainWindow::populateLayoutMenu(QMenu *menu) {
  menu->clear();
  const bool hasProject = !_phantomTomlPath.isEmpty();
  const auto &templates = _session.layout.templates;

  if (templates.empty()) {
    auto *none = menu->addAction(tr("No Saved Layouts"));
    none->setEnabled(false);
  } else {
    for (const auto &tpl : templates) {
      const std::string state = tpl.state;
      menu->addAction(QString::fromStdString(tpl.name), this, [this, state]() {
        applyLayoutState(
            QByteArray::fromBase64(QByteArray::fromStdString(state)));
        persistOpenScenes();
      });
    }
  }

  menu->addSeparator();

  auto *save = menu->addAction(tr("Save Layout As..."), this,
                               &PhMainWindow::saveLayoutTemplate);
  save->setEnabled(hasProject);

  if (!templates.empty()) {
    auto *del = menu->addMenu(tr("Delete Layout"));
    for (const auto &tpl : templates) {
      const std::string name = tpl.name;
      del->addAction(QString::fromStdString(name), this, [this, name]() {
        std::erase_if(_session.layout.templates,
                      [&name](const auto &t) { return t.name == name; });
        saveSession(
            QString::fromLatin1(PhEditorSessionBackend::standardPath()));
      });
    }
  }

  menu->addSeparator();

  menu->addAction(tr("Reset Layout"), this, [this]() {
    applyLayoutState(_defaultLayoutState);
    // The default state was captured pre-show with sizeHint splitter sizes;
    // re-apply the proportional defaults at the current window size.
    applyInitialPanelSizes();
    persistOpenScenes();
  });
}

void PhMainWindow::saveLayoutTemplate() {
  bool ok = false;
  const QString name =
      QInputDialog::getText(this, tr("Save Layout"), tr("Layout name:"),
                            QLineEdit::Normal, {}, &ok)
          .trimmed();
  if (!ok || name.isEmpty())
    return;

  PhLayoutTemplateConfig tpl{
      name.toStdString(), _dockManager->saveState().toBase64().toStdString()};
  auto &templates = _session.layout.templates;
  auto it = std::find_if(templates.begin(), templates.end(),
                         [&tpl](const auto &t) { return t.name == tpl.name; });
  if (it != templates.end())
    *it = std::move(tpl);
  else
    templates.push_back(std::move(tpl));

  saveSession(QString::fromLatin1(PhEditorSessionBackend::standardPath()));
}

void PhMainWindow::applyLayoutState(const QByteArray &state) {
  if (state.isEmpty() || !_dockManager)
    return;

  _restoringLayout = true;
  _dockManager->restoreState(sanitizeLayoutState(state));
  rebindViewportArea();

  // Scene docks unknown to the captured layout were closed by restoreState;
  // dock them back into the viewport area instead of dropping their scenes.
  for (auto &[path, entry] : _sceneEntries)
    if (entry.dock && entry.dock->isClosed() && _viewportArea)
      _dockManager->addDockWidgetTabToArea(entry.dock, _viewportArea);

  // A panel the captured layout never heard of is a panel that did not exist
  // when the layout was saved -- a new one in this build. restoreState closes
  // it, so without this it is invisible to everyone with an existing session,
  // which is exactly the people who would go looking for it. A panel the user
  // deliberately closed *is* in the layout, so it stays closed.
  const QSet<QString> known = layoutWidgetNames(state);
  if (auto *area = _assetsDock ? _assetsDock->dockAreaWidget() : nullptr) {
    for (auto *dock : _panelDocks)
      if (dock && dock->isClosed() && !known.contains(dock->objectName()))
        _dockManager->addDockWidgetTabToArea(dock, area);
  }

  _restoringLayout = false;
  _layoutRestored = true;

  onViewportAreaCurrentChanged(_viewportArea ? _viewportArea->currentIndex()
                                             : -1);
}

QByteArray PhMainWindow::sanitizeLayoutState(const QByteArray &state) {
  // ADS restoreState() accepts raw XML (sniffed via "<?xml") or compressed
  // state; uncompress so we can inspect and rewrite the dock tree.
  QByteArray xml = state.startsWith("<?xml") ? state : qUncompress(state);
  if (xml.isEmpty())
    return state;

  // Drop duplicate <Widget> entries that share an objectName. Older sessions
  // could serialize the same scene dock more than once (a closed dock used to
  // linger in the manager, so reopening created a second dock with the same
  // name). ADS re-parents the single live dock for each occurrence, which
  // desyncs the area's tab bar and crashes on the next insertion. Keep the
  // first occurrence; applyLayoutState()'s re-dock pass re-shows it if it was
  // the closed one. Empty areas left behind are dropped by ADS on restore.
  QXmlStreamReader reader(xml);
  QByteArray out;
  QXmlStreamWriter writer(&out);
  QSet<QString> seen;
  bool changed = false;
  while (!reader.atEnd()) {
    const auto token = reader.readNext();
    if (token == QXmlStreamReader::StartElement &&
        reader.name() == QLatin1String("Widget")) {
      const QString name = reader.attributes().value("Name").toString();
      if (seen.contains(name)) {
        reader.skipCurrentElement();
        changed = true;
        continue;
      }
      seen.insert(name);
    }
    writer.writeCurrentToken(reader);
  }

  if (reader.hasError() || !changed)
    return state;
  return out;
}

// The dock objectNames a captured layout mentions, open or closed.
QSet<QString> PhMainWindow::layoutWidgetNames(const QByteArray &state) {
  QSet<QString> names;
  const QByteArray xml = state.startsWith("<?xml") ? state : qUncompress(state);
  if (xml.isEmpty())
    return names;
  QXmlStreamReader reader(xml);
  while (!reader.atEnd())
    if (reader.readNext() == QXmlStreamReader::StartElement &&
        reader.name() == QLatin1String("Widget"))
      names.insert(reader.attributes().value("Name").toString());
  return names;
}

void PhMainWindow::rebindViewportArea() {
  if (!_placeholderDock)
    return;
  auto *area = _placeholderDock->dockAreaWidget();
  if (!area || area == _viewportArea)
    return;
  _viewportArea = area;
  connect(_viewportArea, &ads::CDockAreaWidget::currentChanged, this,
          &PhMainWindow::onViewportAreaCurrentChanged, Qt::UniqueConnection);
}

void PhMainWindow::saveLastProjectPath(const QString &tomlPath) {
  if (auto *ui = phUiState()) {
    ui->lastProjectPath = tomlPath.toStdString();
    ui->lastBrowseDir = QFileInfo(tomlPath).absolutePath().toStdString();
  }
  pushRecentProject(tomlPath);
}

void PhMainWindow::pushRecentProject(const QString &tomlPath) {
  auto *ui = phUiState();
  if (!ui)
    return;
  const std::string path = tomlPath.toStdString();
  std::erase(ui->recentProjects, path);
  ui->recentProjects.insert(ui->recentProjects.begin(), path);
  if (ui->recentProjects.size() > 8)
    ui->recentProjects.resize(8);
  phPersistUiState();
}

void PhMainWindow::refreshEditorState() {
  auto *ui = phUiState();

  QVariantList recent;
  std::vector<std::string> stillThere;
  if (ui) {
    for (const std::string &path : ui->recentProjects) {
      const QString qpath = QString::fromStdString(path);
      if (!QFileInfo::exists(qpath))
        continue; // moved or deleted since it was last opened
      stillThere.push_back(path);
      QVariantMap entry;
      entry["name"] = QFileInfo(qpath).absoluteDir().dirName();
      entry["path"] = qpath;
      recent.push_back(entry);
    }
    if (stillThere.size() != ui->recentProjects.size()) {
      ui->recentProjects = std::move(stillThere);
      phPersistUiState();
    }
  }
  _editorState->setRecentProjects(recent);

  const bool open = !_phantomTomlPath.isEmpty();
  const QString name =
      open ? QFileInfo(_phantomTomlPath).absoluteDir().dirName() : QString();
  _editorState->setProject(open, name);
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

void PhMainWindow::applyMcpConfig() {
  auto *mcp = PhEngine::getInstance().getSubsystem<PhMcpServer>();
  if (!mcp)
    return;

  const auto *settings = PhSettingsServer::section<PhMcpSettings>();
  if (!settings)
    return;
  const PhMcpSettings &cfg = *settings;

  if (!cfg.enabled) {
    if (_mcpServedPort != 0) {
      mcp->stop();
      _mcpServedPort = 0;
    }
    return;
  }

  const auto port = static_cast<uint16_t>(cfg.port);
  if (_mcpServedPort == port)
    return; // already serving on the requested port
  if (_mcpServedPort != 0)
    mcp->stop(); // moved to another port: release the old one first

  // Run tool handlers on the GUI thread (where the live scene is owned),
  // blocking the HTTP worker until the call completes.
  mcp->setDispatcher([](std::function<void()> task) {
    QMetaObject::invokeMethod(
        qApp, [task = std::move(task)]() { task(); },
        Qt::BlockingQueuedConnection);
  });
  mcp->setAuthToken(cfg.token);
  mcp->setToolAllowlist(cfg.tools);

  if (mcp->serveHttp(port)) {
    _mcpServedPort = mcp->httpPort();
    PH_LOG_INFO("MCP server: http://127.0.0.1:{}/mcp", _mcpServedPort);
  } else {
    _mcpServedPort = 0;
    PH_LOG_ERROR("MCP server: failed to bind port {}", port);
  }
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

ads::CDockWidget *
PhMainWindow::createPanelDock(const QString &title, const QString &qmlFile,
                              const QList<QPair<QString, QObject *>> &props) {
  auto *dock = _dockManager->createDockWidget(title);
  applyDockIcon(dock, dockIconName(title));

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

  dock->setWidget(qw);
  return dock;
}
