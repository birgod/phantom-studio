#include <PhEngine.hpp>
#include <os/PhBrokenPipe.hpp>
#include <os/PhSignalRouting.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhGoLibrary.hpp"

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

#ifndef _WIN32
#include <cerrno>

#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

double plusOne(double value) { return value + 1; }

// A generation of the test's library: the same build, under a name of its own.
struct Generation {
  std::shared_ptr<PhGoLibrary> library;
  double (*add)(double) = nullptr;
  double (*callHost)(double (*)(double), double) = nullptr;
  int (*nil)() = nullptr;
  void (*garbage)(int) = nullptr;
  void (*collectAgainstSpin)() = nullptr;
};

} // namespace

// ⚠️ Every test in a process of its own, as ctest runs them: a Go library is
// never unloaded, and its handlers stay.
class PhantomGoTest : public ::testing::Test {
protected:
  void SetUp() override {
    folder = fs::temp_directory_path() / "PhantomGoTest" /
             std::to_string(std::random_device{}());
    fs::create_directories(folder);
  }

  void TearDown() override {
    std::error_code ec; // Windows keeps the loaded ones
    fs::remove_all(folder, ec);
  }

  Generation load() {
    const fs::path source = PH_GO_TEST_LIBRARY;
    const fs::path path =
        folder / std::format("{}{}", count++, source.extension().string());
    fs::copy_file(source, path);
    Generation generation;
    std::string diagnostic;
    generation.library = PhGoLibrary::load(path.string(), diagnostic);
    EXPECT_NE(generation.library, nullptr) << diagnostic;
    if (!generation.library)
      return generation;
    const auto find = [&](auto &slot, const char *name) {
      slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(
          generation.library->findSymbol(name));
      EXPECT_NE(slot, nullptr) << name;
    };
    find(generation.add, "test_add");
    find(generation.callHost, "test_call_host");
    find(generation.nil, "test_nil");
    find(generation.garbage, "test_garbage");
    find(generation.collectAgainstSpin, "test_collect_against_spin");
    return generation;
  }

  std::vector<Generation> load(int howMany) {
    std::vector<Generation> generations;
    for (int i = 0; i < howMany; ++i)
      generations.push_back(load());
    return generations;
  }

  void provokeBoth(bool goFirst);

  fs::path folder;
  int count = 0;
};

TEST_F(PhantomGoTest, SaysWhyALibraryDoesNotLoad) {
  std::string diagnostic;
  EXPECT_EQ(PhGoLibrary::load((folder / "missing.so").string(), diagnostic),
            nullptr);
  EXPECT_NE(diagnostic.find("missing.so"), std::string::npos);
}

TEST_F(PhantomGoTest, EveryGenerationHasItsOwnState) {
  const std::vector<Generation> generations = load(20);
  for (size_t i = 0; i < generations.size(); ++i)
    for (size_t k = 0; k <= i; ++k)
      generations[i].add(1);
  for (size_t i = 0; i < generations.size(); ++i)
    EXPECT_DOUBLE_EQ(generations[i].add(0), double(i + 1));
}

TEST_F(PhantomGoTest, EngineThreadsUseEveryGenerationAtOnce) {
  const std::vector<Generation> generations = load(4);
  std::atomic<int> wrong = 0;
  std::vector<std::jthread> threads;
  for (size_t k = 0; k < 8; ++k)
    threads.emplace_back([&, k] {
      for (size_t i = 0; i < 200; ++i) {
        const Generation &each = generations[(i + k) % generations.size()];
        each.garbage(10);
        if (each.nil() != 1 || each.callHost(&plusOne, 2) != 3)
          ++wrong;
      }
    });
  threads.clear();
  EXPECT_EQ(wrong, 0);
}

// Each generation's collector stops its own goroutines, not only the newest's.
TEST_F(PhantomGoTest, EveryGenerationCollectsAgainstAGoroutineThatNeverYields) {
  for (const Generation &each : load(3)) {
    std::promise<void> collected;
    std::future<void> done = collected.get_future();
    std::thread([&] {
      each.collectAgainstSpin();
      collected.set_value();
    }).detach();
    if (done.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
      std::cerr << "a collection never ended" << std::endl;
      std::_Exit(1); // the thread it is on cannot be ended
    }
  }
}

#ifndef _WIN32
TEST_F(PhantomGoTest, AWriteToAClosedPipeStillFailsRatherThanEndingTheProcess) {
  phIgnoreBrokenPipes();
  load();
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
void PhantomGoTest::provokeBoth(bool goFirst) {
  std::vector<Generation> generations;
  if (goFirst)
    generations.push_back(load());

  fs::create_directories(folder / "assets");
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
    const std::shared_ptr<PhScriptDomain> domain = scripting->domain("csharp");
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
    const PhScriptModuleResult built = domain->loadModule(source);
    ASSERT_TRUE(built.success) << built.diagnostic;

    for (Generation &each : load(2))
      generations.push_back(std::move(each));

    std::vector<std::unique_ptr<PhScriptInstance>> provokers;
    for (int k = 0; k < 8; ++k) {
      provokers.push_back(domain->instantiate("Provoker", nullptr));
      ASSERT_NE(provokers.back(), nullptr);
    }

    std::atomic<int> wrong = 0;
    {
      std::vector<std::jthread> threads;
      for (size_t k = 0; k < provokers.size(); ++k)
        threads.emplace_back([&, k] {
          PhScriptInstance *provoker = provokers[k].get();
          for (size_t i = 0; i < 60; ++i) {
            const Generation &each = generations[(i + k) % generations.size()];
            phEnterRuntimeModule();
            each.garbage(10);
            const PhVariant times(int64_t(20));
            if (provoker->call("Provoke", {&times, 1}).toInteger() != 20)
              ++wrong;
            phEnterRuntimeModule();
            if (each.nil() != 1)
              ++wrong;
          }
        });
    }
    EXPECT_EQ(wrong, 0);
  }
  engine.finalize();
}

TEST_F(PhantomGoTest, SharesTheProcessWithDotNetStartedBeforeIt) {
  provokeBoth(false);
}

TEST_F(PhantomGoTest, SharesTheProcessWithDotNetStartedAfterIt) {
  provokeBoth(true);
}
