#include "PhHelperPlatform.hpp"

#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sched.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

// Chromium shuts its processes in with user namespaces, which some systems keep
// from programs that are not theirs (Ubuntu since 24.04, by AppArmor). There
// the first one can be made, but nothing be done in it -- so it is tried, in a
// process of its own.
static bool hasSandbox() {
  const pid_t child = ::fork();
  if (child == 0)
    ::_exit(::unshare(CLONE_NEWUSER) == 0 && ::unshare(CLONE_NEWNET) == 0 ? 0
                                                                          : 1);
  int status = 1;
  return child > 0 && ::waitpid(child, &status, 0) == child &&
         WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Chromium makes a socket below the folder for temporary files, whose whole
// path has to be shorter than 108 characters, and does not start otherwise.
static void shortenTemporaryFolder() {
  constexpr size_t kLongest = 60;
  if (const char *folder = std::getenv("TMPDIR");
      folder && std::strlen(folder) > kLongest)
    ::setenv("TMPDIR", "/tmp", 1);
}

int main(int argc, char **argv) {
  shortenTemporaryFolder();
  const CefMainArgs args(argc, argv);
  auto line = CefCommandLine::CreateCommandLine();
  line->InitFromArgv(argc, argv);
  // Chromium's own processes have a --type, and are told.
  return phHelperMain(args, line, !line->HasSwitch("type") && hasSandbox());
}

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

void phHelperSwitches(CefRefPtr<CefCommandLine> line) {
  // No window is ever opened: it runs on a machine without a desktop too.
  line->AppendSwitchWithValue("ozone-platform", "headless");
}
