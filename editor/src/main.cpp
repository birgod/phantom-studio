#include "MainWindow.hpp"
#include "SdlGpuRenderer.hpp"
#include <PhEngine.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  // Use Vulkan RHI for SDL_GPU interop
  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  qmlRegisterType<SdlGpuRenderer>("Phantom", 1, 0, "SdlGpuRenderer");

  // Initialize PhEngine (which initializes PhGraphicsServer with SDL_GPU)
  PhEngine::getInstance().initialize();

  MainWindow mainWindow;
  mainWindow.show();

  int result = app.exec();

  // Shutdown PhEngine
  PhEngine::getInstance().finalize();

  return result;
}
