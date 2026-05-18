#include "PhMainWindow.hpp"
#include "PhAssetBrowserModel.hpp"
#include "PhAssetPropertyModel.hpp"
#include "PhEditorConfigBackend.hpp"
#include "PhPropertyModel.hpp"
#include "PhScene3dView.hpp"
#include "PhSceneHierarchyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhCamera3d.hpp>
#include <PhConfigBackend.hpp>
#include <PhEngine.hpp>
#include <PhNode3d.hpp>
#include <PhProjectConfig.hpp>
#include <PhResourceServer.hpp>
#include <PhScene3d.hpp>
#include <PhVector.hpp>
#include <QAction>
#include <QDebug>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenuBar>
#include <QMessageBox>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSettings>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "DockAreaWidget.h"
#include "DockManager.h"
#include "DockSplitter.h"
#include "DockWidget.h"
#include "ads_globals.h"

PhMainWindow::PhMainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle("Phantom Studio");
  setMinimumSize(1280, 720);
  setupMenuBar();

  setCentralWidget(new QWidget());

  _hierarchyModel = new PhSceneHierarchyModel(this);
  _propertyModel = new PhPropertyModel(this);

  _assetModel = new PhAssetBrowserModel(this);
  _assetPropertyModel = new PhAssetPropertyModel(this);
  auto &engine = PhEngine::getInstance();
  _assetModel->setResourceServer(engine.getServer<PhResourceServer>());
  _assetModel->setAssetServer(engine.getServer<PhAssetServer>());
  _assetPropertyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _assetPropertyModel->setResourceServer(engine.getServer<PhResourceServer>());
  _hierarchyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _hierarchyModel->setResourceServer(engine.getServer<PhResourceServer>());
  _propertyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _propertyModel->setResourceServer(engine.getServer<PhResourceServer>());
  const QString projectRoot = QString::fromStdString(engine.getProjectRoot());
  if (!projectRoot.isEmpty()) {
    _assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
    _assetModel->setDataPath(QDir(projectRoot).filePath("data"));
  }
  connect(_assetModel, &PhAssetBrowserModel::assetSelected,
          _assetPropertyModel, &PhAssetPropertyModel::loadAsset);

  _dockManager = new ads::CDockManager(this);

  auto *hierarchyDock = createPanelDock("Hierarchy", "qrc:/src/HierarchyPanel.qml",
      {{"hierarchyModel", _hierarchyModel}, {"propertyModel", _propertyModel}});

  auto *viewportDock = createPanelDock("Viewport", "qrc:/src/ViewportPanel.qml", {});
  _viewportWidget = qobject_cast<QQuickWidget *>(viewportDock->widget());

  auto *propertiesDock = createPanelDock("Properties", "qrc:/src/PropertiesPanel.qml",
      {{"propertyModel", _propertyModel}, {"assetPropertyModel", _assetPropertyModel}});

  auto *assetDock = createPanelDock("Assets", "qrc:/src/AssetPanel.qml",
      {{"assetModel", _assetModel}, {"hierarchyModel", _hierarchyModel}});
  if (auto *qw = qobject_cast<QQuickWidget *>(assetDock->widget()))
    qw->setAcceptDrops(true);

  auto *centerArea = _dockManager->addDockWidget(ads::CenterDockWidgetArea, viewportDock);
  _hierarchyArea = _dockManager->addDockWidget(ads::LeftDockWidgetArea, hierarchyDock, centerArea);
  _dockManager->addDockWidget(ads::RightDockWidgetArea, propertiesDock, centerArea);
  _assetsArea = _dockManager->addDockWidget(ads::BottomDockWidgetArea, assetDock, centerArea);

  const QString lastProject =
      QSettings("PhantomStudio", "PhantomStudio").value("lastProjectPath").toString();
  if (!lastProject.isEmpty() && QFileInfo::exists(lastProject))
    loadProject(lastProject);
  else
    createDefaultScene();
}

PhMainWindow::~PhMainWindow() = default;

void PhMainWindow::setScene(PhScene3d *scene) {
  _hierarchyModel->setScene(scene);

  if (!_viewportWidget)
    return;

  auto *root = _viewportWidget->rootObject();
  if (root) {
    if (auto *view = root->findChild<PhScene3dView *>())
      view->setScene(scene);
  } else {
    _pendingScene = scene;
  }
}

void PhMainWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  if (_pendingScene) {
    setScene(_pendingScene);
    _pendingScene = nullptr;
  }
  applyInitialPanelSizes();
}

void PhMainWindow::applyInitialPanelSizes() {
  // Resize horizontal splitter: hierarchy | viewport+properties | (properties)
  if (_hierarchyArea) {
    auto *s = ads::internal::findParent<ads::CDockSplitter *>(_hierarchyArea);
    if (s && s->orientation() == Qt::Horizontal) {
      const int total = s->width();
      const int side = total / 5;  // ~20% each side
      const QList<int> sizes = s->sizes();
      if (sizes.size() == 3)
        s->setSizes({side, total - 2 * side, side});
    }
  }
  // Resize vertical splitter: main | assets
  if (_assetsArea) {
    auto *s = ads::internal::findParent<ads::CDockSplitter *>(_assetsArea);
    if (s && s->orientation() == Qt::Vertical) {
      const int total = s->height();
      const int bottom = total / 4;  // ~25% bottom
      const QList<int> sizes = s->sizes();
      if (sizes.size() == 2)
        s->setSizes({total - bottom, bottom});
    }
  }
}

// ── Default scene ─────────────────────────────────────────────────────────────

void PhMainWindow::createDefaultScene() {
  _scene = std::make_unique<PhScene3d>();
  _scene->start();

  auto *camNode = new PhNode3d("EditorCamera");
  camNode->transform().setPosition(PhVector3f(0.0f, 1.0f, 5.0f));
  auto cam = std::make_shared<PhCamera3d>();
  cam->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
  camNode->addComponent(cam);
  _scene->getRootNode()->addChild(camNode);
  _scene->setActiveCamera(cam.get());
  _editorCamera = cam.get();

  setScene(_scene.get());
}

// ── Menu bar ──────────────────────────────────────────────────────────────────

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

  auto *actQuit = new QAction(tr("&Quit"), this);
  actQuit->setShortcut(QKeySequence::Quit);
  connect(actQuit, &QAction::triggered, this, &QWidget::close);
  fileMenu->addAction(actQuit);
}

void PhMainWindow::newProject() {
  const QString startPath = QDir(lastBrowseDir()).filePath(tr("NewProject"));
  const QString projectDir =
      QFileDialog::getSaveFileName(this, tr("New Project"), startPath);
  if (projectDir.isEmpty()) return;
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets") ||
      !dir.mkpath("data")   || !dir.mkpath("scenes") ||
      !dir.mkpath("graphs")) {
    QMessageBox::critical(this, tr("Error"),
                          tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  PhProjectConfig projCfg;
  projCfg.name = QFileInfo(projectDir).fileName().toStdString();
  PhConfigBackend::saveProject(projCfg, dir.filePath("phantom.toml").toStdString());
  PhConfigBackend::saveEngine(PhEngineConfig{}, dir.filePath("engine.toml").toStdString());
  PhConfigBackend::savePlugin(PhPluginConfig{}, dir.filePath("plugins.toml").toStdString());

  loadProject(dir.filePath("phantom.toml"));
}

void PhMainWindow::openProject() {
  const QString startDir = lastBrowseDir();
  const QString projectDir =
      QFileDialog::getExistingDirectory(this, tr("Open Project"), startDir);
  if (projectDir.isEmpty()) return;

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

  const QString editorPath =
      QDir(QString::fromStdString(engine.getProjectRoot())).filePath("editor.toml");
  saveEditorConfig(editorPath);

  if (!ok)
    QMessageBox::warning(this, tr("Save Failed"),
                         tr("Failed to save project:\n%1").arg(_phantomTomlPath));
}

void PhMainWindow::saveProjectAs() {
  const QString defaultName = _phantomTomlPath.isEmpty()
      ? tr("NewProject")
      : QFileInfo(_phantomTomlPath).absoluteDir().dirName();
  const QString startPath = QDir(lastBrowseDir()).filePath(defaultName);
  const QString projectDir =
      QFileDialog::getSaveFileName(this, tr("Save Project As"), startPath);
  if (projectDir.isEmpty()) return;
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets") ||
      !dir.mkpath("data")   || !dir.mkpath("scenes") ||
      !dir.mkpath("graphs")) {
    QMessageBox::critical(this, tr("Error"),
                          tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  PhProjectConfig projCfg;
  projCfg.name = QFileInfo(projectDir).fileName().toStdString();
  PhConfigBackend::saveProject(projCfg, dir.filePath("phantom.toml").toStdString());
  PhConfigBackend::saveEngine(PhEngineConfig{}, dir.filePath("engine.toml").toStdString());
  PhConfigBackend::savePlugin(PhPluginConfig{}, dir.filePath("plugins.toml").toStdString());

  _phantomTomlPath = dir.filePath("phantom.toml");

  auto &engine = PhEngine::getInstance();
  engine.load(_phantomTomlPath.toStdString());

  saveEditorConfig(dir.filePath("editor.toml"));
  saveLastProjectPath(_phantomTomlPath);

  setWindowTitle(QString("Phantom Studio — %1").arg(QFileInfo(projectDir).fileName()));
}

void PhMainWindow::loadProject(const QString &phantomTomlPath) {
  auto &engine = PhEngine::getInstance();
  if (!engine.load(phantomTomlPath.toStdString())) {
    QMessageBox::critical(this, tr("Load Failed"),
                          tr("Failed to load project:\n%1").arg(phantomTomlPath));
    return;
  }

  _phantomTomlPath = phantomTomlPath;
  saveLastProjectPath(phantomTomlPath);

  const QString editorPath =
      QDir(QString::fromStdString(engine.getProjectRoot())).filePath("editor.toml");
  loadEditorConfig(editorPath);

  applyProjectToUi();

  setWindowTitle(QString("Phantom Studio — %1")
                     .arg(QFileInfo(phantomTomlPath).absoluteDir().dirName()));
}

void PhMainWindow::applyProjectToUi() {
  auto &engine = PhEngine::getInstance();
  _assetModel->setResourceServer(engine.getServer<PhResourceServer>());
  _assetModel->setAssetServer(engine.getServer<PhAssetServer>());
  _assetPropertyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _assetPropertyModel->setResourceServer(engine.getServer<PhResourceServer>());
  _hierarchyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _hierarchyModel->setResourceServer(engine.getServer<PhResourceServer>());
  _propertyModel->setAssetServer(engine.getServer<PhAssetServer>());
  _propertyModel->setResourceServer(engine.getServer<PhResourceServer>());

  const QString projectRoot = QString::fromStdString(engine.getProjectRoot());
  if (!projectRoot.isEmpty()) {
    _assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
    _assetModel->setDataPath(QDir(projectRoot).filePath("data"));
  }
}

// ── Settings helpers ──────────────────────────────────────────────────────────

static QSettings appSettings() {
  return QSettings("PhantomStudio", "PhantomStudio");
}

void PhMainWindow::saveLastProjectPath(const QString &tomlPath) {
  auto s = appSettings();
  s.setValue("lastProjectPath", tomlPath);
  s.setValue("lastBrowseDir", QFileInfo(tomlPath).absolutePath());
}

QString PhMainWindow::lastBrowseDir() const {
  const QString saved = appSettings().value("lastBrowseDir").toString();
  if (!saved.isEmpty() && QFileInfo::exists(saved)) return saved;
  return QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
}

// ── Editor config ─────────────────────────────────────────────────────────────

bool PhMainWindow::loadEditorConfig(const QString &path) {
  return PhEditorConfigBackend::load(_editorConfig, path.toStdString());
}

bool PhMainWindow::saveEditorConfig(const QString &path) const {
  return PhEditorConfigBackend::save(_editorConfig, path.toStdString());
}

// ── Panel dock helper ─────────────────────────────────────────────────────────

ads::CDockWidget *
PhMainWindow::createPanelDock(const QString &title, const QString &qmlFile,
                               const QList<QPair<QString, QObject *>> &props) {
  auto *dock = _dockManager->createDockWidget(title);

  auto *qw = new QQuickWidget();
  qw->engine()->setOutputWarningsToStandardError(true);
  connect(qw->engine(), &QQmlEngine::warnings,
          [title](const QList<QQmlError> &warns) {
            for (const auto &w : warns)
              qCritical() << "[QML:" << title << "]" << w.toString();
          });

  auto *ctx = qw->rootContext();
  for (const auto &[name, obj] : props)
    ctx->setContextProperty(name, obj);

  qw->setSource(QUrl(qmlFile));

  if (qw->status() == QQuickWidget::Error)
    qDebug() << "[QML:" << title << "] loading errors:" << qw->errors();

  qw->setResizeMode(QQuickWidget::SizeRootObjectToView);
  qw->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  dock->setWidget(qw);
  return dock;
}
