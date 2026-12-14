#include "PhPythonRuntime.hpp"

#include <os/PhFilePath.hpp>

#include <format>
#include <fstream>

#include <Python.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr const char *kVersion = PH_PYTHON_VERSION; // "3.15"

std::string trimmed(const std::string &text) {
  const auto first = text.find_first_not_of(" \t\r");
  const auto last = text.find_last_not_of(" \t\r");
  return first == std::string::npos ? std::string()
                                    : text.substr(first, last - first + 1);
}

// pyvenv.cfg's `key = value` lines.
std::string venvValue(const fs::path &venv, const std::string &key) {
  std::ifstream in(venv / "pyvenv.cfg");
  std::string line;
  while (std::getline(in, line)) {
    const auto equals = line.find('=');
    if (equals != std::string::npos && trimmed(line.substr(0, equals)) == key)
      return trimmed(line.substr(equals + 1));
  }
  return {};
}

// "3.15.2" is of "3.15"; "3.1" and "3.150" are not.
bool ofVersion(const std::string &version) {
  const std::string prefix = kVersion;
  return version == prefix || version.starts_with(prefix + ".");
}

// Where pip installs into, under an installation's or environment's prefix.
fs::path sitePackagesOf(const fs::path &prefix) {
#ifdef _WIN32
  return prefix / "Lib" / "site-packages";
#else
  return prefix / "lib" / (std::string("python") + kVersion) / "site-packages";
#endif
}

#ifdef _WIN32
// The folder of the Python DLL in this process: preloaded before the module,
// so there is one by now.
fs::path loadedHome() {
  HMODULE module = GetModuleHandleW(PH_PYTHON_DLL);
  if (!module)
    return {};
  std::wstring path(32768, L'\0');
  const DWORD length =
      GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
  path.resize(length);
  return fs::path(path).parent_path();
}
#else
// The prefix the library in this process sits in (<home>/lib/libpython...),
// when it is the plugin's own: its standard library is beside it. The
// system's is left to find its own, which it knows better than a guess from
// where a distribution put the library.
fs::path loadedHome() {
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void *>(&Py_InitializeFromConfig), &info) ||
      !info.dli_fname)
    return {};
  const fs::path home = fs::path(info.dli_fname).parent_path().parent_path();
  std::error_code error;
  if (!fs::exists(home / "lib" / (std::string("python") + kVersion) / "os.py",
                  error))
    return {};
  return home;
}
#endif

} // namespace

bool PhPythonRuntime::find(const std::string &installation,
                           PhPythonRuntime &runtime, std::string &why) {
  runtime = {};
  runtime.home = loadedHome();
#ifdef _WIN32
  const fs::path executable = runtime.home / "python.exe";
#else
  const fs::path executable =
      runtime.home / "bin" / (std::string("python") + kVersion);
#endif
  if (runtime.home.empty()) {
    runtime.description = std::format("the system's Python {}", kVersion);
  } else {
    if (fs::exists(executable))
      runtime.executable = executable;
    runtime.description = std::format("Python {} at {}", kVersion,
                                      PhFilePath::toUtf8(runtime.home));
  }

  if (installation.empty())
    return true;
  const fs::path chosen = PhFilePath::fromUtf8(installation);
  fs::path packages;
  if (fs::exists(chosen / "pyvenv.cfg")) {
    std::string version = venvValue(chosen, "version");
    if (version.empty())
      version = venvValue(chosen, "version_info");
    if (!version.empty() && !ofVersion(version)) {
      why = std::format("the virtual environment {} is of Python {}, not {}",
                        installation, version, kVersion);
      return false;
    }
    packages = sitePackagesOf(chosen);
  } else if (fs::is_directory(chosen)) {
#ifdef _WIN32
    // An installation says its version by its DLL's name.
    if (!fs::exists(chosen / PH_PYTHON_DLL)) {
      why = std::format("{} is not a Python {} installation (it has no {})",
                        installation, kVersion,
                        PhFilePath::toUtf8(fs::path(PH_PYTHON_DLL)));
      return false;
    }
#endif
    packages = sitePackagesOf(chosen);
  } else {
    why = std::format("the Python installation set ({}) is not a folder",
                      installation);
    return false;
  }
  if (!fs::is_directory(packages)) {
    why = std::format("{} has no {}", installation,
                      PhFilePath::toUtf8(packages.lexically_relative(chosen)));
    return false;
  }
  runtime.sitePackages.push_back(PhFilePath::toUtf8(packages));
  runtime.description += std::format(", with the packages of {}", installation);
  return true;
}
