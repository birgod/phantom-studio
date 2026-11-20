#include "PhRosRuntime.hpp"

#include <core/PhLog.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhRosBackend.hpp"
#include "PhRosSettings.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kRetryInterval = std::chrono::seconds(3);

#if defined(_WIN32)
constexpr const char *kPathSeparator = ";";
constexpr const char *kBridgeName = "PhantomROSBridge.dll";
#else
constexpr const char *kPathSeparator = ":";
constexpr const char *kBridgeName = "libPhantomROSBridge.so";
#endif

std::mutex g_mutex;
std::unique_ptr<PhRosBackend> g_backend;
std::string g_status = "not started";
std::string g_root;
// Set by shutdown(): this module is about to be unmapped, and a scene still
// updating must not bring ROS back up under it.
bool g_closed = false;
Clock::time_point g_nextAttempt;
// The bridge's factory, once mapped. Never unmapped (see the header).
PhRosCreateBackendFn g_create = nullptr;
std::string g_bridgeDirectory;

std::string envOf(const char *name) {
  const char *value = std::getenv(name);
  return value ? value : "";
}

std::vector<std::string> splitPaths(const std::string &list) {
  std::vector<std::string> paths;
  size_t start = 0;
  while (start <= list.size()) {
    const size_t end = list.find(kPathSeparator, start);
    std::string part = list.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    if (!part.empty())
      paths.push_back(part);
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
  return paths;
}

// Whether `root` is a ROS 2 installation this platform can load rclcpp from.
bool isRosRoot(const fs::path &root) {
  std::error_code ec;
#if defined(_WIN32)
  return fs::exists(root / "bin" / "rclcpp.dll", ec);
#else
  return fs::exists(root / "lib" / "librclcpp.so", ec);
#endif
}

// The installation to use, in the order PhRosSettings documents. Empty, with
// what was looked at in `why`, when none of them is one.
std::string findRosRoot(std::string &why) {
  std::vector<std::pair<std::string, std::string>> candidates;
  if (const auto *settings = PhSettingsServer::section<PhRosSettings>();
      settings && !settings->rosRoot.empty())
    candidates.emplace_back(settings->rosRoot, "the ROS settings");
  if (auto env = envOf("PH_ROS_ROOT"); !env.empty())
    candidates.emplace_back(env, "PH_ROS_ROOT");
  for (const auto &prefix : splitPaths(envOf("AMENT_PREFIX_PATH")))
    candidates.emplace_back(prefix, "AMENT_PREFIX_PATH");
#ifdef PH_ROS_BUILD_ROOT
  candidates.emplace_back(PH_ROS_BUILD_ROOT, "the build");
#endif
  for (const auto &[root, source] : candidates)
    if (isRosRoot(root))
      return fs::path(root).lexically_normal().string();
  if (candidates.empty()) {
    why = "no ROS 2 installation configured -- set its folder in Settings > "
          "Hardware > ROS";
  } else {
    why = "no ROS 2 installation at";
    for (const auto &[root, source] : candidates)
      why += " " + root + " (" + source + ")";
  }
  return {};
}

// Prepends `values` to the environment list `name`, skipping those already in
// it. ROS looks things up by walking these lists from inside the process:
// rcpputils finds typesupport and middleware libraries on PATH, the ament
// index walks AMENT_PREFIX_PATH.
void prependEnv(const char *name, const std::vector<std::string> &values) {
  auto current = splitPaths(envOf(name));
  std::string joined;
  for (const auto &value : values)
    if (std::ranges::find(current, value) == current.end())
      joined += value + kPathSeparator;
  if (joined.empty())
    return;
  joined += envOf(name);
#if defined(_WIN32)
  // The CRT's environment, which is also the process's: rcutils reads the one,
  // LoadLibrary the other, and _putenv_s updates both.
  _putenv_s(name, joined.c_str());
#else
  setenv(name, joined.c_str(), 1);
#endif
}

// The Python an installation's console launchers run with: the first line of
// the ros2 CLI's script, "#!C:\pixi_ws\.pixi\envs\default\python.exe".
fs::path launcherPython(const fs::path &root) {
  std::ifstream script(root / "Scripts" / "ros2-script.py");
  std::string line;
  if (!std::getline(script, line) || !line.starts_with("#!"))
    return {};
  line = line.substr(2);
  while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
    line.pop_back();
  return line;
}

// The directories an installation's libraries live in: its own, its vendored
// packages' under opt, and on Windows the pixi / conda environment its
// third-party libraries come from.
std::vector<std::string> libraryDirs(const fs::path &root) {
  std::vector<fs::path> dirs;
  std::error_code ec;
#if defined(_WIN32)
  dirs.push_back(root / "bin");
  if (fs::is_directory(root / "opt", ec))
    for (const auto &entry : fs::directory_iterator(root / "opt", ec))
      dirs.push_back(entry.path() / "bin");
  if (auto pixi = PhRosRuntime::pixiEnvironment(root.string()); !pixi.empty())
    dirs.push_back(fs::path(pixi) / "Library" / "bin");
#else
  dirs.push_back(root / "lib");
  if (fs::is_directory(root / "opt", ec))
    for (const auto &entry : fs::directory_iterator(root / "opt", ec))
      dirs.push_back(entry.path() / "lib");
#endif
  std::vector<std::string> existing;
  for (const auto &dir : dirs)
    if (fs::is_directory(dir, ec))
      existing.push_back(dir.lexically_normal().string());
  return existing;
}

// Where this module is, so the bridge is found beside it.
fs::path moduleDir() {
#if defined(_WIN32)
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&moduleDir), &self);
  wchar_t path[MAX_PATH * 4];
  const DWORD length = GetModuleFileNameW(self, path, MAX_PATH * 4);
  return fs::path(std::wstring(path, length)).parent_path();
#else
  Dl_info info{};
  dladdr(reinterpret_cast<void *>(&moduleDir), &info);
  return fs::path(info.dli_fname ? info.dli_fname : "").parent_path();
#endif
}

#if defined(_WIN32)
std::string lastErrorText() {
  const DWORD code = GetLastError();
  char *text = nullptr;
  FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                     FORMAT_MESSAGE_IGNORE_INSERTS,
                 nullptr, code, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                 reinterpret_cast<char *>(&text), 0, nullptr);
  std::string message = text ? text : "";
  LocalFree(text);
  while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
    message.pop_back();
  return message + " (error " + std::to_string(code) + ")";
}
#endif

// What to do when ROS's libraries were not found: on Linux they find each
// other by an rpath, when the build gave them one, or on LD_LIBRARY_PATH as
// the process started with it -- the loader does not read it again. Empty
// when that was set, and elsewhere.
std::string libraryPathHint(const fs::path &root) {
#if defined(__linux__)
  // The environment the process started with, not the one changed since.
  std::ifstream started("/proc/self/environ", std::ios::binary);
  const fs::path lib = (root / "lib").lexically_normal();
  for (std::string entry; std::getline(started, entry, '\0');)
    if (entry.starts_with("LD_LIBRARY_PATH="))
      for (const auto &dir : splitPaths(entry.substr(16)))
        if (fs::path(dir).lexically_normal() == lib)
          return {};
  return " -- ROS's libraries find each other on LD_LIBRARY_PATH as the "
         "process started: start Phantom Studio from a shell that sourced " +
         (root / "setup.bash").string() +
         ", or build ROS with CMAKE_INSTALL_RPATH=$ORIGIN";
#else
  (void)root;
  return {};
#endif
}

// Makes `root`'s libraries reachable and maps the bridge. Its factory, or
// null with `why`.
PhRosCreateBackendFn loadBridge(const fs::path &root, std::string &why) {
  const auto dirs = libraryDirs(root);
#if defined(_WIN32)
  for (const auto &dir : dirs)
    AddDllDirectory(fs::path(dir).wstring().c_str());
#endif
  prependEnv("PATH", dirs);
#if !defined(_WIN32)
  // rcpputils::find_library_path reads it when it looks. The dynamic loader
  // does not: it read it when the process started.
  prependEnv("LD_LIBRARY_PATH", dirs);
#endif
  prependEnv("AMENT_PREFIX_PATH", {root.string()});

  const fs::path bridge =
      (g_bridgeDirectory.empty() ? moduleDir() : fs::path(g_bridgeDirectory)) /
      kBridgeName;
#if defined(_WIN32)
  HMODULE handle = LoadLibraryExW(bridge.wstring().c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
  if (!handle) {
    why = "cannot load " + bridge.string() + ": " + lastErrorText();
    return nullptr;
  }
  HMODULE pinned = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, bridge.wstring().c_str(),
                     &pinned);
  auto create = reinterpret_cast<PhRosCreateBackendFn>(
      GetProcAddress(handle, PH_ROS_BACKEND_FACTORY));
#else
  void *handle = dlopen(bridge.c_str(), RTLD_NOW | RTLD_NODELETE);
  if (!handle) {
    why = "cannot load " + bridge.string() + ": " + dlerror();
    return nullptr;
  }
  auto create = reinterpret_cast<PhRosCreateBackendFn>(
      dlsym(handle, PH_ROS_BACKEND_FACTORY));
#endif
  if (!create)
    why = bridge.string() + " exports no " PH_ROS_BACKEND_FACTORY;
  return create;
}

void logFromRos(PhRosLogLevel level, const std::string &line) {
  // A node's INFO is chatter at the engine's level ("Publishing: ..." once a
  // second); its warnings and errors are worth seeing.
  switch (level) {
  case PhRosLogLevel::Error:
    PH_LOG_ERROR("ROS: {}", line);
    break;
  case PhRosLogLevel::Warn:
    PH_LOG_WARN("ROS: {}", line);
    break;
  default:
    PH_LOG_DEBUG("ROS: {}", line);
    break;
  }
}

} // namespace

PhRosBackend *PhRosRuntime::acquire() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_backend)
    return g_backend.get();
  if (g_closed || Clock::now() < g_nextAttempt)
    return nullptr;
  g_nextAttempt = Clock::now() + kRetryInterval;

  std::string why;
  if (!g_create) {
    const std::string root = findRosRoot(why);
    if (root.empty()) {
      if (why != g_status)
        PH_LOG_WARN("ROS: {}", why);
      g_status = why;
      return nullptr;
    }
    g_create = loadBridge(root, why);
    if (!g_create) {
      why += libraryPathHint(root);
      if (why != g_status)
        PH_LOG_ERROR("ROS: {}", why);
      g_status = why;
      return nullptr;
    }
    g_root = root;
    if (const std::string problem = pythonLauncherProblem(root);
        !problem.empty())
      PH_LOG_WARN("ROS: {}", problem);
  }

  PhRosConfig config;
  if (const auto *settings = PhSettingsServer::section<PhRosSettings>()) {
    config.domainId = settings->domainId;
    if (!settings->nodeName.empty())
      config.nodeName = settings->nodeName;
  }
  config.log = logFromRos;
  std::unique_ptr<PhRosBackend> backend(g_create());
  if (!backend->start(config, why)) {
    why = "cannot start ROS: " + why;
    if (why.find("load") != std::string::npos)
      why += libraryPathHint(g_root);
    if (why != g_status)
      PH_LOG_ERROR("ROS: {}", why);
    g_status = why;
    return nullptr;
  }
  g_backend = std::move(backend);
  g_status = "running as /" + config.nodeName + " (ROS at " + g_root + ")";
  PH_LOG_INFO("ROS: {}", g_status);
  return g_backend.get();
}

std::string PhRosRuntime::status() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_status;
}

std::string PhRosRuntime::rosRoot() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_root;
}

int PhRosRuntime::domainId() {
  const auto *settings = PhSettingsServer::section<PhRosSettings>();
  return settings ? settings->domainId : -1;
}

void PhRosRuntime::shutdown() {
  std::unique_ptr<PhRosBackend> backend;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    backend = std::move(g_backend);
    g_status = "stopped";
    g_closed = true;
  }
  if (backend)
    backend->stop();
}

void PhRosRuntime::setBridgeDirectory(const std::string &directory) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_bridgeDirectory = directory;
}

std::string PhRosRuntime::pixiEnvironment(const std::string &rosRoot) {
#if defined(_WIN32)
  const fs::path root(rosRoot);
  std::error_code ec;
  std::vector<fs::path> candidates;
  if (const fs::path python = launcherPython(root); !python.empty())
    candidates.push_back(python.parent_path());
  candidates.push_back(root / ".pixi" / "envs" / "default");
  candidates.push_back(root.parent_path() / ".pixi" / "envs" / "default");
  for (const fs::path &env : candidates)
    if (fs::exists(env / "python.exe", ec))
      return env.lexically_normal().string();
  if (auto conda = envOf("CONDA_PREFIX"); !conda.empty())
    return conda;
#else
  (void)rosRoot;
#endif
  return {};
}

std::string PhRosRuntime::pythonLauncherProblem(const std::string &rosRoot) {
#if defined(_WIN32)
  const fs::path python = launcherPython(rosRoot);
  std::error_code ec;
  if (python.empty() || fs::exists(python, ec))
    return {};
  const std::string pixi = pixiEnvironment(rosRoot);
  std::string problem = "ROS's Python programs (Python nodes, launch files) "
                        "cannot start: they run " +
                        python.string() + ", which is not there";
  // The environment's root is three levels above its python.exe:
  // <root>\.pixi\envs\default\python.exe.
  const fs::path expected = python.parent_path().parent_path().parent_path();
  if (!pixi.empty())
    problem += ". Link it to the one in use: mkdir \"" +
               expected.parent_path().string() + "\" & mklink /J \"" +
               expected.string() + "\" \"" +
               fs::path(pixi).parent_path().parent_path().string() + "\"";
  return problem;
#else
  (void)rosRoot;
  return {};
#endif
}