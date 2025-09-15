#include "BgfxRenderer.hpp"
#include "MainWindow.hpp"
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char *argv[]) {

  // Qt 6.9のアプリケーション設定
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  // OpenGL RHIバックエンドを強制使用
  QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGLRhi);

  // QML型の登録
  qmlRegisterType<BgfxRenderer>("Phantom", 1, 0, "BgfxRenderer");

  // メインウィンドウを作成して表示
  MainWindow mainWindow;
  mainWindow.show();

  return app.exec();
}
