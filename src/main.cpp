#include "BgfxRenderer.hpp"
#include "MainWindow.hpp"
#include <QApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSurfaceFormat>

int main(int argc, char *argv[]) {
  // Qt アプリケーション設定
  QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

  // Qt 6.9のアプリケーション設定
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  // OpenGL RHIバックエンドを強制使用
  QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGLRhi);
  qDebug() << "Using OpenGL RHI backend";

  // OpenGL設定の最適化
  /*QSurfaceFormat format;
  format.setVersion(4, 6);
  format.setProfile(QSurfaceFormat::CoreProfile);
  format.setDepthBufferSize(24);
  format.setStencilBufferSize(8);
  format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
  format.setSamples(0); // MSAAは無効化（bgfxで制御）
  QSurfaceFormat::setDefaultFormat(format);*/

  // QML型の登録
  qmlRegisterType<BgfxRenderer>("Phantom", 1, 0, "BgfxRenderer");

  // メインウィンドウを作成して表示
  MainWindow mainWindow;
  mainWindow.show();

  return app.exec();
}
