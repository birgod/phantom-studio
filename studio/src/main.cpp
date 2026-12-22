#include <PhEditor.hpp>
#include <PhEngine.hpp>
#include <common/PhBranding.hpp>
#include <core/PhLog.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>

#include <QApplication>
#include <QMessageBox>
#include <QStringList>
#include <QtGlobal>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

// What the engine is started with: the environment, and the recovery flags
// over it. argv is the editor's to parse, so they are read here.
//
//   --safe-mode              start with no plugins at all
//   --disable-plugin <id>    start without this one (repeatable)
//   --secret <name>=<secret> a password or key an asset names, for this run
PhEngineConfig engineConfig(int argc, char *argv[]) {
  PhEngineConfig config = PhEngineConfig::fromEnvironment();
  config.lastProject = true;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    if (argument == "--safe-mode")
      config.safeMode = true;
    else if (argument == "--disable-plugin" && i + 1 < argc)
      config.disabledPlugins.emplace_back(argv[++i]);
    else if (argument == "--secret" && i + 1 < argc)
      config.addSecret(argv[++i]);
  }
  return config;
}

// `--run <project> [...]`: the project played as a show, by PhantomRuntime
// beside this executable -- the engine alone, no Qt started. Everything after
// --run is its. On POSIX this process becomes it (signals and the terminal
// reach the runtime as they are); Windows has no exec, so it is started and
// waited for. Returns the runtime's exit code, or -1 when it is not asked.
int runInsteadIfAsked(int argc, char *argv[]) {
  if (argc < 2 || std::strcmp(argv[1], "--run") != 0)
    return -1;
#ifdef _WIN32
  const auto program = PhFilePath::exeRoot() / "PhantomRuntime.exe";
  std::vector<std::wstring> words{program.wstring()};
  for (int i = 2; i < argc; ++i)
    words.push_back(PhFilePath::fromUtf8(argv[i]).wstring());
  std::vector<const wchar_t *> pointers;
  for (auto &word : words)
    pointers.push_back(word.c_str());
  pointers.push_back(nullptr);
  const intptr_t code = _wspawnv(_P_WAIT, words[0].c_str(), pointers.data());
#else
  const std::string program =
      PhFilePath::toUtf8(PhFilePath::exeRoot() / "PhantomRuntime");
  std::vector<char *> words{const_cast<char *>(program.c_str())};
  for (int i = 2; i < argc; ++i)
    words.push_back(argv[i]);
  words.push_back(nullptr);
  execv(program.c_str(), words.data());
  const int code = -1; // only reached when it could not be started
#endif
  if (code < 0) {
    std::fprintf(stderr, "PhantomStudio: could not start PhantomRuntime\n");
    return 1;
  }
  return static_cast<int>(code);
}

// Qt's own messages -- above all a QML error in a panel -- belong in the Log
// panel with everything else. Without this they go to stderr, where nobody
// running the editor sees them.
void routeQtMessagesToTheLog(QtMsgType type, const QMessageLogContext &context,
                             const QString &message) {
  const auto level = type == QtDebugMsg      ? PhLog::Level::Debug
                     : type == QtInfoMsg     ? PhLog::Level::Info
                     : type == QtWarningMsg  ? PhLog::Level::Warn
                     : type == QtCriticalMsg ? PhLog::Level::Error
                                             : PhLog::Level::Critical;
  // A QML warning names the .qml file and line it came from; that is where the
  // reader has to go, so the entry points there rather than at this function.
  // Without one the entry names no place: this function is not where it is.
  PhLog::logAt(level, context.file, context.file ? context.line : 0,
               message.toStdString());
  if (type == QtFatalMsg)
    abort();
}

} // namespace

int main(int argc, char *argv[]) {
  if (const int code = runInsteadIfAsked(argc, argv); code >= 0)
    return code;
  PhEnvironment::addToolFolders(); // no thread may read it yet
  qInstallMessageHandler(routeQtMessagesToTheLog);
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
  auto &engine = PhEngine::instance();
  auto &editor = PhEditor::instance();

  if (!engine.initialize(engineConfig(argc, argv))) {
    QMessageBox::critical(nullptr, "Phantom Studio",
                          "Failed to initialize Phantom Engine.");
    return 1;
  }

  if (!editor.initialize(engine)) {
    QMessageBox::critical(nullptr, "Phantom Studio",
                          "Failed to initialize Phantom Editor.");
    engine.finalize();
    return 1;
  }

  // Up as the launch says: --tray starts in the system tray, --editor in the
  // editor, and otherwise the project opened decides (PhStartupSettings).
  editor.show();

  const int exitCode = app.exec();

  editor.finalize();
  engine.finalize();

  return exitCode;
}
