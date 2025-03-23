/*#include "Widget.hpp"

#include <QApplication>
#include <QSurfaceFormat>

int main(int argc, char *argv[]) {
  QApplication a(argc, argv);

  qputenv("QT_ASSUME_STDERR_HAS_CONSOLE", "1");

  QSurfaceFormat format;
  format.setVersion(4, 6);
  format.setProfile(QSurfaceFormat::CoreProfile);
  format.setDepthBufferSize(24);
  format.setStencilBufferSize(8);
  QSurfaceFormat::setDefaultFormat(format);

  Widget w;
  w.show();
  return a.exec();
}*/

#include "BgfxRenderer.hpp"
#include <QApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSurfaceFormat>

int main(int argc, char *argv[]) {

  // qputenv("QSG_RHI_BACKEND", "opengl");
  // QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

  // Qt 6.9のアプリケーション設定
  QGuiApplication app(argc, argv);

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

  // Qt 6.9のQMLエンジン
  QQmlApplicationEngine engine;

  qmlRegisterType<BgfxRenderer>("Phantom", 1, 0, "BgfxRenderer");

  // エラーハンドリング
  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreated, &app,
      [](QObject *obj, const QUrl &objUrl) {
        if (!obj) {
          qCritical() << "Failed to load QML file:" << objUrl;
          QCoreApplication::exit(-1);
        }
      },
      Qt::QueuedConnection);

  engine.loadFromModule("Phantom", "Main");

  return app.exec();
}
