#include "PhTestDirectories.hpp"

#include "os/PhEnvironment.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <random>
#include <string>

#include <gtest/gtest.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <timeapi.h>
#endif

// Compiled into every test executable.
//
// The engine keeps settings, logs and caches under the user's own directory,
// and a test that starts an engine reads and writes them like any other run.
// That is the developer's real configuration: a test saving a user-scoped
// setting changes how their editor behaves, and what they have set changes
// which tests pass. The same goes for the trash: a test deleting an asset
// would leave it in theirs. So each test gets a directory of its own, which
// also keeps one test's writes out of the next and out of the ones running
// beside it.
//
// The process gets a temporary directory of its own too. Tests run as parallel
// processes and write to temporary files of whatever name: two that chose the
// same one, or began at the same moment, took each other's away.
namespace {

// A new directory in `folder`, or none if it cannot be. Its name is short: it
// is in every path under it, and a socket's has some hundred characters.
std::filesystem::path makeTemporary(const std::filesystem::path &folder) {
  std::random_device random;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const auto made = folder / std::format("ph{:06x}", random() & 0xffffff);
    std::error_code error;
    // Only where there was none, so no two processes are given one.
    if (std::filesystem::create_directory(made, error))
      return made;
  }
  return {};
}

class TestDirectories : public testing::EmptyTestEventListener {
public:
  TestDirectories() { enter(); }

  // Not before main: a program asked only which tests it has ends without
  // OnTestProgramEnd.
  void OnTestProgramStart(const testing::UnitTest &) override {
    _temporary = makeTemporary(std::filesystem::temp_directory_path());
    if (_temporary.empty())
      return;
    // Windows reads the last two, and what a test starts may read any.
    for (const char *name : {"TMPDIR", "TMP", "TEMP"})
      PhEnvironment::set(name, PhFilePath::toUtf8(_temporary));
    enter();
  }
  void OnTestStart(const testing::TestInfo &) override { enter(); }
  void OnTestEnd(const testing::TestInfo &) override { leave(); }
  void OnTestProgramEnd(const testing::UnitTest &) override {
    leave();
    std::error_code ignored;
    if (!_temporary.empty())
      std::filesystem::remove_all(_temporary, ignored);
  }

private:
  void enter() {
    leave();
    // Tests run as parallel processes, so the name cannot come from anything
    // two of them share.
    std::random_device random;
    _root = std::filesystem::temp_directory_path() / "PhantomTest" /
            (std::to_string(random()) + std::to_string(random()));
    PhFilePath::setUserRoot(_root / "user");
    PhFilePath::setCacheRoot(_root / "cache");
    PhFilePath::setTrashRoot(_root / "trash");
  }

  void leave() {
    std::error_code ignored;
    if (!_root.empty())
      std::filesystem::remove_all(_root, ignored);
    _root.clear();
  }

  std::filesystem::path _root;
  std::filesystem::path _temporary; // the process's
};

// Before main, so whatever a suite sets up ahead of its first test is covered.
[[maybe_unused]] const bool installed = [] {
  testing::UnitTest::GetInstance()->listeners().Append(new TestDirectories);
  return true;
}();

// Tests run with the graphics API's validation, which an ordinary run only has
// when asked for (PhGpuServer.cpp): what it reports is a bug whether or not a
// test's own checks notice. Left alone when already set either way.
[[maybe_unused]] const bool gpuValidation = [] {
  if (PhEnvironment::get("PH_GPU_VALIDATION"))
    return false;
  PhEnvironment::set("PH_GPU_VALIDATION", "1");
  return true;
}();

#if defined(_WIN32)
// The clock an engine runs by (PhEngine::initialize), for the many tests that
// start none: left alone, Windows ends a sleep on a tick of about 15.6ms, and
// a scene stepping at 60 a second is up to a frame late.
[[maybe_unused]] const bool fineTimer = [] {
  PhThread::exemptProcessFromBackgroundThrottling();
  return timeBeginPeriod(1) == TIMERR_NOERROR;
}();
#endif

} // namespace

std::filesystem::path phTestFile(std::string_view name) {
  const std::filesystem::path folder = PhFilePath::userRoot();
  std::filesystem::create_directories(folder);
  return folder / name;
}
