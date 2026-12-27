#include <core/PhProvided.hpp>
#include <core/PhProviderServer.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// The providers there are, whose they are, and what happens to what they made
// when they go.
namespace {

std::vector<std::string> g_events;

class PhTestThing {
public:
  explicit PhTestThing(std::string name) : _name(std::move(name)) {}
  ~PhTestThing() { g_events.push_back("destroy " + _name); }

private:
  std::string _name;
};

class PhTestProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "test";
  explicit PhTestProvider(std::string name, std::vector<std::string> ways = {})
      : _name(std::move(name)), _ways(std::move(ways)) {}
  ~PhTestProvider() override { g_events.push_back("gone " + _name); }
  std::string name() const override { return _name; }
  std::vector<std::string> offeredNames() const override { return _ways; }

private:
  std::string _name;
  std::vector<std::string> _ways;
};

class PhOtherProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "other";
  std::string name() const override { return "a"; }
};

class PhCountedProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "counted";
  explicit PhCountedProvider(std::atomic<int> &alive) : _alive(alive) {
    ++_alive;
  }
  ~PhCountedProvider() override { --_alive; }
  std::string name() const override { return "counted"; }

private:
  std::atomic<int> &_alive;
};

} // namespace

TEST(PhProviderServer, KeepsEachKindInTheOrderItCame) {
  PhProviderServer providers;
  providers.add(std::make_shared<PhTestProvider>("a"));
  providers.add(std::make_shared<PhTestProvider>("b"));
  // The same name under another kind is another thing.
  providers.add(std::make_shared<PhOtherProvider>());

  EXPECT_EQ(providers.getNames("test"), (std::vector<std::string>{"a", "b"}));
  EXPECT_EQ(providers.getNames("other"), std::vector<std::string>{"a"});
  EXPECT_EQ(providers.all<PhTestProvider>().size(), 2u);
  EXPECT_EQ(providers.find<PhTestProvider>("nope"), nullptr);
  EXPECT_EQ(providers.getDefaultName("test"), "a");
  EXPECT_EQ(providers.kinds(), (std::vector<std::string>{"other", "test"}));
  providers.finalize();
}

// What a plugin added from its initialize() is its own, and only its own goes
// with it -- the last added first.
TEST(PhProviderServer, APluginsProvidersGoWithIt) {
  PhProviderServer providers;
  providers.add(std::make_shared<PhTestProvider>("engine"));
  {
    PhProvided::Scope scope("Plugin");
    providers.add(std::make_shared<PhTestProvider>("first"));
    providers.add(std::make_shared<PhTestProvider>("second"));
  }
  EXPECT_EQ(providers.getOwner("test", "engine"), "");
  EXPECT_EQ(providers.getOwner("test", "first"), "Plugin");

  g_events.clear();
  providers.removeAllOf("Plugin");
  EXPECT_EQ(g_events, (std::vector<std::string>{"gone second", "gone first"}));
  EXPECT_EQ(providers.getNames("test"), std::vector<std::string>{"engine"});
  providers.finalize();
}

// What a provider made goes before the provider does, and whoever listens is
// told first; a stand-in that kept it answers that it is gone.
TEST(PhProviderServer, WhatAProviderMadeGoesBeforeIt) {
  PhProviderServer providers;
  providers.add(std::make_shared<PhTestProvider>("maker"));
  auto held = providers.hold("test", "maker", "Making",
                             std::make_unique<PhTestThing>("thing"));
  std::vector<std::string> told;
  const auto listening =
      providers.removed().connect([&](const PhProviderRemovedEvent &event) {
        told.push_back(event.name);
        g_events.push_back("told " + event.name);
      });

  g_events.clear();
  providers.remove("test", "maker");
  EXPECT_EQ(g_events, (std::vector<std::string>{"told maker", "destroy thing",
                                                "gone maker"}));
  EXPECT_EQ(held->made, nullptr);
  EXPECT_EQ(held->gone(), "'Making' is gone: its plugin was unloaded.");

  providers.removed().disconnect(listening);
  providers.add(std::make_shared<PhTestProvider>("maker"));
  providers.remove("test", "maker");
  EXPECT_EQ(told.size(), 1u);
  providers.finalize();
}

// A lease taken as the provider goes either finds none or is waited for: once
// remove() returns nothing holds the provider, since its code may be unmapped.
TEST(PhProviderServer, NothingHoldsAProviderOnceItIsRemoved) {
  PhProviderServer providers;
  std::atomic<int> alive{0};
  std::atomic<bool> done{false};
  std::vector<std::thread> askers;
  for (int i = 0; i < 3; ++i)
    askers.emplace_back([&] {
      while (!done)
        if (const auto lease = providers.lease<PhCountedProvider>("counted"))
          EXPECT_EQ(lease->name(), "counted");
    });
  int held = 0;
  for (int i = 0; i < 20000; ++i) {
    providers.add(std::make_shared<PhCountedProvider>(alive));
    std::this_thread::yield();
    providers.remove("counted", "counted");
    held += alive.load();
  }
  done = true;
  for (auto &asker : askers)
    asker.join();
  EXPECT_EQ(held, 0);
  providers.finalize();
}

// A long call is told to end by the provider going, and is waited for.
TEST(PhProviderServer, RemovingAProviderEndsTheCallUnderWay) {
  PhProviderServer providers;
  std::atomic<int> alive{0};
  providers.add(std::make_shared<PhCountedProvider>(alive));
  std::atomic<bool> calling{false};
  std::atomic<bool> ended{false};
  std::thread caller([&] {
    const auto lease = providers.lease<PhCountedProvider>("counted");
    const PhProviderCallStop halt(lease.going(), {});
    calling = true;
    while (!halt.stopRequested())
      std::this_thread::yield();
    ended = true;
  });
  while (!calling)
    std::this_thread::yield();
  providers.remove("counted", "counted");
  EXPECT_TRUE(ended);
  EXPECT_EQ(alive, 0);
  caller.join();

  std::stop_source asked;
  const PhProviderCallStop halt({}, asked.get_token());
  EXPECT_FALSE(halt.stopRequested());
  asked.request_stop();
  EXPECT_TRUE(halt.stopRequested());
  providers.finalize();
}

// One of the same name replaces the one there, in its place, and what the old
// one made goes first.
TEST(PhProviderServer, OneOfTheSameNameReplacesIt) {
  PhProviderServer providers;
  providers.add(std::make_shared<PhTestProvider>("a"));
  providers.add(std::make_shared<PhTestProvider>("b"));
  auto held =
      providers.hold("test", "a", {}, std::make_unique<PhTestThing>("old"));
  g_events.clear();
  providers.add(std::make_shared<PhTestProvider>("a"));
  EXPECT_EQ(held->made, nullptr);
  EXPECT_EQ(providers.getNames("test"), (std::vector<std::string>{"a", "b"}));
  providers.finalize();
}

// An export asks the ledger whose a name is, the ways a provider offers
// included, and what an empty name means.
TEST(PhProviderServer, TheExportKnowsWhoseANameIs) {
  PhProviderServer providers;
  {
    PhProvided::Scope scope("Faces");
    providers.add(std::make_shared<PhTestProvider>(
        "finder", std::vector<std::string>{"Finder Fast"}));
  }
  EXPECT_EQ(PhProvided::ownerOf("test", "finder"), "Faces");
  EXPECT_EQ(PhProvided::ownerOf("test", "Finder Fast"), "Faces");
  EXPECT_EQ(PhProvided::defaultOf("test"), "finder");
  providers.setDefault("test", "nowhere");
  // A default that is not there is not what an empty name picks.
  EXPECT_EQ(PhProvided::defaultOf("test"), "finder");
  providers.finalize();
}
