#include "os/PhEnvironment.hpp"

#include <cstdlib>
#include <cwchar>

#if defined(PH_PLATFORM_WINDOWS)
#include <windows.h>
#elif defined(PH_PLATFORM_MACOS)
#include <crt_externs.h>
#else
extern char **environ;
#endif

#if defined(PH_PLATFORM_WINDOWS)
namespace {

std::wstring wide(std::string_view text) {
  if (text.empty())
    return {};
  const int size = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), size);
  return out;
}

std::string narrow(std::wstring_view text) {
  if (text.empty())
    return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                       static_cast<int>(text.size()), nullptr,
                                       0, nullptr, nullptr);
  std::string out(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), size, nullptr, nullptr);
  return out;
}

} // namespace
#endif

std::optional<std::string> PhEnvironment::get(std::string_view name) {
#if defined(PH_PLATFORM_WINDOWS)
  // The wide copy: the narrow one is in the ANSI code page, not UTF-8.
  wchar_t *value = nullptr;
  size_t size = 0;
  if (_wdupenv_s(&value, &size, wide(name).c_str()) != 0 || !value)
    return std::nullopt;
  std::string out = narrow(value);
  std::free(value);
  if (out.empty())
    return std::nullopt;
  return out;
#else
  const char *value = std::getenv(std::string(name).c_str());
  if (!value || !*value)
    return std::nullopt;
  return std::string(value);
#endif
}

void PhEnvironment::set(std::string_view name, std::string_view value) {
  if (value.empty()) {
    unset(name);
    return;
  }
#if defined(PH_PLATFORM_WINDOWS)
  // The C runtime's copies, narrow and wide, and the system's.
  _wputenv_s(wide(name).c_str(), wide(value).c_str());
#else
  setenv(std::string(name).c_str(), std::string(value).c_str(), 1);
#endif
}

void PhEnvironment::unset(std::string_view name) {
#if defined(PH_PLATFORM_WINDOWS)
  _wputenv_s(wide(name).c_str(), L"");
#else
  unsetenv(std::string(name).c_str());
#endif
}

void PhEnvironment::addToolFolders() {
#if defined(PH_PLATFORM_WINDOWS)
  constexpr char kSeparator = ';';
  const std::string home = get("USERPROFILE").value_or("");
  std::vector<std::string> folders;
#else
  constexpr char kSeparator = ':';
  const std::string home = get("HOME").value_or("");
  std::vector<std::string> folders = {"/usr/local/bin", "/usr/local/go/bin",
                                      "/usr/local/share/dotnet"};
#if defined(PH_PLATFORM_MACOS)
  folders.insert(folders.begin(), "/opt/homebrew/bin");
#endif
#endif
  if (!home.empty())
    for (const char *folder : {"/.local/bin", "/.cargo/bin", "/go/bin",
                               "/.dotnet", "/.dotnet/tools"})
      folders.push_back(home + folder);

  std::string path = get("PATH").value_or("");
  for (const std::string &folder : folders) {
    const std::string known = kSeparator + path + kSeparator;
    if (known.find(kSeparator + folder + kSeparator) == std::string::npos)
      path += (path.empty() ? "" : std::string(1, kSeparator)) + folder;
  }
  set("PATH", path);
}

std::vector<std::pair<std::string, std::string>> PhEnvironment::all() {
  std::vector<std::pair<std::string, std::string>> out;
#if defined(PH_PLATFORM_WINDOWS)
  wchar_t *block = GetEnvironmentStringsW();
  for (const wchar_t *entry = block; entry && *entry;
       entry += std::wcslen(entry) + 1) {
    const std::wstring_view line(entry);
    // From 1: "=C:=C:\\work" is cmd's directory on a drive, named "=C:".
    const size_t equals = line.find(L'=', 1);
    if (equals != std::wstring_view::npos && equals + 1 < line.size())
      out.emplace_back(narrow(line.substr(0, equals)),
                       narrow(line.substr(equals + 1)));
  }
  if (block)
    FreeEnvironmentStringsW(block);
#else
#if defined(PH_PLATFORM_MACOS)
  // A shared library cannot link to environ there.
  char **entries = *_NSGetEnviron();
#else
  char **entries = environ;
#endif
  for (char **entry = entries; entry && *entry; ++entry) {
    const std::string_view line(*entry);
    const size_t equals = line.find('=');
    if (equals != std::string_view::npos && equals + 1 < line.size())
      out.emplace_back(line.substr(0, equals), line.substr(equals + 1));
  }
#endif
  return out;
}
