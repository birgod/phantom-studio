#include "PhRosProcess.hpp"
#include "PhRosRuntime.hpp"
#include <PhLog.hpp>
#include <PhProcess.hpp>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

// Where this process keeps the scripts its children run from: one folder per
// Phantom Studio, so two of them never share a script.
fs::path scriptDir() {
#if defined(_WIN32)
  const auto pid = GetCurrentProcessId();
#else
  const auto pid = getpid();
#endif
  return fs::temp_directory_path() /
         ("PhantomROS-" + std::to_string(static_cast<long long>(pid)));
}

// A `ros2` that works: the Windows archive's ros2.exe is a launcher pinned to
// the Python of the machine that built it, so the CLI's script is run through
// the environment's Python instead. Nothing to shim where it is not that.
fs::path ros2Shim(const fs::path &root) {
#if defined(_WIN32)
  std::error_code ec;
  const fs::path cli = root / "Scripts" / "ros2-script.py";
  if (!fs::exists(cli, ec))
    return {};
  const fs::path dir = scriptDir() / "shim";
  fs::create_directories(dir, ec);
  std::ofstream(dir / "ros2.bat")
      << "@python \"" << cli.string() << "\" %*\r\n";
  return dir;
#else
  (void)root;
  return {};
#endif
}

// What a line of the child's output says about itself: rcutils marks its
// severity in brackets, and a node's INFO is chatter at the engine's level.
void logLine(const std::string &command, const std::string &line) {
  if (line.find("[ERROR]") != std::string::npos ||
      line.find("[FATAL]") != std::string::npos)
    PH_LOG_ERROR("ROS process '{}': {}", command, line);
  else if (line.find("[WARN]") != std::string::npos)
    PH_LOG_WARN("ROS process '{}': {}", command, line);
  else
    PH_LOG_DEBUG("ROS process '{}': {}", command, line);
}

std::atomic<uint64_t> g_scriptCount{0};

} // namespace

struct PhRosProcess::Impl {
  std::string command;
  // A PhProcess runs once, so each start() has its own.
  std::unique_ptr<PhProcess> process;
  std::thread reader;
  fs::path scriptPath;
  std::atomic<bool> stopping{false};
  mutable std::mutex mutex;
  std::optional<int> exitCode;
};

PhRosProcess::PhRosProcess() : _impl(std::make_unique<Impl>()) {}

PhRosProcess::~PhRosProcess() { stop(); }

std::string PhRosProcess::script(const std::string &command,
                                 const std::string &rosRoot,
                                 const std::string &shimDir) {
  const fs::path root(rosRoot);
  std::string text;
#if defined(_WIN32)
  // %-expansion is the batch file's; a command's own % is meant literally.
  std::string escaped;
  for (char c : command)
    escaped += c == '%' ? std::string("%%") : std::string(1, c);
  text += "@echo off\r\n";
  if (const fs::path pixi = PhRosRuntime::pixiEnvironment(rosRoot);
      !pixi.empty()) {
    // What `pixi shell` puts in place: the environment's programs and
    // libraries first, and the Qt the ROS tools with windows were built with.
    const std::string p = pixi.string();
    text += "set \"PATH=" + p + ";" + p + "\\Library\\mingw-w64\\bin;" + p +
            "\\Library\\usr\\bin;" + p + "\\Library\\bin;" + p + "\\Scripts;" +
            p + "\\bin;%PATH%\"\r\n";
    text += "set \"CONDA_PREFIX=" + p + "\"\r\n";
    text += "set \"QT_QPA_PLATFORM_PLUGIN_PATH=" + p +
            "\\Library\\lib\\qt6\\plugins\\platforms\"\r\n";
  }
  text += "call \"" + (root / "local_setup.bat").string() + "\" >nul 2>&1\r\n";
  if (!shimDir.empty())
    text += "set \"PATH=" + shimDir + ";%PATH%\"\r\n";
  text += escaped + "\r\n";
#else
  (void)shimDir;
  text += "#!/bin/sh\n";
  text += ". \"" + (root / "setup.sh").string() + "\"\n";
  text += "exec " + command + "\n";
#endif
  return text;
}

bool PhRosProcess::start(const std::string &command,
                         const std::string &rosRoot, int domainId,
                         std::string &error) {
  stop();
  _impl->stopping = false;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->exitCode.reset();
  }
  _impl->command = command;
  if (rosRoot.empty()) {
    error = "no ROS installation to run '" + command + "' in";
    return false;
  }

  std::error_code ec;
  fs::create_directories(scriptDir(), ec);
#if defined(_WIN32)
  const char *extension = ".bat";
#else
  const char *extension = ".sh";
#endif
  _impl->scriptPath =
      scriptDir() / ("process-" + std::to_string(++g_scriptCount) + extension);
  const fs::path shim = ros2Shim(rosRoot);
  {
    std::ofstream file(_impl->scriptPath, std::ios::binary);
    file << script(command, rosRoot, shim.string());
    if (!file) {
      error = "cannot write " + _impl->scriptPath.string();
      return false;
    }
  }

  // Line by line, as it happens: Python buffers a pipe otherwise, and a
  // node's log would arrive in lumps or not at all.
  std::vector<PhProcess::EnvVar> set = {{"PYTHONUNBUFFERED", "1"},
                                        {"RCUTILS_COLORIZED_OUTPUT", "0"}};
  if (domainId >= 0)
    set.emplace_back("ROS_DOMAIN_ID", std::to_string(domainId));
  // This process's Qt is not the one the ROS tools were built with.
  const std::vector<std::string> unset = {
      "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QML_IMPORT_PATH",
      "QML2_IMPORT_PATH"};

  _impl->process = std::make_unique<PhProcess>();
  _impl->process->setProcessGroup(true);
#if defined(_WIN32)
  const char *comspec = std::getenv("ComSpec");
  const bool started = _impl->process->start(
      comspec ? comspec : "cmd.exe", {"/d", "/c", _impl->scriptPath.string()},
      set, unset);
#else
  const bool started =
      _impl->process->start("sh", {_impl->scriptPath.string()}, set, unset);
#endif
  if (!started) {
    error = "cannot start '" + command + "'";
    fs::remove(_impl->scriptPath, ec);
    return false;
  }
  PH_LOG_INFO("ROS process '{}' started", command);

  Impl *impl = _impl.get();
  _impl->reader = std::thread([impl] {
    std::string line;
    while (impl->process->readLine(line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.pop_back();
      if (!line.empty())
        logLine(impl->command, line);
    }
    const int code = impl->process->wait();
    if (impl->stopping)
      return;
    {
      std::lock_guard<std::mutex> lock(impl->mutex);
      impl->exitCode = code;
    }
    PH_LOG_WARN("ROS process '{}' exited with code {}", impl->command, code);
  });
  return true;
}

void PhRosProcess::stop() {
  if (!_impl->reader.joinable())
    return;
  _impl->stopping = true;
  _impl->process->terminate();
  _impl->reader.join();
  PH_LOG_INFO("ROS process '{}' stopped", _impl->command);
  std::error_code ec;
  fs::remove(_impl->scriptPath, ec);
  _impl->process.reset();
}

const std::string &PhRosProcess::command() const { return _impl->command; }

std::optional<int> PhRosProcess::exitCode() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->exitCode;
}
