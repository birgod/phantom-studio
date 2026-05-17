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
#include <QQuickItem>
#include <QQuickWidget>
#include <QSizePolicy>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "DockManager.h"
#include "DockWidget.h"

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
    m_resourceModel->setRootPath(
        QString::fromStdString(rs->getProjectRoot()));
  }

  m_DockManager = new ads::CDockManager(this);
  auto qmlDockWidget = createQmlDockWidget();
  m_DockManager->addDockWidget(ads::CenterDockWidgetArea, qmlDockWidget);
}

void MainWindow::setScene(PhScene3d *scene) {
  m_hierarchyModel->setScene(scene);

  if (!m_quickWidget)
    return;
  auto *root = m_quickWidget->rootObject();
  if (!root)
    return;
  auto *view = root->findChild<PhScene3dView *>();
  if (view)
    view->setScene(scene);
}

ads::CDockWidget *MainWindow::createQmlDockWidget() {
  ads::CDockWidget *dockWidget = m_DockManager->createDockWidget("Main");

  auto *quickWidget = new QQuickWidget();
  m_quickWidget = quickWidget;

  auto *ctx = quickWidget->rootContext();
  ctx->setContextProperty("hierarchyModel", m_hierarchyModel);
  ctx->setContextProperty("propertyModel", m_propertyModel);
  ctx->setContextProperty("resourceModel", m_resourceModel);

  quickWidget->engine()->setOutputWarningsToStandardError(true);
  connect(quickWidget->engine(), &QQmlEngine::warnings,
      [](const QList<QQmlError> &warns) {
        for (const auto &w : warns)
          qCritical() << "[QML]" << w.toString();
      });

  quickWidget->engine()->addImportPath("qrc:/src");
  quickWidget->setSource(QUrl("qrc:/src/App.qml"));

  if (quickWidget->status() == QQuickWidget::Error)
    qDebug() << "QML loading errors:" << quickWidget->errors();

  quickWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
  quickWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  dockWidget->setWidget(quickWidget);
  return dockWidget;
}
