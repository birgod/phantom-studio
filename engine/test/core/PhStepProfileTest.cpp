#include <core/PhNode.hpp>
#include <core/PhObject.hpp>
#include <core/PhStepProfile.hpp>

#include <chrono>
#include <memory>
#include <numeric>
#include <optional>
#include <thread>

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
