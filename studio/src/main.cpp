#include <PhEditor.hpp>
#include <PhEngine.hpp>
#include <QApplication>
#include <QMessageBox>
#include <QtGlobal>

int main(int argc, char *argv[]) {
  if (!qEnvironmentVariableIsSet("QT_QUICK_CONTROLS_STYLE")) {
    qputenv("QT_QUICK_CONTROLS_STYLE", "FluentWinUI3");
  }

  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  PhEditor::configureQtQuickGraphicsApi();
  auto &engine = PhEngine::getInstance();
  auto &editor = PhEditor::getInstance();

  if (!engine.initialize() && !engine.isInitialized()) {
    QMessageBox::critical(nullptr, "Phantom Studio",
                          "Failed to initialize Phantom Engine.");
    return 1;
  }

  if (!editor.initialize()) {
    QMessageBox::critical(nullptr, "Phantom Studio",
                          "Failed to initialize Phantom Editor.");
    engine.finalize();
    return 1;
  }

  editor.show();

  const int exitCode = app.exec();

  editor.finalize();
  engine.finalize();

  return exitCode;
}
