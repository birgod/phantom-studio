#include "PhApplication.hpp"
#include <PhEngine.hpp>
#include <PhMainWindow.hpp>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

PhApplication::PhApplication(int &argc, char **argv) : QApplication(argc, argv) {
  setApplicationName("Phantom Studio");
  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  PhEngine::getInstance().initialize();
}

PhApplication::~PhApplication() { PhEngine::getInstance().finalize(); }

int PhApplication::run() {
  // PhMainWindow must be destroyed before PhEngine::finalize() in destructor.
  PhMainWindow mainWindow;
  mainWindow.showMaximized();

  QTimer updateTimer;
  QObject::connect(&updateTimer, &QTimer::timeout,
                   [] { PhEngine::getInstance().update(); });
  updateTimer.start(1);

  return exec();
}
