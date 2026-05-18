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

  PhMainWindow mainWindow;
  mainWindow.showMaximized();

  int result = app.exec();

  PhEngine::getInstance().finalize();
  return result;
}
