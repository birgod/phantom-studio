#include "MainWindow.hpp"
#include "PhEditorConfigBackend.hpp"
#include "PhPropertyModel.hpp"
#include "PhAssetBrowserModel.hpp"
#include "PhSceneHierarchyModel.hpp"
#include "PhScene3dView.hpp"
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
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSizePolicy>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "DockManager.h"
#include "DockWidget.h"
#include <QShowEvent>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle("Phantom Studio");
  setMinimumSize(1280, 720);
  setupMenuBar();

  QWidget *centralWidget = new QWidget();
  setCentralWidget(centralWidget);

  m_hierarchyModel = new PhSceneHierarchyModel(this);
  m_propertyModel = new PhPropertyModel(this);

  m_assetModel = new PhAssetBrowserModel(this);
  auto *rs = PhEngine::getInstance().getServer<PhResourceServer>();
  if (rs) {
    m_assetModel->setResourceServer(rs);
    const QString projectRoot =
        QString::fromStdString(PhEngine::getInstance().getProjectRoot());
    if (!projectRoot.isEmpty()) {
      m_assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
      m_assetModel->setDataPath(QDir(projectRoot).filePath("data"));
    }
  }

  m_DockManager = new ads::CDockManager(this);

  auto *hierarchyDock = createPanelDock("Hierarchy", "qrc:/src/HierarchyPanel.qml",
      {{"hierarchyModel", m_hierarchyModel}, {"propertyModel", m_propertyModel}});

  auto *viewportDock = createPanelDock("Viewport", "qrc:/src/ViewportPanel.qml", {});
  m_viewportWidget = qobject_cast<QQuickWidget *>(viewportDock->widget());

  auto *propertiesDock = createPanelDock("Properties", "qrc:/src/PropertiesPanel.qml",
      {{"propertyModel", m_propertyModel}});

  auto *resourceDock = createPanelDock("Assets", "qrc:/src/AssetPanel.qml",
      {{"assetModel", m_assetModel}, {"hierarchyModel", m_hierarchyModel}});
  // QQuickWidget does not accept drops by default; enable for the DropArea in QML
  if (auto *qw = qobject_cast<QQuickWidget *>(resourceDock->widget()))
    qw->setAcceptDrops(true);

  auto *centerArea = m_DockManager->addDockWidget(ads::CenterDockWidgetArea, viewportDock);
  m_DockManager->addDockWidget(ads::LeftDockWidgetArea, hierarchyDock, centerArea);
  m_DockManager->addDockWidget(ads::RightDockWidgetArea, propertiesDock, centerArea);
  m_DockManager->addDockWidget(ads::BottomDockWidgetArea, resourceDock, centerArea);

  // No project loaded → show empty scene by default
  if (m_phantomTomlPath.isEmpty())
    createDefaultScene();
}

MainWindow::~MainWindow() = default;

void MainWindow::setScene(PhScene3d *scene) {
  m_hierarchyModel->setScene(scene);

  if (!m_viewportWidget)
    return;

  auto *root = m_viewportWidget->rootObject();
  if (root) {
    auto *view = root->findChild<PhScene3dView *>();
    if (view)
      view->setScene(scene);
  } else {
    m_pendingScene = scene;
  }
}

void MainWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  if (m_pendingScene) {
    setScene(m_pendingScene);
    m_pendingScene = nullptr;
  }
}

// ── Default scene ────────────────────────────────────────────────────────────

void MainWindow::createDefaultScene() {
  m_scene = std::make_unique<PhScene3d>();
  m_scene->start();

  auto *camNode = new PhNode3d("EditorCamera");
  camNode->transform().setPosition(PhVector3f(0.0f, 1.0f, 5.0f));
  auto cam = std::make_shared<PhCamera3d>();
  cam->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
  camNode->addComponent(cam);
  m_scene->getRootNode()->addChild(camNode);
  m_scene->setActiveCamera(cam.get());
  m_editorCamera = cam.get();

  setScene(m_scene.get());
}

// ── Menu bar ─────────────────────────────────────────────────────────────────

void MainWindow::setupMenuBar() {
  auto *fileMenu = menuBar()->addMenu(tr("&File"));

  auto *actNew = new QAction(tr("&New Project..."), this);
  actNew->setShortcut(QKeySequence::New);
  connect(actNew, &QAction::triggered, this, &MainWindow::newProject);
  fileMenu->addAction(actNew);

  auto *actOpen = new QAction(tr("&Open Project..."), this);
  actOpen->setShortcut(QKeySequence::Open);
  connect(actOpen, &QAction::triggered, this, &MainWindow::openProject);
  fileMenu->addAction(actOpen);

  fileMenu->addSeparator();

  auto *actSave = new QAction(tr("&Save Project"), this);
  actSave->setShortcut(QKeySequence::Save);
  connect(actSave, &QAction::triggered, this, &MainWindow::saveProject);
  fileMenu->addAction(actSave);

  auto *actSaveAs = new QAction(tr("Save Project &As..."), this);
  actSaveAs->setShortcut(QKeySequence::SaveAs);
  connect(actSaveAs, &QAction::triggered, this, &MainWindow::saveProjectAs);
  fileMenu->addAction(actSaveAs);

  fileMenu->addSeparator();

  auto *actQuit = new QAction(tr("&Quit"), this);
  actQuit->setShortcut(QKeySequence::Quit);
  connect(actQuit, &QAction::triggered, this, &QWidget::close);
  fileMenu->addAction(actQuit);
}

void MainWindow::newProject() {
  const QString name = QInputDialog::getText(this, tr("New Project"), tr("Project name:"));
  if (name.trimmed().isEmpty())
    return;

  const QString parentDir =
      QFileDialog::getExistingDirectory(this, tr("Select parent directory"));
  if (parentDir.isEmpty())
    return;

  const QString projectDir = QDir(parentDir).filePath(name.trimmed());
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets") ||
      !dir.mkpath("data")   || !dir.mkpath("scenes") ||
      !dir.mkpath("graphs")) {
    QMessageBox::critical(this, tr("Error"), tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  // Write default config files
  PhProjectConfig projCfg;
  projCfg.name = name.trimmed().toStdString();
  PhConfigBackend::saveProject(projCfg, dir.filePath("phantom.toml").toStdString());
  PhConfigBackend::saveEngine(PhEngineConfig{}, dir.filePath("engine.toml").toStdString());
  PhConfigBackend::savePlugin(PhPluginConfig{}, dir.filePath("plugins.toml").toStdString());

  loadProject(dir.filePath("phantom.toml"));
}

void MainWindow::openProject() {
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Open Project"), QString(),
      tr("Phantom Project (phantom.toml);;All Files (*)"));
  if (!path.isEmpty())
    loadProject(path);
}

void MainWindow::saveProject() {
  if (m_phantomTomlPath.isEmpty()) {
    saveProjectAs();
    return;
  }

  auto &engine = PhEngine::getInstance();
  const bool ok = engine.save(m_phantomTomlPath.toStdString());

  const QString editorPath =
      QDir(QString::fromStdString(engine.getProjectRoot())).filePath("editor.toml");
  saveEditorConfig(editorPath);

  if (!ok)
    QMessageBox::warning(this, tr("Save Failed"), tr("Failed to save project:\n%1").arg(m_phantomTomlPath));
}

void MainWindow::saveProjectAs() {
  const QString name = QInputDialog::getText(this, tr("Save Project As"), tr("Project name:"));
  if (name.trimmed().isEmpty())
    return;

  const QString parentDir =
      QFileDialog::getExistingDirectory(this, tr("Select parent directory"));
  if (parentDir.isEmpty())
    return;

  const QString projectDir = QDir(parentDir).filePath(name.trimmed());
  QDir dir(projectDir);
  if (!dir.mkpath(".") || !dir.mkpath("assets") ||
      !dir.mkpath("data")   || !dir.mkpath("scenes") ||
      !dir.mkpath("graphs")) {
    QMessageBox::critical(this, tr("Error"),
                          tr("Failed to create project directory:\n%1").arg(projectDir));
    return;
  }

  // Write config files (use existing engine/plugin config if a project was loaded)
  PhProjectConfig projCfg;
  projCfg.name = name.trimmed().toStdString();
  PhConfigBackend::saveProject(projCfg, dir.filePath("phantom.toml").toStdString());
  PhConfigBackend::saveEngine(PhEngineConfig{}, dir.filePath("engine.toml").toStdString());
  PhConfigBackend::savePlugin(PhPluginConfig{}, dir.filePath("plugins.toml").toStdString());

  // Point to the new location and save editor config
  m_phantomTomlPath = dir.filePath("phantom.toml");

  auto &engine = PhEngine::getInstance();
  engine.load(m_phantomTomlPath.toStdString());

  const QString editorPath = dir.filePath("editor.toml");
  saveEditorConfig(editorPath);

  setWindowTitle(QString("Phantom Studio — %1").arg(name.trimmed()));
}

void MainWindow::loadProject(const QString &phantomTomlPath) {
  auto &engine = PhEngine::getInstance();
  if (!engine.load(phantomTomlPath.toStdString())) {
    QMessageBox::critical(this, tr("Load Failed"),
                          tr("Failed to load project:\n%1").arg(phantomTomlPath));
    return;
  }

  m_phantomTomlPath = phantomTomlPath;

  const QString editorPath =
      QDir(QString::fromStdString(engine.getProjectRoot())).filePath("editor.toml");
  loadEditorConfig(editorPath);

  applyProjectToUi();

  setWindowTitle(QString("Phantom Studio — %1")
                     .arg(QFileInfo(phantomTomlPath).absoluteDir().dirName()));
}

void MainWindow::applyProjectToUi() {
  auto &engine = PhEngine::getInstance();
  if (auto *rs = engine.getServer<PhResourceServer>()) {
    m_assetModel->setResourceServer(rs);
  }
  const QString projectRoot =
      QString::fromStdString(engine.getProjectRoot());
  if (!projectRoot.isEmpty()) {
    m_assetModel->setRootPath(QDir(projectRoot).filePath("assets"));
    m_assetModel->setDataPath(QDir(projectRoot).filePath("data"));
  }
}

// ── Editor config ─────────────────────────────────────────────────────────────

bool MainWindow::loadEditorConfig(const QString &path) {
  const bool ok =
      PhEditorConfigBackend::load(m_editorConfig, path.toStdString());
  // Apply loaded settings that affect the window (extend as panels are added)
  return ok;
}

bool MainWindow::saveEditorConfig(const QString &path) const {
  return PhEditorConfigBackend::save(m_editorConfig, path.toStdString());
}

ads::CDockWidget *MainWindow::createPanelDock(const QString &title, const QString &qmlFile,
                                               const QList<QPair<QString, QObject *>> &props) {
  auto *dock = m_DockManager->createDockWidget(title);

  auto *qw = new QQuickWidget();
  qw->engine()->setOutputWarningsToStandardError(true);
  connect(qw->engine(), &QQmlEngine::warnings, [title](const QList<QQmlError> &warns) {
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
