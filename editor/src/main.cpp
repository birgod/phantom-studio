#include "BgfxRenderer.hpp"
#include "MainWindow.hpp"
#include <PhEngine.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGLRhi);
  qmlRegisterType<BgfxRenderer>("Phantom", 1, 0, "BgfxRenderer");

  PhEngine::getInstance().initialize();

  MainWindow mainWindow;
  mainWindow.show();

  int result = app.exec();

  PhEngine::getInstance().finalize();

  return result;
}
