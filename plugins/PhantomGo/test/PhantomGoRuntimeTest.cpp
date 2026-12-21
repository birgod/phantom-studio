#include <PhEngine.hpp>
#include <os/PhBrokenPipe.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptLibrary.hpp>
#include <scripting/PhScriptLibraryInstance.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhGoProject.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>

#include <sys/stat.h>
#include <unistd.h>
#endif

// The ways a Go library can disturb the process it is in, and be disturbed by
// the next one or by another runtime.

namespace fs = std::filesystem;

namespace {

const char *kProvoker = R"(package scripts

import (
	"runtime"
	"sync/atomic"
	"time"

	"phantom/engine"
)

type Provoker struct {
	engine.Component3d
}

type node struct{ value int }

var (
	total float64
	kept  []byte
	spun  atomic.Uint64
)

// State of the library's own.
func (p *Provoker) Add(value float64) float64 {
	total += value
	return total
}

// A nil pointer, recovered from.
func (p *Provoker) Nil() (recovered bool) {
	defer func() { recovered = recover() != nil }()
	var missing *node
	return missing.value > 0
}

func (p *Provoker) Garbage(count int) {
	for range count {
		kept = make([]byte, 64<<10)
	}
}

// Collects while a goroutine runs that never lets go of its thread, which only
// a signal can stop: returns at all only when that signal arrives.
func (p *Provoker) CollectAgainstSpin() {
	started := make(chan struct{})
	go func() {
		close(started)
		n := uint64(1)
		// No call and no check that would let the collector in, for longer
		// than the test waits.
		for i := uint64(0); i < 1<<36; i++ {
			n = n*31 + i
		}
		spun.Store(n)
	}()
	<-started
	time.Sleep(time.Millisecond)
	runtime.GC()
}
)";

// What the process's standard output and error are: a number closed and taken
// by another file counts as changed.
std::vector<uint64_t> standardStreams() {
  std::vector<uint64_t> streams;
#ifdef _WIN32
  for (DWORD which : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE})
    streams.push_back(GetFileType(GetStdHandle(which)));
#else
  for (int which : {STDOUT_FILENO, STDERR_FILENO}) {
    struct stat found = {};
    streams.push_back(fstat(which, &found) == 0 ? found.st_ino : 0);
  }
#endif
  return streams;
}

} // namespace

// ⚠️ Every test in a process of its own, as ctest runs them: a Go library is
// never unloaded, and its handlers stay. The engine starts only where a test
// starts it: .NET comes with it.
class PhantomGoRuntimeTest : public ::testing::Test {
protected:
  using Provoker = std::unique_ptr<PhScriptLibraryInstance>;

  void SetUp() override {
    folder = fs::temp_directory_path() / "PhantomGoRuntimeTest" /
             std::to_string(std::random_device{}());
    fs::create_directories(folder / "assets");
    std::ofstream(folder / "assets" / "provoker.go") << kProvoker;
    PhGoProject project(PH_GO, folder.string(), PH_GO_RUNTIME_DIR);
    const PhGoProject::BuildResult built = project.build();
    ASSERT_TRUE(built.success) << built.diagnostic;
    library = built.libraryPath;
  }

  void TearDown() override {
    std::error_code ec; // Windows keeps the loaded ones
    fs::remove_all(folder, ec);
  }

  // One more generation: the same build, under a name of its own.
  std::shared_ptr<PhScriptLibrary> generation() {
    const fs::path path =
        folder / std::format("{}{}", count++, library.extension().string());
    fs::copy_file(library, path);
    std::string diagnostic;
    auto loaded = PhScriptLibrary::load(
        path.string(), PhScriptLibrary::Kind::Runtime, diagnostic);
    EXPECT_NE(loaded, nullptr) << diagnostic;
    return loaded;
  }

  Provoker provoker(const std::shared_ptr<PhScriptLibrary> &from) {
    const uint64_t handle = from->api().create("Provoker", nullptr);
    EXPECT_NE(handle, 0u);
    return std::make_unique<PhScriptLibraryInstance>(from, handle,
                                                     PhScriptClass{}, nullptr);
  }

  std::vector<Provoker> provokers(int howMany) {
    std::vector<Provoker> each;
    for (int i = 0; i < howMany; ++i)
      each.push_back(provoker(generation()));
    return each;
  }

  static PhVariant call(PhScriptLibraryInstance &on, std::string_view name,
                        const PhVariant &argument) {
    return on.call(name, {&argument, 1});
  }

  void provokeBoth(bool goFirst);

  fs::path folder;
  fs::path library;
  int count = 0;
};

TEST_F(PhantomGoRuntimeTest, SaysWhyALibraryDoesNotLoad) {
  std::string diagnostic;
  EXPECT_EQ(PhScriptLibrary::load((folder / "missing.so").string(),
                                  PhScriptLibrary::Kind::Runtime, diagnostic),
            nullptr);
  EXPECT_NE(diagnostic.find("missing.so"), std::string::npos);
}

TEST_F(PhantomGoRuntimeTest, EveryGenerationHasItsOwnState) {
  const std::vector<Provoker> each = provokers(20);
  for (size_t i = 0; i < each.size(); ++i)
    for (size_t k = 0; k <= i; ++k)
      call(*each[i], "add", 1.0);
  for (size_t i = 0; i < each.size(); ++i)
    EXPECT_DOUBLE_EQ(call(*each[i], "add", 0.0).toDouble(), double(i + 1));
}

TEST_F(PhantomGoRuntimeTest, EngineThreadsUseEveryGenerationAtOnce) {
  const std::vector<Provoker> generations = provokers(4);
  std::atomic<int> wrong = 0;
  std::vector<std::jthread> threads;
  for (size_t k = 0; k < 8; ++k)
    threads.emplace_back([&, k] {
      for (size_t i = 0; i < 200; ++i) {
        PhScriptLibraryInstance &each =
            *generations[(i + k) % generations.size()];
        call(each, "garbage", int64_t(10));
        if (!each.call("nil", {}).toBool())
          ++wrong;
      }
    });
  threads.clear();
  EXPECT_EQ(wrong, 0);
}

// A Go file nobody holds any more closes what it is on, and the scripts' output
// goes elsewhere: the streams they started with are the editor's.
TEST_F(PhantomGoRuntimeTest, CollectingLeavesTheProcessItsStreams) {
  const std::vector<uint64_t> before = standardStreams();
  const std::vector<Provoker> generations = provokers(2);
  for (int i = 0; i < 20; ++i) {
    for (const Provoker &each : generations)
      call(*each, "garbage", int64_t(500));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(standardStreams(), before);
}

// Each generation's collector stops its own goroutines, not only the newest's.
TEST_F(PhantomGoRuntimeTest,
       EveryGenerationCollectsAgainstAGoroutineThatNeverYields) {
  for (const Provoker &each : provokers(3)) {
    std::promise<void> collected;
    std::future<void> done = collected.get_future();
    // The thread owns the promise: destroyed here, it could still be inside
    // set_value.
    std::thread([&each, collected = std::move(collected)]() mutable {
      each->call("collectAgainstSpin", {});
      collected.set_value();
    }).detach();
    if (done.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
      std::cerr << "a collection never ended" << std::endl;
      std::_Exit(1); // the thread it is on cannot be ended
    }
  }
}

#ifndef _WIN32
TEST_F(PhantomGoRuntimeTest,
       AWriteToAClosedPipeStillFailsRatherThanEndingTheProcess) {
  phIgnoreBrokenPipes();
  generation();
  int ends[2];
  ASSERT_EQ(pipe(ends), 0);
  close(ends[0]);
  EXPECT_EQ(write(ends[1], "x", 1), -1);
  EXPECT_EQ(errno, EPIPE);
  close(ends[1]);
}
#endif

// Both runtimes make an exception of a null pointer and stop their threads to
// collect; here on the same threads at the same time.
void PhantomGoRuntimeTest::provokeBoth(bool goFirst) {
  std::vector<Provoker> generations;
  if (goFirst)
    generations.push_back(provoker(generation()));

  std::ofstream(folder / "phantom.toml")
      << "[paths]\nassets = 'assets'\n\n[phantom]\nname = 'PhantomGoTest'\n";
  PhEngine &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize()); // starts .NET, with the plugins
  ASSERT_NE(engine.openProject(folder.string()), nullptr);

  auto *scripting = engine.findSubsystem<PhScriptingServer>();
  if (!scripting || !scripting->hasLanguage("csharp")) {
    engine.finalize();
    GTEST_SKIP() << "C# scripting is not available in this build";
  }

  {
    const std::shared_ptr<PhScriptDomain> managed = scripting->domain("csharp");
    PhScriptModuleSource source;
    source.id = "Provoker";
    source.path = (folder / "assets" / "Provoker.cs").string();
    source.code = R"(using System;
using PhantomEngine;
using PhantomEngine.Scene3d;

public class Provoker : PhComponent3d
{
    class Missing { public int Value; }
    static Missing missing = null;
    static object kept;

    public long Provoke(long times)
    {
        long caught = 0;
        for (long i = 0; i < times; i++)
        {
            try { caught += missing.Value; }
            catch (NullReferenceException) { caught++; }
            kept = new byte[100000];
        }
        GC.Collect();
        return caught;
    }
}
)";
    std::ofstream(source.path) << source.code;
    const PhScriptModuleResult built = managed->loadModule(source);
    ASSERT_TRUE(built.success) << built.diagnostic;

    for (Provoker &each : provokers(2))
      generations.push_back(std::move(each));

    std::vector<std::unique_ptr<PhScriptInstance>> others;
    for (int k = 0; k < 8; ++k) {
      others.push_back(managed->instantiate("Provoker", nullptr));
      ASSERT_NE(others.back(), nullptr);
    }

    std::atomic<int> wrong = 0;
    {
      std::vector<std::jthread> threads;
      for (size_t k = 0; k < others.size(); ++k)
        threads.emplace_back([&, k] {
          for (size_t i = 0; i < 60; ++i) {
            PhScriptLibraryInstance &each =
                *generations[(i + k) % generations.size()];
            call(each, "garbage", int64_t(10));
            const PhVariant times(int64_t(20));
            if (others[k]->call("Provoke", {&times, 1}).toInteger() != 20)
              ++wrong;
            if (!each.call("nil", {}).toBool())
              ++wrong;
          }
        });
    }
    EXPECT_EQ(wrong, 0);
  }
  engine.finalize();
}

TEST_F(PhantomGoRuntimeTest, SharesTheProcessWithDotNetStartedBeforeIt) {
  provokeBoth(false);
}

TEST_F(PhantomGoRuntimeTest, SharesTheProcessWithDotNetStartedAfterIt) {
  provokeBoth(true);
}
