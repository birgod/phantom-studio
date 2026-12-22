// Links between properties: one value, whichever end is changed, while a scene
// plays and while it does not.

#include <command/PhCommandServer.hpp>
#include <command/property/PhSetExpressionCommand.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhColor.hpp>
#include <expression/PhExpressionNames.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <math/PhVector.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <thread>

// Reads something nobody can set, and takes no more than 10 of another.
class PhLinkedSensor3d : public PhComponent3d {
public:
  double reading() const { return value; }
  double level() const { return _level; }
  void setLevel(double level) { _level = level > 10.0 ? 10.0 : level; }
  int count() const { return _count; }
  void setCount(int count) { _count = count; }
  double value = 1.0;

private:
  double _level = 0.0;
  int _count = 0;
};

PH_REGISTRATION {
  PhType<PhLinkedSensor3d>("TestLinkedSensor3d")
      .constructor<>()
      .base<PhComponent3d>()
      .readOnlyProperty("reading", &PhLinkedSensor3d::reading)
      .property("level", &PhLinkedSensor3d::level, &PhLinkedSensor3d::setLevel)
      .property("count", &PhLinkedSensor3d::count, &PhLinkedSensor3d::setCount);
}

namespace {

constexpr double kStep = 1.0 / 60.0;

void link(PhObject *object, const std::string &key, const std::string &to) {
  PhSetExpressionCommand command(object, key, "<-> " + to);
  ASSERT_EQ(command.whyNot(), "") << key << " <-> " << to;
  command.execute();
}

void express(PhObject *object, const std::string &key,
             const std::string &text) {
  PhSetExpressionCommand(object, key, text).execute();
}

std::string errorOf(const PhObject *object, const std::string &key) {
  return PhObjectExpressions::of(*object).at(key).error;
}

PhArchive saved(PhObject *object) {
  return PhReflectionArchive::save(object, object->typeInfo());
}

float xOf(const PhNode3d *node) { return node->transform().position().x(); }

class PhPropertyLinkTest : public PhGraphAssetsTest {
protected:
  PhNode3d *node(const std::string &name, float x = 0.0f) {
    auto *made = scene.createNode(name);
    moveTo(made, x);
    return made;
  }
  static void moveTo(PhNode3d *node, float x) {
    node->transform().setPosition({x, 0.0f, 0.0f});
  }
  template <class T> T *put(PhNode3d *on) {
    auto made = std::make_shared<T>();
    on->addComponent(made);
    return made.get();
  }
  // As a runtime does before it publishes a scene that stands still.
  void settle() { scene.previewExpressions(); }
  void step() { scene.update(kStep); }

  PhScene3d scene;
};

} // namespace

TEST_F(PhPropertyLinkTest, WhicheverEndIsChangedTheOtherFollows) {
  auto *slider = node("Slider", 3.0f);
  auto *a = node("A", 1.0f);
  auto *b = node("B", 2.0f);
  link(a, "position.x", "@Slider.position.x");
  link(b, "position.x", "@Slider.position.x");
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 3.0f) << "the value is the Slider's";
  EXPECT_FLOAT_EQ(xOf(b), 3.0f);

  moveTo(slider, 4.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 4.0f);
  moveTo(b, 5.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(slider), 5.0f);
  EXPECT_FLOAT_EQ(xOf(a), 5.0f) << "in one go";
  a->transform().setPosition({5.0f, 9.0f, 0.0f});
  settle();
  EXPECT_FLOAT_EQ(slider->transform().position().y(), 0.0f)
      << "the rest of it is its own";

  moveTo(slider, 6.0f);
  moveTo(a, 7.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 6.0f) << "with both changed the Slider's counts";

  scene.start();
  moveTo(a, 8.0f);
  step();
  EXPECT_FLOAT_EQ(xOf(slider), 8.0f);
  EXPECT_FLOAT_EQ(xOf(b), 8.0f);
  scene.stop();
}

TEST_F(PhPropertyLinkTest, AChainIsOneValueToo) {
  auto *a = node("A", 1.0f);
  auto *b = node("B", 2.0f);
  auto *c = node("C", 3.0f);
  link(a, "position.x", "@B.position.x");
  link(b, "position.x", "@C.position.x");
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 3.0f);
  moveTo(a, 4.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(b), 4.0f);
  EXPECT_FLOAT_EQ(xOf(c), 4.0f);
  moveTo(b, 5.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 5.0f);
  EXPECT_FLOAT_EQ(xOf(c), 5.0f);

  link(c, "position.x", "@A.position.x");
  settle();
  for (auto *each : {a, b, c})
    EXPECT_NE(errorOf(each, "position.x").find("circle"), std::string::npos);
  moveTo(a, 6.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(c), 5.0f);
}

TEST_F(PhPropertyLinkTest, OneUndoTakesAnEditOfEitherEndBack) {
  auto *slider = node("Slider", 3.0f);
  auto *a = node("A", 1.0f);
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  const auto move = [&](PhNode3d *node, float x) {
    commands.execute(std::make_unique<PhSetPropertyCommand>(
        node, "position",
        PhVariant(std::make_shared<PhVector3f>(x, 0.0f, 0.0f))));
    settle();
  };
  const auto undo = [&] {
    commands.undo();
    settle();
  };
  commands.execute(std::make_unique<PhSetExpressionCommand>(
      a, "position.x", "<-> @Slider.position.x"));
  settle();
  move(a, 10.0f);
  EXPECT_FLOAT_EQ(xOf(slider), 10.0f);
  move(slider, 20.0f);
  EXPECT_FLOAT_EQ(xOf(a), 20.0f);
  undo();
  EXPECT_FLOAT_EQ(xOf(a), 10.0f);
  undo();
  EXPECT_FLOAT_EQ(xOf(a), 3.0f);
  EXPECT_FLOAT_EQ(xOf(slider), 3.0f);
  undo();
  EXPECT_FLOAT_EQ(xOf(a), 1.0f) << "what it had before it was linked";
  EXPECT_FLOAT_EQ(xOf(slider), 3.0f);
  commands.redo();
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 3.0f);
  commands.redo();
  settle();
  EXPECT_FLOAT_EQ(xOf(slider), 10.0f);

  // Taken away, each keeps the value.
  express(a, "position.x", "");
  moveTo(slider, 1.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 10.0f);
  commands.clear();
}

TEST_F(PhPropertyLinkTest, WhatCannotBeSetIsOnlyFollowed) {
  auto *sensor = put<PhLinkedSensor3d>(node("Sensor"));
  auto *a = node("A");
  auto *b = node("B");
  link(a, "position.x", "@Sensor.reading");
  link(b, "position.x", "@A.position.x");
  settle();
  EXPECT_FLOAT_EQ(xOf(b), 1.0f);
  EXPECT_TRUE(PhObjectExpressions::isDriving(*a, "position.x"));
  EXPECT_FALSE(PhObjectExpressions::isDriving(*a, "position.y"));
  moveTo(a, 5.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 1.0f);
  moveTo(b, 5.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(b), 1.0f);
  sensor->value = 2.0;
  settle();
  EXPECT_FLOAT_EQ(xOf(b), 2.0f);

  auto *locked = node("Locked", 7.0f);
  locked->setLocked(true);
  link(b, "position.x", "@Locked.position.x");
  settle();
  moveTo(b, 8.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(locked), 7.0f);
  EXPECT_FLOAT_EQ(xOf(b), 7.0f);
}

TEST_F(PhPropertyLinkTest, TheOtherEndMayTakeAnotherValueThanItIsGiven) {
  auto *sensor = put<PhLinkedSensor3d>(node("Sensor"));
  auto *a = node("A");
  link(a, "position.x", "@Sensor.level");
  link(a, "position.y", "@Sensor.count");
  settle();
  moveTo(a, 50.0f);
  settle();
  EXPECT_DOUBLE_EQ(sensor->level(), 10.0);
  EXPECT_FLOAT_EQ(xOf(a), 10.0f);
  moveTo(a, 60.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 10.0f) << "though nothing changed there this time";

  a->transform().setPosition({0.1f, 2.4f, 0.0f});
  settle();
  EXPECT_DOUBLE_EQ(sensor->level(), 0.1) << "and not 0.10000000149";
  EXPECT_EQ(sensor->count(), 2);
  EXPECT_FLOAT_EQ(a->transform().position().y(), 2.0f);
}

TEST_F(PhPropertyLinkTest, WholeVectorsAndColoursAreLinked) {
  auto *a = node("A");
  auto *b = node("B");
  auto *one = put<PhLightComponent3d>(a);
  auto *two = put<PhLightComponent3d>(b);
  a->transform().setPosition({1.0f, 2.0f, 3.0f});
  one->setColor(PhColor(0.1f, 0.2f, 0.3f, 0.4f));
  link(b, "position", "@A.position");
  link(two, "color", "@A.color");
  link(two, "castShadows", "@A.castShadows");
  settle();
  EXPECT_EQ(b->transform().position(), PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_FLOAT_EQ(two->color().a, 0.4f);
  b->transform().setPosition({4.0f, 5.0f, 6.0f});
  two->setColor(PhColor(1.0f, 0.5f, 0.0f, 0.2f));
  two->setCastShadows(!one->castShadows());
  const bool shadows = two->castShadows();
  settle();
  EXPECT_EQ(a->transform().position(), PhVector3f(4.0f, 5.0f, 6.0f));
  EXPECT_FLOAT_EQ(one->color().g, 0.5f);
  EXPECT_FLOAT_EQ(one->color().a, 0.2f);
  EXPECT_EQ(one->castShadows(), shadows);
}

TEST_F(PhPropertyLinkTest, WhatCannotBeLinkedIsSaid) {
  auto *a = node("A", 1.0f);
  auto *b = node("B", 2.0f);
  for (const char *to : {"@B.position.x * 2", "@B.position", "2", "@Nobody.x",
                         "@B.name", "@B.position.xy", "time"}) {
    link(a, "position.x", to);
    settle();
    EXPECT_NE(errorOf(a, "position.x"), "") << to;
    EXPECT_FLOAT_EQ(xOf(a), 1.0f) << to;
  }
  EXPECT_NE(
      PhSetExpressionCommand(a, "position.x", "<-> @A.position.x").whyNot(),
      "");
  EXPECT_EQ(
      PhSetExpressionCommand(a, "position.x", "<-> @A.position.y").whyNot(),
      "");

  // One that comes later is found.
  link(a, "position.x", "@Later.position.x");
  settle();
  node("Later", 9.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(a), 9.0f);
  EXPECT_FLOAT_EQ(xOf(b), 2.0f);
}

// The value under an expression is what a file gets, at both ends.
TEST_F(PhPropertyLinkTest, FollowsWhatAnExpressionDrives) {
  auto *slider = node("Slider", 3.0f);
  auto *a = node("A", 1.0f);
  auto *reader = node("Reader");
  link(a, "position.x", "@Slider.position.x");
  express(slider, "position.x", "frame + 10");
  express(reader, "position.x", "@A.position.x * 2");
  settle();
  const PhArchive before = saved(a);
  EXPECT_FLOAT_EQ(xOf(a), 3.0f) << "stopped, both have the hand-set one";
  EXPECT_DOUBLE_EQ(
      PhObjectExpressions::of(*reader).at("position.x").result.toReal(), 20.0);

  scene.start();
  step();
  step();
  EXPECT_FLOAT_EQ(xOf(a), 11.0f);
  EXPECT_FLOAT_EQ(xOf(reader), 22.0f) << "in the same step";
  EXPECT_TRUE(saved(a) == before) << saved(a).toJson();
  moveTo(a, 100.0f);
  step();
  EXPECT_FLOAT_EQ(xOf(a), 12.0f) << "it is not a hand's to set now";
  scene.stop();
  settle();
  EXPECT_FLOAT_EQ(xOf(slider), 3.0f);
  EXPECT_FLOAT_EQ(xOf(a), 3.0f);
}

TEST_F(PhPropertyLinkTest, IsSavedByIdAndGoesWithACopy) {
  auto *group = node("Group");
  const auto child = [&](const char *name) {
    auto made = std::make_unique<PhNode3d>();
    made->setName(name);
    return group->addChild(std::move(made));
  };
  auto *slider = child("Slider");
  auto *a = child("A");
  link(a, "position.x", "@Slider.position.x");
  slider->setName("Big Knob");
  const std::string text = PhObjectExpressions::of(*a).at("position.x").text;
  EXPECT_NE(text.find(slider->id()), std::string::npos);
  EXPECT_EQ(PhExpressionNames(*a).shown(text), "<-> @\"Big Knob\".position.x");
  EXPECT_EQ(saved(a)["expressions"]["position.x"].asString(), text);

  const auto copies = phDuplicateSceneObjects(
      scene, nullptr, std::vector<std::string>{group->id()});
  ASSERT_EQ(copies.size(), 1u);
  auto *copy = dynamic_cast<PhNode3d *>(scene.findObjectById(copies[0]));
  ASSERT_NE(copy, nullptr);
  ASSERT_EQ(copy->children().size(), 2u);
  settle();
  auto *copiedSlider = copy->children()[0];
  auto *copiedA = copy->children()[1];
  moveTo(copiedA, 6.0f);
  settle();
  EXPECT_FLOAT_EQ(xOf(copiedSlider), 6.0f);
  EXPECT_FLOAT_EQ(xOf(slider), 0.0f);
}

TEST_F(PhPropertyLinkTest, NodesOfAGraphAreLinked) {
  PhGraphScene graph;
  auto *one = add<PhValueNode>(graph);
  one->setName("One");
  one->setValue(3.0);
  auto *two = add<PhValueNode>(graph);
  link(two, "value", "@One.value");
  graph.previewExpressions();
  EXPECT_DOUBLE_EQ(two->value(), 3.0);
  graph.start();
  two->setValue(4.0);
  graph.update(kStep);
  EXPECT_DOUBLE_EQ(one->value(), 4.0);
  graph.stop();
  graph.previewExpressions();
  two->setValue(5.0);
  graph.previewExpressions();
  EXPECT_DOUBLE_EQ(one->value(), 5.0);
}

// Each scene is touched on its own thread, also while neither plays.
TEST_F(PhPropertyLinkTest, ReachesIntoAnotherScene) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto one = std::make_shared<PhScene3d>();
  auto two = std::make_shared<PhSceneComposite>();
  auto *knob = one->createNode("Knob");
  moveTo(knob, 0.5f);
  auto *layer = two->createLayer("Logo");
  ASSERT_TRUE(scenes.registerScene("link-one", one));
  ASSERT_TRUE(scenes.registerScene("link-two", two));
  auto first = scenes.findRuntimeForSceneId(one->id());
  auto second = scenes.findRuntimeForSceneId(two->id());
  first->setThreaded(true);
  second->setThreaded(true);
  const auto knobIs = [&](float x) {
    float now = 0.0f;
    first->runTaskSync([&](PhScene &) { now = xOf(knob); });
    return std::abs(now - x) < 1e-5f;
  };
  const auto layerIs = [&](float opacity) {
    float now = 0.0f;
    second->runTaskSync([&](PhScene &) { now = layer->opacity(); });
    return std::abs(now - opacity) < 1e-5f;
  };
  const auto becomes = [](auto &&done) {
    for (int i = 0; i < 500; ++i) {
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  };
  second->runTaskSync(
      [&](PhScene &) { link(layer, "opacity", "@Knob.position.x"); });
  EXPECT_TRUE(becomes([&] { return layerIs(0.5f); }));
  first->runTaskSync([&](PhScene &) { moveTo(knob, 0.25f); });
  EXPECT_TRUE(becomes([&] { return layerIs(0.25f); }));

  // A drag: many values, and the layer never jumps back to an earlier one.
  for (int i = 1; i <= 40; ++i) {
    const float opacity = 0.25f + static_cast<float>(i) * 0.01f;
    second->runTaskSync([&](PhScene &) { layer->setOpacity(opacity); });
    std::this_thread::sleep_for(std::chrono::milliseconds(7));
    EXPECT_TRUE(layerIs(opacity)) << i;
  }
  EXPECT_TRUE(becomes([&] { return knobIs(0.65f); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_TRUE(layerIs(0.65f));

  // Both play.
  first->runTaskSync([&](PhScene &) { one->start(); });
  second->runTaskSync([&](PhScene &) { two->start(); });
  second->runTaskSync([&](PhScene &) { layer->setOpacity(0.1f); });
  EXPECT_TRUE(becomes([&] { return knobIs(0.1f); }));
  first->runTaskSync([&](PhScene &) { moveTo(knob, 0.9f); });
  EXPECT_TRUE(becomes([&] { return layerIs(0.9f); }));
  first->runTaskSync([&](PhScene &) { one->stop(); });
  second->runTaskSync([&](PhScene &) { two->stop(); });

  first->setThreaded(false);
  second->setThreaded(false);
  scenes.unregisterScene("link-one");
  scenes.unregisterScene("link-two");
}
