#include "PhHelperPlatform.hpp"

#include <windows.h>
#include "include/cef_sandbox_win.h"
#include "include/cef_version_info.h"

// This is a library here: the program is CEF's bootstrap.exe under our name,
// which sets up the sandbox and then calls the library called like itself.
CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance, LPWSTR, int,
                                    void *sandbox, cef_version_info_t *) {
  const CefMainArgs args(instance);
  auto line = CefCommandLine::CreateCommandLine();
  line->InitFromString(::GetCommandLineW());
  return phHelperMain(args, line, sandbox != nullptr, sandbox);
}

bool phHelperLock(const std::filesystem::path &file) {
  // Open, and so taken, until the process ends.
  return ::CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr) != INVALID_HANDLE_VALUE;
}

void phHelperUnlink(const std::string &) {}

void phHelperSwitches(CefRefPtr<CefCommandLine>) {}
