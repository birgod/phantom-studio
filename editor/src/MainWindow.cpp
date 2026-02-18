#include "MainWindow.hpp"
#include "PhScene3dView.hpp"
#include <QDebug>
#include <QQmlApplicationEngine>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSizePolicy>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

// QtADS関連のヘッダー
#include "DockManager.h"
#include "DockWidget.h"

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_DockManager(nullptr) {

  setWindowTitle("Phantom Studio");
  setMinimumSize(800, 600);

  // Central widgetを設定
  QWidget *centralWidget = new QWidget();
  setCentralWidget(centralWidget);

  // DockManagerを作成
  m_DockManager = new ads::CDockManager(this);

  auto qmlDockWidget = createQmlDockWidget();
  m_DockManager->addDockWidget(ads::CenterDockWidgetArea, qmlDockWidget);
}

void MainWindow::setScene(PhScene3d *scene) {
  if (!m_quickWidget) {
    return;
  }
  auto *root = m_quickWidget->rootObject();
  if (!root) {
    return;
  }
  auto *view = root->findChild<PhScene3dView *>();
  if (view) {
    view->setScene(scene);
  }
}

ads::CDockWidget *MainWindow::createQmlDockWidget() {
  // QQuickWidgetを作成
  ads::CDockWidget *dockWidget = m_DockManager->createDockWidget("Main");

  auto quickWidget = new QQuickWidget();
  m_quickWidget = quickWidget;

  if (!quickWidget) {
    qCritical() << "Failed to create QQuickWidget";
    return nullptr;
  }

  // QML エンジンの設定
  // quickWidget->engine()->addImportPath("qrc:/");

  // Main.qmlを読み込み
  quickWidget->setSource(QUrl("qrc:/src/App.qml"));

  // エラーハンドリング
  if (quickWidget->status() == QQuickWidget::Error) {
    qDebug() << "QML loading errors:" << quickWidget->errors();
    // エラーの場合もウィジェットは作成を続行
  }

  // ウィジェットの設定
  quickWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
  quickWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  dockWidget->setWidget(quickWidget);

  return dockWidget;
}
