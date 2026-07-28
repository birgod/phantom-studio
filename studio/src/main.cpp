#include <PhBranding.hpp>
#include <PhEditor.hpp>
#include <PhEngine.hpp>
#include <QApplication>
#include <QMessageBox>
#include <QStringList>
#include <QtGlobal>

namespace {

// The recovery flags, mapped onto the environment variables PhPluginServer
// reads. Handled here rather than in the engine because argv is the editor's
// to parse; a headless run sets the same variables directly.
//
//   --safe-mode              start with no plugins at all
//   --disable-plugin <id>    start without this one (repeatable)
void applyRecoveryFlags(int argc, char *argv[]) {
  QStringList disabled;
  for (int i = 1; i < argc; ++i) {
    const QString argument = QString::fromLocal8Bit(argv[i]);
    if (argument == QLatin1String("--safe-mode"))
      qputenv("PH_SAFE_MODE", "1");
    else if (argument == QLatin1String("--disable-plugin") && i + 1 < argc)
      disabled.append(QString::fromLocal8Bit(argv[++i]));
  }
  if (!disabled.isEmpty())
    qputenv("PH_DISABLE_PLUGINS", disabled.join(QLatin1Char(',')).toUtf8());
}

} // namespace

int main(int argc, char *argv[]) {
  applyRecoveryFlags(argc, argv);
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
