#include "PhApplication.hpp"
#include <PhEngine.hpp>
#include <PhMainWindow.hpp>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

PhApplication::PhApplication(int &argc, char **argv)
    : QApplication(argc, argv) {
  setApplicationName("Phantom Studio");
#if defined(Q_OS_MACOS)
  QQuickWindow::setGraphicsApi(QSGRendererInterface::MetalRhi);
#elif defined(Q_OS_WIN)
  QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D12);
#else
  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
#endif
  PhEngine::getInstance().initialize();
}

PhApplication::~PhApplication() { PhEngine::getInstance().finalize(); }

int PhApplication::run() {
  // PhMainWindow must be destroyed before PhEngine::finalize() in destructor.
  PhMainWindow mainWindow;
  mainWindow.showMaximized();

  QTimer updateTimer;
  // Default (CoarseTimer) routes through WM_TIMER on Windows, which is pinned
  // to the ~15.6ms system tick and starves under event-loop load, capping the
  // engine loop near 30-60Hz. PreciseTimer uses the multimedia timer for ~1ms
  // accuracy so the loop actually runs at the requested rate.
  updateTimer.setTimerType(Qt::PreciseTimer);
  QObject::connect(&updateTimer, &QTimer::timeout, [] {
    PhEngine::getInstance().update(PhEventPollMode::InputDevicesOnly);
  });
  updateTimer.start(1);

  return exec();
}
