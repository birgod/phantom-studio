#include <scripting/PhScriptPackageServer.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

// Keeps its list in memory and asks for a sync when it changes, as a
// language's settings section does.
class FakePackages : public PhScriptPackageBackend {
public:
  explicit FakePackages(PhScriptPackageServer &server) : _server(server) {}

  std::string language() const override { return "fake"; }
  std::vector<PhScriptPackage> packages() const override {
    std::lock_guard lock(_mutex);
    return _packages;
  }
  bool setPackages(const std::vector<PhScriptPackage> &packages) override {
    {
      std::lock_guard lock(_mutex);
      _packages = packages;
    }
    _server.sync(language());
    return true;
  }

  bool upToDate(const PhScriptPackageJob &) override { return installed; }

  PhScriptPackageStatus sync(const PhScriptPackageJob &job,
                             std::stop_token stop,
                             const Progress &progress) override {
    {
      std::lock_guard lock(_mutex);
      jobs.push_back(job);
    }
    progress(PhScriptPackageState::Installing, "Installing");
    running = true;
    while (hold && !stop.stop_requested())
      std::this_thread::sleep_for(1ms);
    running = false;
    PhScriptPackageStatus status;
    for (const auto &package : job.packages)
      status.locked.push_back({package.name, "1.0"});
    return status;
  }

  std::vector<std::string> versions(const std::string &,
                                    std::string &) override {
    return {"2.0", "1.0"};
  }

  std::vector<PhScriptPackageJob> takeJobs() {
    std::lock_guard lock(_mutex);
    return std::exchange(jobs, {});
  }

  std::atomic<bool> hold = false;
  std::atomic<bool> installed = false;
  std::atomic<bool> running = false;

private:
  PhScriptPackageServer &_server;
  mutable std::mutex _mutex;
  std::vector<PhScriptPackage> _packages;
  std::vector<PhScriptPackageJob> jobs;
};

void settle(const PhScriptPackageServer &server) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (server.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(1ms);
}

class PhScriptPackageServerTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(server.initialize());
    backend = std::make_shared<FakePackages>(server);
    server.addBackend(backend);
  }
  void TearDown() override { server.finalize(); }

  PhScriptPackageServer server;
  std::shared_ptr<FakePackages> backend;
};

} // namespace

// Adding by name lists it and installs it on the server's thread; adding it
// again changes its range rather than listing it twice.
TEST_F(PhScriptPackageServerTest, AddingListsAndInstalls) {
  ASSERT_TRUE(server.add("fake", "numpy", ">=2"));
  settle(server);
  ASSERT_EQ(server.packages("fake").size(), 1u);
  EXPECT_EQ(server.status("fake").state, PhScriptPackageState::Ready);
  ASSERT_EQ(server.status("fake").locked.size(), 1u);
  EXPECT_EQ(server.status("fake").locked[0].name, "numpy");

  ASSERT_TRUE(server.add("fake", "numpy", "2.1"));
  settle(server);
  const auto listed = server.packages("fake");
  ASSERT_EQ(listed.size(), 1u);
  EXPECT_EQ(listed[0].version, "2.1");
  const auto jobs = backend->takeJobs();
  ASSERT_FALSE(jobs.empty());
  EXPECT_EQ(jobs.back().packages, listed);
  EXPECT_FALSE(jobs.back().resolve);

  EXPECT_FALSE(server.add("other", "numpy", ""))
      << "a language with no backend takes no packages";
}

TEST_F(PhScriptPackageServerTest, RemovingTakesItOffTheList) {
  server.add("fake", "a", "");
  server.add("fake", "b", "");
  ASSERT_TRUE(server.remove("fake", "a"));
  EXPECT_FALSE(server.remove("fake", "a"));
  settle(server);
  const auto listed = server.packages("fake");
  ASSERT_EQ(listed.size(), 1u);
  EXPECT_EQ(listed[0].name, "b");
}

// Update works the versions out again, and asking twice while a job waits
// does not lose the ask.
TEST_F(PhScriptPackageServerTest, UpdateResolvesAgain) {
  backend->hold = true;
  server.add("fake", "a", "");
  while (!backend->running)
    std::this_thread::sleep_for(1ms);
  EXPECT_EQ(server.status("fake").state, PhScriptPackageState::Installing);
  ASSERT_TRUE(server.update("fake"));
  server.sync("fake");
  backend->hold = false;
  settle(server);
  const auto jobs = backend->takeJobs();
  ASSERT_EQ(jobs.size(), 2u) << "the waiting jobs became one";
  EXPECT_TRUE(jobs[1].resolve);
}

// A language plugin going away waits for its job to stop: its code is about
// to be unmapped.
TEST_F(PhScriptPackageServerTest, RemovingABackendStopsItsJob) {
  backend->hold = true;
  server.add("fake", "a", "");
  while (!backend->running)
    std::this_thread::sleep_for(1ms);
  server.removeBackend("fake");
  EXPECT_FALSE(backend->running);
  EXPECT_TRUE(server.languages().empty());
  EXPECT_FALSE(server.busy());
  EXPECT_EQ(backend.use_count(), 1) << "the server still holds the backend";
}

TEST_F(PhScriptPackageServerTest, VersionsComeFromTheBackend) {
  EXPECT_EQ(server.versions("fake", "a"),
            (std::vector<std::string>{"2.0", "1.0"}));
  EXPECT_TRUE(server.versions("other", "a").empty());
}

// A project opened in the editor installs nothing until someone says it may;
// what is already installed is used without asking.
TEST_F(PhScriptPackageServerTest, AJobWithWorkWaitsForApproval) {
  server.setApprovalRequired(true);
  server.add("fake", "a", "");
  settle(server);
  EXPECT_TRUE(backend->takeJobs().empty());
  EXPECT_EQ(server.status("fake").state,
            PhScriptPackageState::WaitingForApproval);
  EXPECT_FALSE(server.approved());
  EXPECT_FALSE(server.busy()) << "waiting for a person is not busy";

  server.approve();
  settle(server);
  EXPECT_EQ(backend->takeJobs().size(), 1u);
  EXPECT_EQ(server.status("fake").state, PhScriptPackageState::Ready);
  EXPECT_TRUE(server.approved());
}

TEST_F(PhScriptPackageServerTest, WhatIsInstalledNeedsNoApproval) {
  server.setApprovalRequired(true);
  backend->installed = true;
  server.add("fake", "a", "");
  settle(server);
  EXPECT_EQ(backend->takeJobs().size(), 1u);
  EXPECT_EQ(server.status("fake").state, PhScriptPackageState::Ready);
}
