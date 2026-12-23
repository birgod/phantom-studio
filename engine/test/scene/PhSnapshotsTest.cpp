// Snapshots: what is remembered, stored and brought back, in the scenes that
// play and in those that do not.

#include <command/PhCommandServer.hpp>
#include <core/PhColor.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <resource/control/PhSnapshotsResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/nodes/scene/PhSnapshotNodes.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <stdexcept>
#include <thread>

namespace {

constexpr double kStep = 1.0 / 60.0;

int countOf(const PhGraphNode *counter) {
  const PhVariant &count = counter->findOutput("count")->value();
  return count.isValid() ? static_cast<int>(count.toReal()) : 0;
}

class PhSnapshotsTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show = std::make_shared<PhVariablesResource>();
    show->setName("Show");
    show->setVariables({"level (number 0..1) = 0.5", "part (text) = intro"});
    scene = std::make_shared<PhScene3d>();
    lamp = scene->createNode("Lamp");
    auto made = std::make_shared<PhLightComponent3d>();
    lamp->addComponent(made);
    light = made.get();
    light->setIntensity(1.0f);
    ASSERT_TRUE(scenes().registerScene("snapshots", scene));
    runtime = scenes().findRuntimeForSceneId(scene->id());
    publish();
    states = std::make_shared<PhSnapshotsResource>();
  }
  void TearDown() override {
    if (scene->sceneState() != PhScene::SceneState::Stopped)
      scene->stop();
    runtime.reset();
    scenes().unregisterScene("snapshots");
    PhGraphAssetsTest::TearDown();
  }
  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }
  // What the scene says of itself, which names are looked up in.
  void publish() {
    runtime->runTaskSync([](PhScene &) {});
  }
  void moveTo(float x, float y = 0.0f) {
    lamp->transform().setPosition({x, y, 0.0f});
  }
  float x() const { return lamp->transform().position().x(); }
  float y() const { return lamp->transform().position().y(); }

  template <class Done> bool within(double seconds, const Done &done) {
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::duration<double>(seconds);
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      scene->update(kStep);
    }
    return true;
  }

  std::shared_ptr<PhVariablesResource> show;
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhNode3d *lamp = nullptr;
  PhLightComponent3d *light = nullptr;
  std::shared_ptr<PhSnapshotsResource> states;
};

} // namespace

TEST_F(PhSnapshotsTest, RemembersByIdAndSaysItByName) {
  states->setRemembers(
      {"@Lamp.intensity", "@Lamp.position.y", "@Show", "@Show.level"});
  const auto items = states->items();
  ASSERT_EQ(items.size(), 4u);
  EXPECT_EQ(items[0], "@[" + light->id() + "].intensity");
  EXPECT_EQ(items[1], "@[" + lamp->id() + "].position.y");
  EXPECT_EQ(items[2], "@[" + show->id() + "]");
  EXPECT_EQ(items[3], "@[" + show->id() + "].level");
  EXPECT_TRUE(states->isRemembered(light->id(), "intensity"));

  lamp->setName("Spot");
  show->setName("Evening Show");
  publish();
  const auto shown = states->remembers();
  EXPECT_EQ(shown[0], "@Spot.intensity");
  EXPECT_EQ(shown[1], "@Spot.position.y");
  EXPECT_EQ(shown[2], "@\"Evening Show\"");
  EXPECT_EQ(shown[3], "@\"Evening Show\".level");

  states->remember(light->id(), "intensity");
  EXPECT_EQ(states->items().size(), 4u) << "once is enough";
  states->forget(light->id(), "intensity");
  EXPECT_FALSE(states->isRemembered(light->id(), "intensity"));
}

TEST_F(PhSnapshotsTest, BringsBackWhatWasStored) {
  states->setRemembers(
      {"@Lamp.intensity", "@Lamp.position", "@Lamp.lightType", "@Show"});
  moveTo(1.0f, 2.0f);
  const auto type = light->lightType();
  ASSERT_TRUE(states->store("Intro")) << states->status().message;
  EXPECT_EQ(states->status().severity, PhSeverity::Ok)
      << states->status().message;

  moveTo(5.0f, 6.0f);
  light->setIntensity(3.0f);
  light->setLightType(type == PhLightComponent3d::LightType::Spot
                          ? PhLightComponent3d::LightType::Point
                          : PhLightComponent3d::LightType::Spot);
  show->setValue("level", 0.9);
  show->setValue("part", PhVariant(std::string("finale")));
  ASSERT_TRUE(states->store("Finale"));
  EXPECT_EQ(states->nameOptions(), "Intro\nFinale\n");

  scene->start();
  states->recall("Intro");
  scene->update(kStep);
  EXPECT_FLOAT_EQ(x(), 1.0f);
  EXPECT_FLOAT_EQ(y(), 2.0f);
  EXPECT_FLOAT_EQ(light->intensity(), 1.0f);
  EXPECT_EQ(light->lightType(), type);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.5);
  EXPECT_EQ(show->value("part").toString(), "intro");
  // It lets go of what it has put there.
  moveTo(7.0f);
  scene->update(kStep);
  EXPECT_FLOAT_EQ(x(), 7.0f);
  EXPECT_THROW(states->recall("Encore"), std::invalid_argument);
}

TEST_F(PhSnapshotsTest, GetsThereInTimeFromWhereItIs) {
  states->setRemembers({"@Lamp.position.x"});
  moveTo(10.0f, 1.0f);
  ASSERT_TRUE(states->store("Far"));
  moveTo(0.0f, 1.0f);
  ASSERT_TRUE(states->store("Near"));
  scene->start();
  moveTo(4.0f, 1.0f);
  states->recall("Far", 0.3, PhTweenEasing::Linear);
  float last = 4.0f;
  bool between = false;
  ASSERT_TRUE(within(2.0, [&] {
    lamp->transform().setPosition({x(), 8.0f, 0.0f});
    EXPECT_GE(x(), last);
    last = x();
    between = between || (last > 4.0f && last < 10.0f);
    return last == 10.0f;
  }));
  EXPECT_TRUE(between);
  EXPECT_FLOAT_EQ(y(), 8.0f) << "only the number that is remembered";

  // A later one takes over from where things are.
  states->recall("Near", 30.0);
  scene->update(kStep);
  EXPECT_GT(x(), 9.0f);
  states->recall("Far");
  scene->update(kStep);
  scene->update(kStep);
  EXPECT_FLOAT_EQ(x(), 10.0f);
}

TEST_F(PhSnapshotsTest, WhileNothingPlaysItIsAnEditToUndo) {
  states->setRemembers({"@Lamp.position", "@Lamp.intensity"});
  moveTo(3.0f);
  ASSERT_TRUE(states->store("There"));
  moveTo(0.0f);
  light->setIntensity(4.0f);
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  states->recall("There", 5.0);
  publish();
  EXPECT_FLOAT_EQ(x(), 3.0f) << "at once";
  EXPECT_FLOAT_EQ(light->intensity(), 1.0f);
  commands.undo();
  publish();
  EXPECT_FLOAT_EQ(x(), 0.0f);
  EXPECT_FLOAT_EQ(light->intensity(), 4.0f) << "one step undoes all of it";
}

TEST_F(PhSnapshotsTest, ReachesASceneThatStandsStill) {
  states->setRemembers({"@Lamp.position"});
  moveTo(3.0f);
  ASSERT_TRUE(states->store("There"));
  moveTo(0.0f);
  PhGraphScene other;
  other.start();
  states->recall("There");
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (x() != 3.0f && std::chrono::steady_clock::now() < end) {
    other.update(kStep);
    publish();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_FLOAT_EQ(x(), 3.0f);
  other.stop();
}

TEST_F(PhSnapshotsTest, GoesBetweenThemByTheirOrder) {
  states->setRemembers({"@Lamp.position.x", "@Lamp.lightType", "@Show.level"});
  moveTo(0.0f);
  light->setLightType(PhLightComponent3d::LightType::Point);
  show->setValue("level", 0.0);
  states->store("A");
  moveTo(10.0f);
  light->setLightType(PhLightComponent3d::LightType::Spot);
  show->setValue("level", 1.0);
  states->store("B");
  moveTo(-10.0f);
  states->store("C");
  scene->start();
  const auto at = [&](double position) {
    states->morph(position);
    scene->update(kStep);
    return x();
  };
  EXPECT_FLOAT_EQ(at(0.25), 2.5f);
  EXPECT_EQ(light->lightType(), PhLightComponent3d::LightType::Point);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.25);
  EXPECT_FLOAT_EQ(at(0.75), 7.5f);
  EXPECT_EQ(light->lightType(), PhLightComponent3d::LightType::Spot)
      << "the nearer one's";
  EXPECT_FLOAT_EQ(at(1.5), 0.0f);
  show->setSwitchAtStart({"level"});
  at(0.25);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.0) << "one that switches";
  at(0.75);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 1.0);
  EXPECT_FLOAT_EQ(at(9.0), -10.0f) << "no further than the last";
}

TEST_F(PhSnapshotsTest, SaysWhatItLeavesOut) {
  EXPECT_FALSE(states->store("Empty"));
  EXPECT_EQ(states->status().severity, PhSeverity::Error);
  states->setRemembers({"@Nobody.intensity"});
  EXPECT_FALSE(states->store("Nobody"));
  EXPECT_FALSE(states->has("Nobody"));
  states->setRemembers({"@Nobody.intensity", "@Lamp.intensity"});
  EXPECT_TRUE(states->store("Some"));
  EXPECT_EQ(states->status().severity, PhSeverity::Warning);
  EXPECT_NE(states->status().message.find("@Nobody.intensity"),
            std::string::npos);
  EXPECT_FALSE(states->store(""));

  states->rename("Some", "All");
  EXPECT_TRUE(states->has("All"));
  EXPECT_THROW(states->rename("Some", "Other"), std::invalid_argument);
  states->remove("All");
  EXPECT_FALSE(states->has("All"));
}

TEST_F(PhSnapshotsTest, IsSavedWithItsSnapshotsAndNotTheirNames) {
  states->setRemembers({"@Lamp.position", "@Lamp.lightType"});
  moveTo(3.0f, 4.0f);
  states->store("There");
  const PhArchive file =
      PhReflectionArchive::save(states.get(), states->typeInfo());
  EXPECT_EQ(file.find("remembers"), nullptr);
  EXPECT_EQ(file.find("selected"), nullptr);
  auto read = std::make_shared<PhSnapshotsResource>();
  PhReflectionArchive::load(read.get(), read->typeInfo(), file);
  EXPECT_EQ(read->items(), states->items());
  EXPECT_EQ(phValueJson(read->snapshots()), phValueJson(states->snapshots()));
  moveTo(0.0f);
  scene->start();
  read->recall("There");
  scene->update(kStep);
  EXPECT_FLOAT_EQ(x(), 3.0f);
  EXPECT_FLOAT_EQ(y(), 4.0f);
}

TEST_F(PhSnapshotsTest, AGraphStoresAndRecallsThem) {
  PhGraphScene graph;
  auto *store = add<PhStoreSnapshotNode>(graph);
  auto *recall = add<PhRecallSnapshotNode>(graph);
  auto *morph = add<PhMorphSnapshotsNode>(graph);
  auto *done = add<PhPulseCountNode>(graph);
  auto *failed = add<PhPulseCountNode>(graph);
  wire(graph, recall, "done", done, "in");
  wire(graph, recall, "failed", failed, "in");
  struct Pulser : PhGraphNode {
    Pulser() { addExecOutput("out"); }
  };
  auto *button = add<Pulser>(graph);
  wire(graph, button, "out", store, "trigger");
  store->setSnapshots(PhRef<PhSnapshotsResource>(states));
  recall->setSnapshots(PhRef<PhSnapshotsResource>(states));
  morph->setSnapshots(PhRef<PhSnapshotsResource>(states));
  states->setRemembers({"@Show.level"});
  store->setSnapshot("Low");
  recall->setSnapshot("Low");
  const auto pressStore = [&] {
    button->trigger("out");
    graph.update(kStep);
  };
  const auto pulse = [&](PhGraphNode *node) {
    node->findInput("trigger")->receivePulse();
    graph.update(kStep);
  };
  graph.start();
  graph.update(kStep);
  EXPECT_EQ(states->names().size(), 0u);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.5);
  pressStore();
  EXPECT_EQ(recall->snapshotOptions(), "Low\n");
  show->setValue("level", 1.0);
  store->findInput("name")->setValue(PhVariant(std::string("High")));
  pressStore();
  EXPECT_TRUE(states->has("High"));
  recall->setDuration(0.1);
  pulse(recall);
  EXPECT_EQ(countOf(done), 0);
  EXPECT_TRUE(recall->needsGraphTick());
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (countOf(done) == 0 && std::chrono::steady_clock::now() < end)
    graph.update(kStep);
  EXPECT_EQ(countOf(done), 1);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.5);
  morph->findInput("position")->setValue(0.5);
  graph.update(kStep);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.75);
  recall->findInput("name")->setValue(PhVariant(std::string("Gone")));
  pulse(recall);
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_NE(recall->failureMessage().find("Gone"), std::string::npos);
  graph.stop();
}

// Under the scene's own loop, while another thread stores and recalls.
TEST_F(PhSnapshotsTest, IsRecalledFromAnyThread) {
  states->setRemembers({"@Lamp.position", "@Lamp.intensity"});
  moveTo(1.0f);
  states->store("A");
  moveTo(2.0f);
  states->store("B");
  runtime->setThreaded(true);
  runtime->runTaskSync([](PhScene &s) { s.start(); });
  std::jthread other([&](std::stop_token stop) {
    while (!stop.stop_requested()) {
      states->store("C");
      states->remembers();
      std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
  });
  for (int i = 0; i < 300; ++i) {
    states->recall(i % 2 ? "A" : "B", i % 3 ? 0.002 : 0.0);
    if (i % 7 == 0)
      states->morph(0.5);
    std::this_thread::sleep_for(std::chrono::microseconds(500));
  }
  states->recall("B");
  float at = 0.0f;
  for (int i = 0; i < 200 && at != 2.0f; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    runtime->runTaskSync([&](PhScene &) { at = x(); });
  }
  EXPECT_FLOAT_EQ(at, 2.0f);
  other.request_stop();
  other.join();
  runtime->runTaskSync([](PhScene &s) { s.stop(); });
  runtime->setThreaded(false);
}
