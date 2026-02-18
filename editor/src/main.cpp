#include "MainWindow.hpp"
#include "PhScene3dView.hpp"
#include <PhEngine.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  // Use Vulkan RHI for SDL_GPU interop
  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");

  // Initialize PhEngine (which initializes PhGraphicsServer with SDL_GPU)
  PhEngine::getInstance().initialize();

  MainWindow mainWindow;
  mainWindow.show();

  int result = app.exec();

  // Shutdown PhEngine
  PhEngine::getInstance().finalize();

  return result;
}
