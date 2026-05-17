#include "MainWindow.hpp"
#include "PhPropertyModel.hpp"
#include "PhResourceBrowserModel.hpp"
#include "PhSceneHierarchyModel.hpp"
#include "PhScene3dView.hpp"
#include <PhEngine.hpp>
#include <PhResourceServer.hpp>
#include <PhScene3d.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");
  qmlRegisterUncreatableType<PhSceneHierarchyModel>("Phantom", 1, 0,
      "PhSceneHierarchyModel", "Created by engine");
  qmlRegisterUncreatableType<PhPropertyModel>("Phantom", 1, 0,
      "PhPropertyModel", "Created by engine");
  qmlRegisterUncreatableType<PhResourceBrowserModel>("Phantom", 1, 0,
      "PhResourceBrowserModel", "Created by engine");

  PhEngine::getInstance().initialize();

  auto *rs = PhEngine::getInstance().getServer<PhResourceServer>();
  rs->setProjectRoot(".");

  auto scene3d = std::make_unique<PhScene3d>();
  scene3d->start();

  MainWindow mainWindow;
  mainWindow.setScene(scene3d.get());
  mainWindow.show();

  int result = app.exec();

  PhEngine::getInstance().finalize();
  return result;
}
