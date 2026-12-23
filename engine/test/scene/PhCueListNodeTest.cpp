// Cue List: which cue comes next, what it sends, and when the next follows.

#include <asset/PhAssetServer.hpp>
#include <graph/nodes/variables/PhCueListNode.hpp>
#include <resource/control/PhVariablesPresetResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <map>
#include <thread>
#include <vector>

namespace {

using Preset = PhVariablesPresetResource;
using Members = std::map<std::string, PhVariant>;
constexpr double kStep = 1.0 / 60.0;

class PhCueListNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show = std::make_shared<PhVariablesResource>();
    show->setVariables({"level (number) = 0"});
    list = add<PhCueListNode>(scene);
  }
  void TearDown() override {
    if (scene.isRunning())
      scene.stop();
    PhGraphAssetsTest::TearDown();
  }

  std::shared_ptr<Preset> preset(double level) const {
    auto made = std::make_shared<Preset>();
    made->setVariables(PhRef<PhVariablesResource>(show));
    made->setValues(PhVariant(
        std::make_shared<Members>(Members{{"level", PhVariant(level)}})));
    return made;
  }
  PhCue cue(std::string name, double level, double duration = 0.0) const {
    PhCue made;
    made.name = std::move(name);
    made.preset = preset(level);
    made.duration = duration;
    made.easing = PhTweenEasing::Linear;
    return made;
  }
  PhPulseCountNode *counted(const char *output) {
    auto *counter = add<PhPulseCountNode>(scene);
    wire(scene, list, output, counter, "in");
    return counter;
  }
  static int count(const PhGraphNode *counter) {
    const PhVariant &value = counter->findOutput("count")->value();
    return value.isValid() ? static_cast<int>(value.toReal()) : 0;
  }

  void step() { scene.update(kStep); }
  void pulse(const char *input) {
    list->findInput(input)->receivePulse();
    step();
  }
  void go(PhVariant to) {
    list->findInput("cue")->setValue(std::move(to));
    pulse("go");
  }
  double level() const { return show->value("level").toReal(); }
  int number() const {
    return static_cast<int>(list->findOutput("number")->value().toReal());
  }
  std::string text(const char *output) const {
    return list->findOutput(output)->value().toString();
  }
  template <class Done> bool within(double seconds, const Done &done) {
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::duration<double>(seconds);
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      step();
    }
    return true;
  }

  PhGraphScene scene;
  PhCueListNode *list = nullptr;
  std::shared_ptr<PhVariablesResource> show;
};

} // namespace

TEST_F(PhCueListNodeTest, GoesThroughThemOneByOne) {
  list->setCues({cue("Dark", 1.0), cue("Dawn", 2.0), cue("Day", 3.0)});
  const auto *started = counted("started");
  const auto *done = counted("done");
  const auto *ended = counted("ended");
  const auto *dawn = counted("Dawn");
  scene.start();
  step();
  EXPECT_EQ(number(), 0) << "none of them yet";
  EXPECT_EQ(text("name"), "");
  EXPECT_EQ(text("upcoming"), "Dark");
  EXPECT_DOUBLE_EQ(level(), 0.0);
  pulse("previous");
  EXPECT_EQ(number(), 0);

  pulse("next");
  EXPECT_EQ(number(), 1);
  EXPECT_DOUBLE_EQ(level(), 1.0);
  EXPECT_EQ(count(dawn), 0);
  pulse("next");
  EXPECT_EQ(text("name"), "Dawn");
  EXPECT_EQ(text("upcoming"), "Day");
  EXPECT_EQ(count(dawn), 1);
  EXPECT_EQ(count(started), 2);
  EXPECT_EQ(count(done), 2);
  EXPECT_EQ(count(ended), 0);
  pulse("next");
  EXPECT_DOUBLE_EQ(level(), 3.0);
  EXPECT_EQ(text("upcoming"), "");
  EXPECT_EQ(count(ended), 1);
  pulse("next");
  EXPECT_EQ(number(), 3) << "there is nothing after the last";
  EXPECT_EQ(count(started), 3);

  pulse("previous");
  EXPECT_EQ(number(), 2);
  EXPECT_DOUBLE_EQ(level(), 2.0);
  pulse("reset");
  EXPECT_EQ(number(), 0);
  EXPECT_DOUBLE_EQ(level(), 2.0) << "the variables stay as they are";

  list->setLoop(true);
  go(PhVariant(3.0));
  EXPECT_EQ(text("upcoming"), "Dark");
  EXPECT_EQ(count(ended), 1) << "there is no last one";
  pulse("next");
  EXPECT_EQ(number(), 1);
}

TEST_F(PhCueListNodeTest, GoesToOneByItsNameOrNumber) {
  list->setCues({cue("Dark", 1.0), cue("Dawn", 2.0), cue("7", 3.0)});
  const auto *failed = counted("failed");
  const auto *started = counted("started");
  scene.start();
  step();
  pulse("go");
  EXPECT_EQ(count(failed), 1) << "it does not say which";
  EXPECT_NE(text("error"), "");
  go(PhVariant(std::string("Dawn")));
  EXPECT_EQ(number(), 2);
  EXPECT_EQ(text("error"), "");
  go(PhVariant(1.0));
  EXPECT_EQ(number(), 1);
  go(PhVariant(std::string("2")));
  EXPECT_EQ(number(), 2) << "a number that was typed";
  go(PhVariant(std::string("7")));
  EXPECT_EQ(number(), 3) << "a name goes first";
  EXPECT_EQ(count(started), 4);
  for (const PhVariant &wrong : {PhVariant(0.0), PhVariant(4.0), PhVariant(1.5),
                                 PhVariant(std::string("Night"))})
    go(wrong);
  EXPECT_EQ(count(failed), 5);
  EXPECT_NE(text("error").find("Night"), std::string::npos);
  EXPECT_EQ(number(), 3);
  EXPECT_EQ(count(started), 4);
}

TEST_F(PhCueListNodeTest, TakesItsTimeAndIsTakenOver) {
  list->setCues({cue("Slow", 1.0, 30.0), cue("Quick", 0.0, 0.15)});
  const auto *done = counted("done");
  scene.start();
  pulse("next");
  EXPECT_TRUE(list->needsGraphTick());
  EXPECT_EQ(count(done), 0);
  EXPECT_LT(list->findOutput("progress")->value().toReal(), 0.5);
  pulse("next");
  EXPECT_EQ(number(), 2) << "it need not be waited for";
  ASSERT_TRUE(within(2.0, [&] { return count(done) == 1; }));
  EXPECT_DOUBLE_EQ(level(), 0.0);
  EXPECT_DOUBLE_EQ(list->findOutput("progress")->value().toReal(), 1.0);
  EXPECT_FALSE(list->needsGraphTick());
  EXPECT_EQ(count(done), 1) << "the slow one never was";
}

TEST_F(PhCueListNodeTest, OneMayBringOnTheNext) {
  std::vector<PhCue> cues = {cue("One", 1.0), cue("Two", 2.0),
                             cue("Three", 3.0)};
  cues[0].autoNext = true;
  cues[1].autoNext = true;
  cues[1].wait = 0.15;
  list->setCues(cues);
  const auto *started = counted("started");
  scene.start();
  pulse("next");
  EXPECT_EQ(number(), 1) << "each of them is there for a step";
  step();
  EXPECT_EQ(number(), 2);
  step();
  EXPECT_EQ(number(), 2) << "it waits";
  EXPECT_TRUE(list->needsGraphTick());
  ASSERT_TRUE(within(2.0, [&] { return number() == 3; }));
  EXPECT_EQ(count(started), 3);

  // Somebody else's choice puts an end to the waiting.
  go(PhVariant(2.0));
  go(PhVariant(3.0));
  EXPECT_FALSE(list->needsGraphTick());
  go(PhVariant(2.0));
  pulse("reset");
  EXPECT_FALSE(list->needsGraphTick());
}

TEST_F(PhCueListNodeTest, HasAnOutputForEachName) {
  list->setCues({cue("Dark", 1.0), cue("Dawn", 2.0), cue("Dark", 3.0),
                 cue("", 4.0), cue("done", 5.0)});
  const size_t pins = list->outputs().size();
  ASSERT_TRUE(list->findOutput("Dawn"));
  EXPECT_TRUE(list->findOutput("Dawn")->isExec());
  const auto *dark = counted("Dark");
  const auto *done = counted("done");
  scene.start();
  for (int i = 0; i < 5; ++i)
    pulse("next");
  EXPECT_EQ(count(dark), 2) << "of both that are called so";
  EXPECT_EQ(count(done), 5) << "one called as a pin of the node has none";

  // One that is wired is not taken away under its wire.
  list->setCues({cue("Day", 1.0)});
  EXPECT_TRUE(list->findOutput("Dark"));
  EXPECT_FALSE(list->findOutput("Dawn"));
  EXPECT_TRUE(list->findOutput("Day"));
  EXPECT_EQ(list->outputs().size(), pins);
  step();
  EXPECT_EQ(number(), 1) << "there are no five of them now";
}

TEST_F(PhCueListNodeTest, OneMayHaveNoPresetAndOneMayFail) {
  PhCue bare;
  bare.name = "Bang";
  PhCue broken = cue("Broken", 1.0);
  broken.preset = std::make_shared<Preset>();
  broken.autoNext = true;
  list->setCues({bare, broken, cue("Day", 3.0)});
  const auto *bang = counted("Bang");
  const auto *failed = counted("failed");
  scene.start();
  pulse("next");
  EXPECT_EQ(count(bang), 1);
  EXPECT_DOUBLE_EQ(level(), 0.0);
  pulse("next");
  EXPECT_EQ(count(failed), 1);
  EXPECT_NE(text("error"), "");
  step();
  EXPECT_EQ(number(), 2) << "it does not go on by itself";
  pulse("next");
  EXPECT_EQ(number(), 3) << "but may be led past";
  EXPECT_EQ(text("error"), "");
}

// As a project is opened again, its presets found by their ids.
TEST_F(PhCueListNodeTest, IsReadWithItsPresetsAndPins) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(
      assets.createAsset("VariablesPresetResource", "assets://Dark.asset"));
  PhCue saved;
  saved.name = "Dark";
  saved.preset = std::dynamic_pointer_cast<Preset>(
      assets.openAsset("assets://Dark.asset"));
  ASSERT_TRUE(saved.preset);
  saved.duration = 2.5;
  saved.easing = PhTweenEasing::EaseInCubic;
  saved.autoNext = true;
  saved.wait = 1.5;
  list->setCues({saved, PhCue()});
  const PhArchiveRefResolver refs = PhAssetServer::referenceResolver();
  const PhArchive file =
      PhReflectionArchive::save(list, list->typeInfo(), &refs);
  PhCueListNode read;
  PhReflectionArchive::load(&read, read.typeInfo(), file, &refs);
  EXPECT_EQ(read.cues(), list->cues());
  EXPECT_TRUE(read.findOutput("Dark"));
}
