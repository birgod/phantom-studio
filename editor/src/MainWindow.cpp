#include "MainWindow.hpp"
#include "PhPropertyModel.hpp"
#include "PhResourceBrowserModel.hpp"
#include "PhSceneHierarchyModel.hpp"
#include "PhScene3dView.hpp"
#include <PhEngine.hpp>
#include <PhResourceServer.hpp>
#include <QDebug>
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

  QWidget *centralWidget = new QWidget();
  setCentralWidget(centralWidget);

  m_hierarchyModel = new PhSceneHierarchyModel(this);
  m_propertyModel = new PhPropertyModel(this);

  m_resourceModel = new PhResourceBrowserModel(this);
  auto *rs = PhEngine::getInstance().getServer<PhResourceServer>();
  if (rs) {
    m_resourceModel->setResourceServer(rs);
    m_resourceModel->setRootPath(QString::fromStdString(rs->getProjectRoot()));
  }

  m_DockManager = new ads::CDockManager(this);

  auto *hierarchyDock = createPanelDock("Hierarchy", "qrc:/src/HierarchyPanel.qml",
      {{"hierarchyModel", m_hierarchyModel}, {"propertyModel", m_propertyModel}});

  auto *viewportDock = createPanelDock("Viewport", "qrc:/src/ViewportPanel.qml", {});
  m_viewportWidget = qobject_cast<QQuickWidget *>(viewportDock->widget());

  auto *propertiesDock = createPanelDock("Properties", "qrc:/src/PropertiesPanel.qml",
      {{"propertyModel", m_propertyModel}});

  auto *resourceDock = createPanelDock("Resources", "qrc:/src/ResourcePanel.qml",
      {{"resourceModel", m_resourceModel}, {"hierarchyModel", m_hierarchyModel}});

  auto *centerArea = m_DockManager->addDockWidget(ads::CenterDockWidgetArea, viewportDock);
  m_DockManager->addDockWidget(ads::LeftDockWidgetArea, hierarchyDock, centerArea);
  m_DockManager->addDockWidget(ads::RightDockWidgetArea, propertiesDock, centerArea);
  m_DockManager->addDockWidget(ads::BottomDockWidgetArea, resourceDock, centerArea);
}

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
