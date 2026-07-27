#include <PhBranding.hpp>
#include <PhEditor.hpp>
#include <PhEngine.hpp>
#include <QApplication>
#include <QMessageBox>
#include <QtGlobal>

int main(int argc, char *argv[]) {
  PhEditor::configureQtQuickControlsStyle();

  QApplication app(argc, argv);
  // No organization name: keeps user themes at ~/.config/Phantom Studio/themes
  // rather than nesting them one level deeper.
  app.setApplicationName("Phantom Studio");
  app.setWindowIcon(PhBranding::appIcon());
#ifdef Q_OS_LINUX
  // Wayland ignores setWindowIcon and resolves the icon through the desktop
  // entry instead, matched by this name (branding/dist/linux/*.desktop).
  app.setDesktopFileName("phantomstudio");
#endif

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
