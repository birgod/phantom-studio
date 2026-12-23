#pragma once

#include <filesystem>
#include <string>

#include "include/cef_app.h"
#include "include/cef_command_line.h"

// What each system has its own way of. main() is in the file of the system
// (PhHelperLinux.cpp, PhHelperWindows.cpp, PhHelperMac.mm) and calls this,
// saying whether Chromium can shut its pages in here: where it cannot, it does
// not start at all unless told to do without.
int phHelperMain(const CefMainArgs &args, CefRefPtr<CefCommandLine> line,
                 bool sandbox, void *windowsSandbox = nullptr);

// Takes a file for this process until it ends, however it does. False when
// another one has it.
bool phHelperLock(const std::filesystem::path &file);

// Takes the name off a block of shared memory whose maker did not live to do
// it: it would stay until the machine is started again. Windows does it itself.
void phHelperUnlink(const std::string &memory);

void phHelperSwitches(CefRefPtr<CefCommandLine> line);
