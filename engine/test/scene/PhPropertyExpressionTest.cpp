// Expressions on properties: what they come to while a scene plays, the
// hand-set value under them, and the objects they read.

#include <PhEngine.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhComponentValuesCommand.hpp>
#include <command/property/PhSetExpressionCommand.hpp>
#include <core/PhColor.hpp>
#include <expression/PhExpressionNames.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <graph/nodes/math/PhExpressionNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <math/PhVector.hpp>
#include <resource/device/PhControlDeviceResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

// Moves its node every step, as a script would.
class PhPushComponent3d : public PhComponent3d {
public:
  void onUpdate(double) override {
    ++pushes;
    node()->transform().setPosition(
        {static_cast<float>(pushes), static_cast<float>(pushes), 0.0f});
  }
  int pushes = 0;
};

// A controller with nothing behind it.
class PhTestKnobs : public PhControlDeviceResource {
public:
  bool hasControl(const std::string &name) const override {
    return name.starts_with("knob");
  }
  std::optional<double> controlValue(const std::string &name) const override {
    const auto found = at.find(name);
    return found == at.end() ? std::nullopt : std::optional(found->second);
  }
  Moved lastMoved() const override { return {}; }
  std::map<std::string, double> at;
};

PH_REGISTRATION {
  PhType<PhTestKnobs>("TestKnobs")
      .constructor<>()
      .base<PhControlDeviceResource>();
  PhType<PhPushComponent3d>("TestPushComponent3d")
      .constructor<>()
      .base<PhComponent3d>();
}

namespace {

constexpr double kStep = 1.0 / 60.0;

void express(PhObject *object, const std::string &key,
             const std::string &text) {
  PhSetExpressionCommand command(object, key, text);
  ASSERT_EQ(command.whyNot(), "") << key << " = " << text;
  command.execute();
}

std::string errorOf(const PhObject *object, const std::string &key) {
  const auto &entries = PhObjectExpressions::of(*object);
  const auto entry = entries.find(key);
  return entry == entries.end() ? "(none)" : entry->second.error;
}

double resultOf(const PhObject *object, const std::string &key) {
  return PhObjectExpressions::of(*object).at(key).result.toReal();
}

PhArchive saved(PhObject *object) {
  return PhReflectionArchive::save(object, object->typeInfo());
}

float xOf(const PhNode3d *node) { return node->transform().position().x(); }

class PhPropertyExpressionTest : public PhGraphAssetsTest {
protected:
  PhNode3d *node(const std::string &name) { return scene.createNode(name); }
  static PhNode3d *child(PhNode3d *of, const std::string &name) {
    auto made = std::make_unique<PhNode3d>();
    made->setName(name);
    return of->addChild(std::move(made));
  }
  PhLightComponent3d *light(PhNode3d *on, float intensity) {
    auto made = std::make_shared<PhLightComponent3d>();
    made->setIntensity(intensity);
    on->addComponent(made);
    return made.get();
  }
  void play(int steps = 1) {
    if (scene.sceneState() == PhScene::SceneState::Stopped)
      scene.start();
    for (int i = 0; i < steps; ++i)
      scene.update(kStep);
  }

  PhScene3d scene;
};

} // namespace

TEST_F(PhPropertyExpressionTest,
       DrivesWhileItPlaysAndGivesTheHandSetValueBack) {
  auto *cube = node("Cube");
  cube->transform().setPosition({1.0f, 2.0f, 3.0f});
  express(cube, "position.x", "time * 60");
  EXPECT_FLOAT_EQ(xOf(cube), 1.0f);
  scene.previewExpressions();
  EXPECT_FLOAT_EQ(xOf(cube), 1.0f) << "stopped, it only says what it comes to";
  EXPECT_DOUBLE_EQ(resultOf(cube, "position.x"), 0.0);

  play(3);
  EXPECT_NEAR(xOf(cube), 3.0f, 1e-5);
  EXPECT_FLOAT_EQ(cube->transform().position().y(), 2.0f);
  EXPECT_TRUE(PhObjectExpressions::isDriving(*cube, "position.x"));
  EXPECT_FALSE(PhObjectExpressions::isDriving(*cube, "position.y"));

  scene.stop();
  EXPECT_FLOAT_EQ(xOf(cube), 1.0f);
  play();
  EXPECT_NEAR(xOf(cube), 1.0f, 1e-5) << "time begins again";
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, KnowsWhereTheMusicIs) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(server, nullptr);
  PhMusicalClock &music = server->music();
  music.stop();
  music.setTempo(90.0);
  music.setTimeSignature(6, 8);
  music.seek(4.5); // nine eighths: a bar and a half
  auto *cube = node("Cube");
  express(cube, "position.x", "beat");
  express(cube, "position.y", "bar");
  express(cube, "position.z", "tempo");
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 9.0f);
  EXPECT_FLOAT_EQ(cube->transform().position().y(), 1.5f);
  EXPECT_FLOAT_EQ(cube->transform().position().z(), 90.0f);
  music.setTimeSignature(4, 4);
  music.setTempo(120.0);
  music.seek(0.0);
}

TEST_F(PhPropertyExpressionTest, AFileHasTheHandSetValueAndTheExpression) {
  auto *cube = node("Cube");
  cube->transform().setPosition({1.0f, 2.0f, 3.0f});
  EXPECT_EQ(saved(cube).find("expressions"), nullptr) << "it has none";
  express(cube, "position.x", "50");
  const PhArchive before = saved(cube);
  play(2);
  ASSERT_FLOAT_EQ(xOf(cube), 50.0f);
  EXPECT_TRUE(saved(cube) == before) << saved(cube).toJson();

  PhNode3d read;
  PhReflectionArchive::load(&read, read.typeInfo(), before);
  EXPECT_FLOAT_EQ(xOf(&read), 1.0f);
  EXPECT_EQ(PhObjectExpressions::of(read).at("position.x").text, "50");
  scene.stop();
}

// Its file has the rotation and not the angles, which only read and write it.
TEST_F(PhPropertyExpressionTest, AnAngleTurnsPastWhereItsReadingWraps) {
  auto *cube = node("Cube");
  cube->setEulerAngles({10.0f, 20.0f, 30.0f});
  const PhArchive before = saved(cube);
  express(cube, "eulerAngles.x", "frame * 40");
  const PhArchive with = saved(cube);
  play(4);
  PhNode3d expected;
  expected.setEulerAngles({120.0f, 20.0f, 30.0f});
  EXPECT_TRUE(cube->transform().rotation().isApprox(
      expected.transform().rotation(), 1e-4f))
      << "the other two are as they were";
  EXPECT_TRUE(saved(cube) == with) << saved(cube).toJson();
  scene.stop();
  EXPECT_TRUE(saved(cube) == with);
  EXPECT_FALSE(with == before);
}

TEST_F(PhPropertyExpressionTest, TakesNumbersTruthsVectorsAndColours) {
  auto *cube = node("Cube");
  auto *lamp = light(cube, 1.0f);
  lamp->setColor(PhColor(0.1f, 0.2f, 0.3f, 0.4f));
  express(cube, "scale", "2");
  express(cube, "position", "vec3(1, 2, 3) * 2");
  express(lamp, "castShadows", "1 > 2");
  express(lamp, "color", "0.5");
  play();
  EXPECT_EQ(cube->transform().scale(), PhVector3f(2.0f, 2.0f, 2.0f));
  EXPECT_EQ(cube->transform().position(), PhVector3f(2.0f, 4.0f, 6.0f));
  EXPECT_FALSE(lamp->castShadows());
  EXPECT_FLOAT_EQ(lamp->color().g, 0.5f);
  EXPECT_FLOAT_EQ(lamp->color().a, 0.4f) << "one number is no transparency";
  express(lamp, "color", "vec4(1, 1, 1, 0)");
  play();
  EXPECT_FLOAT_EQ(lamp->color().a, 0.0f);
  scene.stop();
  EXPECT_FLOAT_EQ(lamp->color().a, 0.4f);

  EXPECT_NE(PhObjectExpressions::whyNot(*cube, "name"), "");
  EXPECT_NE(PhObjectExpressions::whyNot(*lamp, "lightType"), "")
      << "a choice is no number";
  EXPECT_NE(PhObjectExpressions::whyNot(*lamp, "intensity.x"), "");
  EXPECT_NE(PhObjectExpressions::whyNot(*cube, "nothing"), "");
}

TEST_F(PhPropertyExpressionTest, ReadsOthersInTheOrderTheyNeed) {
  auto *a = node("A");
  auto *b = node("B");
  auto *c = node("Front Light");
  auto *lamp = light(c, 1.0f);
  // Written backwards: the first needs the last.
  express(a, "position.x", "@B.position.x + 1");
  express(b, "position.x", "@\"Front Light\".intensity * 10");
  express(lamp, "intensity", "frame + 1");
  // One part from another of the same property is no loop.
  express(a, "position.y", "@self.position.x * 2");
  play(2);
  EXPECT_FLOAT_EQ(lamp->intensity(), 2.0f);
  EXPECT_FLOAT_EQ(xOf(b), 20.0f);
  EXPECT_FLOAT_EQ(xOf(a), 21.0f);
  EXPECT_FLOAT_EQ(a->transform().position().y(), 42.0f);
  scene.stop();

  // Stopped, each is worked out from what the others would be.
  scene.previewExpressions();
  EXPECT_DOUBLE_EQ(resultOf(a, "position.y"), 22.0);
  EXPECT_FLOAT_EQ(xOf(a), 0.0f);
}

TEST_F(PhPropertyExpressionTest, ALoopIsSaidAndTheRestGoesOn) {
  auto *a = node("A");
  auto *b = node("B");
  auto *c = node("C");
  a->transform().setPosition({7.0f, 0.0f, 0.0f});
  express(a, "position.x", "@B.position.x + 1");
  express(b, "position.x", "@A.position.x + 1");
  express(c, "position.x", "@A.position.x * 2");
  express(c, "position.y", "@self.position.y + 1");
  play(3);
  EXPECT_NE(errorOf(a, "position.x").find("circle"), std::string::npos);
  EXPECT_NE(errorOf(b, "position.x").find("circle"), std::string::npos);
  EXPECT_NE(errorOf(c, "position.y").find("very value"), std::string::npos);
  EXPECT_EQ(errorOf(c, "position.x"), "");
  EXPECT_FLOAT_EQ(xOf(a), 7.0f);
  EXPECT_FLOAT_EQ(xOf(c), 14.0f);
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, WithoutAnAnswerTheHandSetValueIsThere) {
  auto *cube = node("Cube");
  cube->transform().setPosition({5.0f, 0.0f, 0.0f});
  express(cube, "position.x", "20");
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 20.0f);
  for (const char *text : {"20 +", "speed * 2", "@Nobody.position.x",
                           "@Cube.nothing", "sqrt(-1)", "vec2(1, 2)"}) {
    express(cube, "position.x", text);
    play();
    EXPECT_FLOAT_EQ(xOf(cube), 5.0f) << text;
    EXPECT_NE(errorOf(cube, "position.x"), "") << text;
  }
  express(cube, "position.x", "30");
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 30.0f);
  EXPECT_EQ(errorOf(cube, "position.x"), "");
  express(cube, "position.x", "");
  EXPECT_FLOAT_EQ(xOf(cube), 5.0f);
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, WinsOverWhatAScriptPutThere) {
  auto *cube = node("Cube");
  cube->transform().setPosition({5.0f, 6.0f, 0.0f});
  cube->addComponent(std::make_shared<PhPushComponent3d>());
  express(cube, "position.x", "100");
  play(3);
  EXPECT_EQ(cube->transform().position(), PhVector3f(100.0f, 3.0f, 0.0f))
      << "what it does not write is the script's";
  EXPECT_FLOAT_EQ(saved(cube)["position"]["x"].asDouble(), 5.0);
  scene.stop();
  EXPECT_FLOAT_EQ(xOf(cube), 5.0f);
}

TEST_F(PhPropertyExpressionTest, NamesFollowARenameAndTellSameNamesApart) {
  auto *left = node("Left");
  auto *right = node("Right");
  auto *a = child(left, "Slider");
  auto *b = child(right, "Slider");
  a->transform().setPosition({1.0f, 0.0f, 0.0f});
  b->transform().setPosition({2.0f, 0.0f, 0.0f});
  auto *cube = node("Cube");
  express(cube, "position.x", "@Slider.position.x");
  play();
  EXPECT_NE(errorOf(cube, "position.x").find("2 objects"), std::string::npos)
      << errorOf(cube, "position.x");
  express(cube, "position.x", "@Right/Slider.position.x");
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 2.0f);

  const auto shown = [&] {
    return PhExpressionNames(*cube).shown(
        PhObjectExpressions::of(*cube).at("position.x").text);
  };
  EXPECT_EQ(shown(), "@Right/Slider.position.x");
  b->setName("Big Knob");
  EXPECT_EQ(shown(), "@\"Big Knob\".position.x");
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 2.0f);

  // Two of one kind on a node: the type says the component.
  auto *lamp = light(right, 3.0f);
  express(cube, "position.x", "@Right#LightComponent3d.intensity");
  EXPECT_NE(
      PhObjectExpressions::of(*cube).at("position.x").text.find(lamp->id()),
      std::string::npos);
  EXPECT_EQ(shown(), "@Right.intensity") << "the shortest that is its own";
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, FindsWhatComesLater) {
  auto *cube = node("Cube");
  express(cube, "position.x", "@Later.position.x");
  play();
  EXPECT_NE(errorOf(cube, "position.x"), "");
  auto *later = node("Later");
  later->transform().setPosition({4.0f, 0.0f, 0.0f});
  play(40);
  EXPECT_FLOAT_EQ(xOf(cube), 4.0f);
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, ACopyReadsTheCopy) {
  auto *group = node("Group");
  auto *slider = child(group, "Slider");
  auto *cube = child(group, "Cube");
  auto *outside = node("Outside");
  express(cube, "position.x",
          "@Slider.position.x + @Slider.position.y + @Outside.position.x");
  const auto copies = phDuplicateSceneObjects(
      scene, nullptr, std::vector<std::string>{group->id()});
  ASSERT_EQ(copies.size(), 1u);
  auto *copy = dynamic_cast<PhNode3d *>(scene.findObjectById(copies[0]));
  ASSERT_NE(copy, nullptr);
  slider->transform().setPosition({1.0f, 1.0f, 0.0f});
  outside->transform().setPosition({100.0f, 0.0f, 0.0f});
  PhNode3d *copiedSlider = nullptr;
  PhNode3d *copiedCube = nullptr;
  for (auto *child : copy->children())
    (PhObjectExpressions::of(*child).empty() ? copiedSlider : copiedCube) =
        child;
  ASSERT_NE(copiedSlider, nullptr);
  ASSERT_NE(copiedCube, nullptr);
  copiedSlider->transform().setPosition({10.0f, 10.0f, 0.0f});
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 102.0f);
  EXPECT_FLOAT_EQ(xOf(copiedCube), 120.0f);
  scene.stop();
}

TEST_F(PhPropertyExpressionTest, OneUndoTakesItBack) {
  auto *cube = node("Cube");
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  const auto run = [&](const char *key, const char *text) {
    commands.execute(std::make_unique<PhSetExpressionCommand>(cube, key, text));
  };
  run("position.x", "1");
  run("position.y", "2");
  run("position", "vec3(3, 3, 3)");
  EXPECT_EQ(PhObjectExpressions::of(*cube).size(), 1u);
  commands.undo();
  EXPECT_EQ(PhObjectExpressions::of(*cube).size(), 2u);
  commands.undo();
  commands.undo();
  EXPECT_TRUE(PhObjectExpressions::of(*cube).empty());
  commands.redo();
  EXPECT_EQ(PhObjectExpressions::of(*cube).at("position.x").text, "1");
  cube->setLocked(true);
  EXPECT_NE(PhSetExpressionCommand(cube, "position.y", "1").whyNot(), "");
  commands.clear();
}

TEST_F(PhPropertyExpressionTest, ResettingAComponentTakesItsExpressions) {
  auto *lamp = light(node("Lamp"), 3.0f);
  express(lamp, "intensity", "7");
  PhResetComponentCommand reset(lamp);
  reset.execute();
  EXPECT_TRUE(PhObjectExpressions::of(*lamp).empty());
  reset.undo();
  EXPECT_EQ(PhObjectExpressions::of(*lamp).at("intensity").text, "7");
  EXPECT_FLOAT_EQ(lamp->intensity(), 3.0f);
}

// A canvas keeps what a show changed, but not what an expression did.
TEST_F(PhPropertyExpressionTest, ACanvasGivesTheHandSetValueBackToo) {
  PhSceneComposite canvas;
  auto *layer = canvas.createLayer("Logo");
  auto *other = canvas.createLayer("Other");
  layer->setOpacity(0.8f);
  express(layer, "opacity", "0.25");
  express(layer, "rotation", "@Other.rotation * 2");
  canvas.start();
  other->setRotation(15.0f);
  canvas.update(kStep);
  EXPECT_FLOAT_EQ(layer->opacity(), 0.25f);
  EXPECT_FLOAT_EQ(layer->rotation(), 30.0f);
  EXPECT_FLOAT_EQ(saved(layer)["opacity"].asDouble(), 0.8f);
  canvas.stop();
  EXPECT_FLOAT_EQ(layer->opacity(), 0.8f);
  EXPECT_FLOAT_EQ(layer->rotation(), 0.0f);
  EXPECT_FLOAT_EQ(other->rotation(), 15.0f);
}

TEST_F(PhPropertyExpressionTest, AGraphNodeIsSetBeforeItRuns) {
  PhGraphScene graph;
  auto *slider = add<PhValueNode>(graph);
  slider->setName("Slider");
  slider->setValue(3.0);
  auto *value = add<PhValueNode>(graph);
  value->setName("Twice");
  auto *half = add<PhExpressionNode>(graph);
  half->setExpression("a / 2");
  ASSERT_NE(graph.graph().connect(value->outputs()[0], half->findInput("a")),
            nullptr);
  express(value, "value", "@Slider.value * 2 + time * 0");
  graph.previewExpressions();
  EXPECT_DOUBLE_EQ(resultOf(value, "value"), 6.0);
  graph.start();
  graph.update(kStep);
  EXPECT_DOUBLE_EQ(half->findOutput("out")->value().toReal(), 3.0)
      << "in the very step";
  slider->setValue(5.0);
  graph.update(kStep);
  EXPECT_DOUBLE_EQ(half->findOutput("out")->value().toReal(), 5.0);
  graph.stop();
  EXPECT_DOUBLE_EQ(value->value(), 0.0);

  // On the Expression node itself @ has no meaning: there a value is wired in.
  half->setExpression("@Slider.value");
  EXPECT_FALSE(half->status().message.empty());
  EXPECT_NE(half->findInput("a"), nullptr) << "its pins stay";
}

TEST_F(PhPropertyExpressionTest, ReadsWhatAnotherSceneLastPublished) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto one = std::make_shared<PhScene3d>();
  auto two = std::make_shared<PhSceneComposite>();
  auto *knob = one->createNode("Knob");
  knob->transform().setPosition({0.5f, 0.0f, 0.0f});
  auto *layer = two->createLayer("Logo");
  ASSERT_TRUE(scenes.registerScene("expression-one", one));
  ASSERT_TRUE(scenes.registerScene("expression-two", two));
  auto first = scenes.findRuntimeForSceneId(one->id());
  first->runTaskSync([](PhScene &) {});
  express(layer, "opacity", "@Knob.position.x");
  EXPECT_NE(PhObjectExpressions::of(*layer).at("opacity").text.find(knob->id()),
            std::string::npos);
  two->start();
  two->update(kStep);
  EXPECT_FLOAT_EQ(layer->opacity(), 0.5f) << errorOf(layer, "opacity");
  first->runTaskSync(
      [&](PhScene &) { knob->transform().setPosition({0.25f, 0.0f, 0.0f}); });
  two->update(kStep);
  EXPECT_FLOAT_EQ(layer->opacity(), 0.25f);
  EXPECT_EQ(PhExpressionNames(*layer).shown(
                PhObjectExpressions::of(*layer).at("opacity").text),
            "@Knob.position.x");
  two->stop();
  scenes.unregisterScene("expression-one");
  scenes.unregisterScene("expression-two");
}

TEST_F(PhPropertyExpressionTest, TheSnapshotSaysWhatItComesTo) {
  auto *cube = node("Cube");
  express(cube, "position.x", "1 + 1");
  express(cube, "position.y", "nothing");
  scene.previewExpressions();
  const auto entry = describeSceneObject(*cube);
  ASSERT_EQ(entry.expressions.size(), 2u);
  EXPECT_EQ(entry.expressions[0].key, "position.x");
  EXPECT_DOUBLE_EQ(entry.expressions[0].result.toReal(), 2.0);
  EXPECT_FALSE(entry.expressions[0].driving);
  EXPECT_NE(entry.expressions[1].error, "");
}

// A knob sets a property from when it is first moved, over the range that is
// written; its device runs as long as the scene does.
TEST_F(PhPropertyExpressionTest, AKnobSetsAPropertyOnceItIsMoved) {
  auto knobs = std::make_shared<PhTestKnobs>();
  knobs->setName("Faders");
  PhNode3d *cube = node("Cube");
  cube->transform().setPosition({7.0f, 0.0f, 0.0f});
  express(cube, "position.x", "mix(-10, 10, @Faders.knob1)");
  express(cube, "position.y", "@Faders.wheel");
  EXPECT_FALSE(knobs->isEnabled());

  play();
  EXPECT_TRUE(knobs->isEnabled());
  EXPECT_FLOAT_EQ(xOf(cube), 7.0f) << "it has not moved";
  EXPECT_EQ(errorOf(cube, "position.x"), "");
  EXPECT_EQ(errorOf(cube, "position.y"), "Faders has no control wheel");
  knobs->at["knob1"] = 0.75;
  play();
  EXPECT_FLOAT_EQ(xOf(cube), 5.0f);

  // By its name to a person, and by its id in a file.
  const PhExpressionNames names(*cube);
  const std::string stored = names.stored("@Faders.knob1 * 2");
  EXPECT_EQ(stored, "@[" + knobs->id() + "].knob1 * 2");
  EXPECT_EQ(names.shown(stored), "@Faders.knob1 * 2");

  scene.stop();
  EXPECT_FALSE(knobs->isEnabled());
  EXPECT_FLOAT_EQ(xOf(cube), 7.0f);
}

// What there is stays until the knob is moved, or is where the value is; and
// whoever sets the property after that has it, until the knob takes it again.
TEST_F(PhPropertyExpressionTest, AKnobTakesAPropertyOver) {
  auto knobs = std::make_shared<PhTestKnobs>();
  knobs->setName("Faders");
  knobs->at["knob1"] = 0.2;
  PhNode3d *moved = node("Moved");
  PhNode3d *passed = node("Passed");
  const auto put = [](PhNode3d *at, float x) {
    at->transform().setPosition({x, 0.0f, 0.0f});
  };
  put(moved, 7.0f);
  put(passed, 7.0f);
  express(moved, "position.x", "~> @Faders.knob1 * 10");
  express(passed, "position.x", "|> @Faders.knob1 * 10");
  const PhExpressionNames names(*moved);
  EXPECT_EQ(PhObjectExpressions::of(*moved).at("position.x").text,
            "~> @[" + knobs->id() + "].knob1 * 10");
  EXPECT_EQ(names.shown(PhObjectExpressions::of(*moved).at("position.x").text),
            "~> @Faders.knob1 * 10");
  const auto expectAt = [&](double knob, float movedX, float passedX) {
    knobs->at["knob1"] = knob;
    play(2);
    EXPECT_FLOAT_EQ(xOf(moved), movedX) << "knob at " << knob;
    EXPECT_FLOAT_EQ(xOf(passed), passedX) << "knob at " << knob;
  };
  expectAt(0.2, 7.0f, 7.0f);
  expectAt(0.3, 3.0f, 7.0f);
  expectAt(0.8, 8.0f, 8.0f); // past the 7 in one go
  expectAt(0.5, 5.0f, 5.0f);
  EXPECT_FALSE(PhObjectExpressions::isDriving(*moved, "position.x"))
      << "it is anybody's to set";

  // A snapshot is recalled.
  put(moved, 1.0f);
  put(passed, 1.0f);
  expectAt(0.5, 1.0f, 1.0f);
  expectAt(0.4, 4.0f, 1.0f);
  expectAt(0.1, 1.0f, 1.0f); // there
  expectAt(0.6, 6.0f, 6.0f);

  scene.stop();
  EXPECT_FLOAT_EQ(xOf(moved), 7.0f);
  EXPECT_FLOAT_EQ(xOf(passed), 7.0f);

  // One that nobody has moved since it was switched on says nothing yet: that
  // it does is that it was moved.
  knobs->at.clear();
  play(2);
  EXPECT_FLOAT_EQ(xOf(moved), 7.0f);
  expectAt(0.9, 9.0f, 7.0f);
  EXPECT_EQ(errorOf(moved, "position.x"), "");
}

TEST_F(PhPropertyExpressionTest, HowAFormulaTakesOverIsPartOfItsText) {
  using Takeover = PhObjectExpressions::Takeover;
  EXPECT_EQ(PhObjectExpressions::takeoverOf("time"), Takeover::Jump);
  EXPECT_EQ(PhObjectExpressions::takeoverOf(" ~> time"), Takeover::Moved);
  EXPECT_EQ(PhObjectExpressions::takeoverOf("|>time"), Takeover::Passed);
  EXPECT_EQ(PhObjectExpressions::withTakeover("~> time", Takeover::Passed),
            "|> time");
  EXPECT_EQ(PhObjectExpressions::withTakeover("|> time", Takeover::Jump),
            "time");
  EXPECT_FALSE(PhObjectExpressions::linkedTo("~> time"));
}
