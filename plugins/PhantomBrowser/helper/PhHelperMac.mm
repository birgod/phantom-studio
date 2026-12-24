#include "PhHelperPlatform.hpp"
#include "PhHelperScripts.hpp"

#include "include/cef_application_mac.h"
#include "include/cef_sandbox_mac.h"
#include "include/wrapper/cef_library_loader.h"

#import <Cocoa/Cocoa.h>

#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>

#include <fcntl.h>

// Chromium asks the application object whether it is in the middle of an event.
@interface PhHelperApplication : NSApplication <CefAppProtocol> {
@private
  BOOL _handlingSendEvent;
}
@end

@implementation PhHelperApplication
- (BOOL)isHandlingSendEvent {
  return _handlingSendEvent;
}
- (void)setHandlingSendEvent:(BOOL)handlingSendEvent {
  _handlingSendEvent = handlingSendEvent;
}
- (void)sendEvent:(NSEvent *)event {
  CefScopedSendingEvent sending;
  [super sendEvent:event];
}
@end

// Built twice: as the program, and as the helper applications inside it that
// Chromium runs its own processes in (PhBrowserHelper.app/Contents/Frameworks).
int main(int argc, char **argv) {
  const CefMainArgs args(argc, argv);
#ifdef PH_BROWSER_SUBPROCESS
  // Shut in before anything of the framework is loaded.
  CefScopedSandboxContext sandbox;
  if (!sandbox.Initialize(argc, argv))
    return 1;
#endif
  CefScopedLibraryLoader library;
#ifdef PH_BROWSER_SUBPROCESS
  if (!library.LoadInHelper())
    return 1;
  return CefExecuteProcess(args, PhHelperScripts::processApp(), nullptr);
#else
  if (!library.LoadInMain())
    return 1;
  @autoreleasepool {
    [PhHelperApplication sharedApplication];
    // Not in the Dock, and never in front of what it works for.
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    auto line = CefCommandLine::CreateCommandLine();
    line->InitFromArgv(argc, argv);
    return phHelperMain(args, line, true);
  }
#endif
}

#ifndef PH_BROWSER_SUBPROCESS
bool phHelperLock(const std::filesystem::path &file) {
  const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0)
    return false;
  if (::flock(fd, LOCK_EX | LOCK_NB) == 0)
    return true; // open, and so taken, until the process ends
  ::close(fd);
  return false;
}

void phHelperUnlink(const std::string &memory) {
  ::shm_unlink(("/" + memory).c_str());
}

void phHelperSwitches(CefRefPtr<CefCommandLine>) {}
#endif
