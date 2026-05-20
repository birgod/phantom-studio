#include "PhMainWindow.hpp"
#include <PhEngine.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);

  PhEngine::getInstance().initialize();

  int result = 0;
  {
    PhMainWindow mainWindow;
    mainWindow.showMaximized();
    result = app.exec();
    // PhMainWindow destroyed here: PhScene3dRenderer/PhSceneLoop GPU textures
    // and all scene GPU resources are released before the device is destroyed.
  }

  PhEngine::getInstance().finalize();
  return result;
}
