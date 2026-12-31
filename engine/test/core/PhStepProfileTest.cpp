#include <core/PhNode.hpp>
#include <core/PhObject.hpp>
#include <core/PhStepProfile.hpp>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

void work(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

float sum(const PhStepRecord &step) {
  return std::accumulate(step.partMs.begin(), step.partMs.end(), 0.0f);
}

} // namespace

TEST(PhStepProfileTest, NothingIsMeasuredWhileNobodyWatches) {
  PhStepProfile profile;
  EXPECT_FALSE(PhStepProfile::isWatched());
  {
    PhStepProfile::Step step(profile, 16.0);
    PhStepProfile::Part part(PhStepPart::Update);
  }
  EXPECT_TRUE(profile.steps().empty());
  std::optional<PhStepProfile::Watch> watch(std::in_place);
  {
    PhStepProfile::Step step(profile, 16.0);
  }
  EXPECT_EQ(profile.steps().size(), 1u);
  watch.reset();
  {
    PhStepProfile::Step step(profile, 16.0);
  }
  EXPECT_EQ(profile.steps().size(), 1u);
}

TEST(PhStepProfileTest, EveryMomentOfAStepIsOneOfItsParts) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  {
    PhStepProfile::Step step(profile, 10.0);
    work(2); // edits, at first
    {
      PhStepProfile::Part update(PhStepPart::Update);
      work(4);
      {
        PhStepProfile::Part physics(PhStepPart::Physics);
        work(3);
      }
      work(4);
    }
    {
      PhStepProfile::Part scenes(PhStepPart::Scenes);
      work(20);
    }
    PhStepProfile::enter(PhStepPart::Drawing);
    work(5);
  }
  ASSERT_EQ(profile.steps().size(), 1u);
  const PhStepRecord step = profile.steps().front();
  EXPECT_GE(step.ms(PhStepPart::Edits), 2.0f);
  EXPECT_GE(step.ms(PhStepPart::Update), 8.0f);
  EXPECT_GE(step.ms(PhStepPart::Physics), 3.0f);
  EXPECT_LT(step.ms(PhStepPart::Physics), 8.0f) << "charged with the update";
  EXPECT_GE(step.ms(PhStepPart::Drawing), 5.0f);
  EXPECT_GE(step.ms(PhStepPart::Scenes), 20.0f);
  // What is waited for on purpose is no part of what it took.
  EXPECT_NEAR(step.stepMs, sum(step) - step.ms(PhStepPart::Scenes), 0.01f);
  EXPECT_TRUE(step.isSlow());
}

TEST(PhStepProfileTest, AnObjectIsChargedWithItsOwnWorkAlone) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  PhNode graph, node;
  graph.setName("Graph");
  node.setName("Blur");
  const auto step = [&] {
    PhStepProfile::Step step(profile, 5.0);
    PhStepProfile::Work outer(graph, PhStepWork::Update);
    work(1);
    for (int i = 0; i < 2; ++i) {
      PhStepProfile::Work inner(node, PhStepWork::Drawing);
      work(3);
    }
  };
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
  while (std::chrono::steady_clock::now() < until)
    step();
  const auto costs = profile.costs();
  ASSERT_EQ(costs.size(), 2u);
  EXPECT_EQ(costs[0].name, "Blur");
  EXPECT_EQ(costs[0].id, node.id());
  EXPECT_EQ(costs[0].typeName, "Node");
  EXPECT_GE(costs[0].ms(PhStepWork::Drawing), 6.0f) << "both times of a step";
  EXPECT_EQ(costs[0].ms(PhStepWork::Update), 0.0f);
  EXPECT_GE(costs[0].longestMs, costs[0].totalMs());
  EXPECT_EQ(costs[1].name, "Graph");
  EXPECT_GE(costs[1].totalMs(), 1.0f);
  EXPECT_LT(costs[1].totalMs(), 5.0f) << "charged with its node's";

  // Every one took longer than its 5 ms: what was heaviest is kept.
  const auto slow = profile.slowSteps();
  ASSERT_GE(slow.size(), 2u);
  EXPECT_GT(slow[0].step.number, slow[1].step.number);
  ASSERT_EQ(slow[0].heaviest.size(), 2u);
  EXPECT_EQ(slow[0].heaviest[0].name, "Blur");

  profile.clear();
  EXPECT_TRUE(profile.steps().empty());
  EXPECT_TRUE(profile.slowSteps().empty());
  EXPECT_TRUE(profile.costs().empty());
}

// Nodes come and go as a graph is edited, and memory is used again.
TEST(PhStepProfileTest, AnotherObjectInTheSamePlaceIsAnotherObject) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  alignas(PhNode) std::byte place[sizeof(PhNode)];
  for (const char *name : {"First", "Second"}) {
    auto *node = new (place) PhNode();
    node->setName(name);
    {
      PhStepProfile::Step step(profile, 1.0);
      PhStepProfile::Work working(*node, PhStepWork::Update);
      work(2);
    }
    node->~PhNode();
  }
  const auto slow = profile.slowSteps();
  ASSERT_EQ(slow.size(), 2u);
  EXPECT_EQ(slow[0].heaviest.at(0).name, "Second");
  EXPECT_EQ(slow[1].heaviest.at(0).name, "First");
}

// What worked in the step before is expected again, in turn: it need not come.
TEST(PhStepProfileTest, WhoWorksMayChangeFromStepToStep) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  std::vector<std::unique_ptr<PhNode>> nodes;
  for (int i = 0; i < 20; ++i) {
    nodes.push_back(std::make_unique<PhNode>());
    nodes.back()->setName(std::to_string(i));
  }
  const auto heaviestOf = [&](const std::vector<int> &working, int heavy) {
    {
      PhStepProfile::Step step(profile, 0.001);
      for (const PhStepWork kind : {PhStepWork::Update, PhStepWork::Content})
        for (const int i : working) {
          PhStepProfile::Work one(*nodes[i], kind);
          if (i == heavy)
            work(2);
        }
    }
    const auto slow = profile.slowSteps();
    EXPECT_EQ(slow.at(0).heaviest.size(), std::min<size_t>(8, working.size()));
    const PhStepCost &cost = slow.at(0).heaviest.at(0);
    EXPECT_EQ(cost.id, nodes[heavy]->id());
    EXPECT_GE(cost.ms(PhStepWork::Update), 2.0f);
    EXPECT_GE(cost.ms(PhStepWork::Content), 2.0f);
    return cost.name;
  };
  std::vector<int> all(nodes.size());
  std::iota(all.begin(), all.end(), 0);
  EXPECT_EQ(heaviestOf(all, 3), "3");
  EXPECT_EQ(heaviestOf(all, 19), "19");
  EXPECT_EQ(heaviestOf({5, 4, 3}, 4), "4");
  EXPECT_EQ(heaviestOf({4, 7, 3, 5, 12}, 12), "12");
  EXPECT_EQ(heaviestOf({12}, 12), "12");
  // An id it is given later is what it is told of by.
  nodes[7]->setId("another");
  nodes[7]->setName("Seven");
  EXPECT_EQ(heaviestOf(all, 7), "Seven");
  // Some do nothing for a while, and are back.
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
  while (std::chrono::steady_clock::now() < until)
    heaviestOf({2, 9, 18}, 9);
  EXPECT_EQ(profile.costs().size(), 3u);
  EXPECT_EQ(profile.costs().at(0).name, "9");
  EXPECT_EQ(heaviestOf(all, 0), "0");
  EXPECT_EQ(heaviestOf(all, 18), "18");
}

// A step whose update waits for the physics has none.
TEST(PhStepProfileTest, AStepMayLeaveOutAKindOfWork) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  std::vector<std::unique_ptr<PhNode>> nodes;
  for (int i = 0; i < 6; ++i) {
    nodes.push_back(std::make_unique<PhNode>());
    nodes.back()->setName(std::to_string(i));
  }
  const auto step = [&](bool updates) {
    {
      PhStepProfile::Step step(profile, 0.001);
      if (updates)
        for (int i = 0; i < 4; ++i) {
          PhStepProfile::Work one(*nodes[i], PhStepWork::Update);
          if (i == 1)
            work(2);
        }
      for (int i = 5; i >= 2; --i) {
        PhStepProfile::Work one(*nodes[i], PhStepWork::Content);
        if (i == 4)
          work(4);
      }
    }
    return profile.slowSteps().at(0).heaviest;
  };
  for (const bool updates : {true, false, false, true, false, true, true}) {
    const auto heaviest = step(updates);
    ASSERT_EQ(heaviest.size(), updates ? 6u : 4u);
    EXPECT_TRUE(std::ranges::is_sorted(heaviest, std::ranges::greater{},
                                       &PhStepCost::longestMs));
    // By name: a busy machine may take longer over 2 ms than over 4.
    const auto content =
        std::ranges::find(heaviest, std::string("4"), &PhStepCost::name);
    ASSERT_NE(content, heaviest.end());
    EXPECT_GE(content->ms(PhStepWork::Content), 4.0f);
    EXPECT_EQ(content->ms(PhStepWork::Update), 0.0f);
    const auto update =
        std::ranges::find(heaviest, std::string("1"), &PhStepCost::name);
    ASSERT_EQ(update != heaviest.end(), updates);
    if (updates) {
      EXPECT_GE(update->ms(PhStepWork::Update), 2.0f);
      EXPECT_EQ(update->ms(PhStepWork::Content), 0.0f);
    }
  }
}

TEST(PhStepProfileTest, AStepMayBeLetGoOfOrStandAlone) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  PhNode node;
  const auto step = [&](auto &&say) {
    PhStepProfile::Step step(profile, 1.0);
    {
      PhStepProfile::Work working(node, PhStepWork::Update);
      work(2);
    }
    say(step);
    PhStepProfile::Work working(node, PhStepWork::Content);
    work(2);
  };
  step([](PhStepProfile::Step &) {});
  step([](PhStepProfile::Step &one) { one.forget(); });
  EXPECT_EQ(profile.steps().size(), 1u);
  EXPECT_EQ(profile.slowSteps().size(), 1u);
  EXPECT_TRUE(profile.costs().empty()) << "half a second is not over";
  step([](PhStepProfile::Step &one) { one.isAlone(); });
  const auto steps = profile.steps();
  ASSERT_EQ(steps.size(), 2u);
  EXPECT_EQ(steps[1].number, steps[0].number + 1);
  EXPECT_FALSE(steps[0].isAlone);
  EXPECT_TRUE(steps[1].isAlone);
  // Told at once, and of this one alone.
  const auto costs = profile.costs();
  ASSERT_EQ(costs.size(), 1u);
  EXPECT_NEAR(costs[0].totalMs(), costs[0].longestMs, 1e-3f);
  EXPECT_NEAR(costs[0].totalMs(), steps[1].stepMs, 0.5f);
}

TEST(PhStepProfileTest, WhatIsDoneBeforeAStepIsCountedWithIt) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  PhNode node;
  const auto update = [&] {
    PhStepProfile::Before before(profile);
    PhStepProfile::Part part(PhStepPart::Update);
    PhStepProfile::Work working(node, PhStepWork::Update);
    work(4);
  };
  update();
  EXPECT_TRUE(profile.steps().empty());
  for (int i = 0; i < 2; ++i) {
    PhStepProfile::Step step(profile, 1.0);
    PhStepProfile::Work working(node, PhStepWork::Drawing);
    work(2);
  }
  {
    PhStepProfile::Step step(profile, 1.0);
    update(); // it is within one: nothing but a part of that
  }
  const auto steps = profile.steps();
  ASSERT_EQ(steps.size(), 3u);
  EXPECT_EQ(steps[0].number, 1u);
  EXPECT_GE(steps[0].ms(PhStepPart::Update), 4.0f);
  EXPECT_GE(steps[0].stepMs, 6.0f);
  EXPECT_EQ(steps[1].ms(PhStepPart::Update), 0.0f);
  EXPECT_GE(steps[2].ms(PhStepPart::Update), 4.0f);
  const auto slow = profile.slowSteps();
  ASSERT_EQ(slow.size(), 3u);
  EXPECT_GE(slow[2].heaviest.at(0).ms(PhStepWork::Update), 4.0f);
  EXPECT_GE(slow[2].heaviest.at(0).ms(PhStepWork::Drawing), 2.0f);
  EXPECT_EQ(slow[1].heaviest.at(0).ms(PhStepWork::Update), 0.0f);
}

TEST(PhStepProfileTest, TheGpusTimeFindsItsStepWheneverItComes) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  PhStepProfile::GpuShare late;
  {
    PhStepProfile::Step step(profile, 1.0);
    late = PhStepProfile::gpuShare();
    late.add(2'000'000); // while it goes on
    work(2);
  }
  {
    PhStepProfile::Step step(profile, 1.0);
  }
  late.add(3'000'000); // and after
  EXPECT_NEAR(profile.steps()[0].gpuMs, 5.0f, 1e-3f);
  EXPECT_EQ(profile.steps()[1].gpuMs, 0.0f);
  EXPECT_NEAR(profile.slowSteps().at(0).step.gpuMs, 5.0f, 1e-3f);
  EXPECT_EQ(profile.steps(1).size(), 1u);
  // For nobody, and for one that is gone.
  PhStepProfile::gpuShare().add(1);
  {
    PhStepProfile gone;
    PhStepProfile::Step step(gone, 1.0);
    late = PhStepProfile::gpuShare();
  }
  late.add(1);
}

TEST(PhStepProfileTest, AMinuteIsKept) {
  const PhStepProfile::Watch watch;
  PhStepProfile profile;
  for (size_t i = 0; i < PhStepProfile::kSteps + 10; ++i)
    PhStepProfile::Step step(profile, 16.0);
  const auto steps = profile.steps();
  ASSERT_EQ(steps.size(), PhStepProfile::kSteps);
  EXPECT_EQ(steps.front().number, 11u);
  EXPECT_EQ(steps.back().number, PhStepProfile::kSteps + 10);
}
