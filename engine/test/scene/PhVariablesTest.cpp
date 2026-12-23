// Variables: values all scenes share, what of them is saved, and who reads and
// sets them.

#include <asset/PhAssetServer.hpp>
#include <command/property/PhSetExpressionCommand.hpp>
#include <core/PhColor.hpp>
#include <expression/PhExpressionNames.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/nodes/variables/PhGetVariableNode.hpp>
#include <graph/nodes/variables/PhSetVariableNode.hpp>
#include <math/PhVector.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <map>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
constexpr double kStep = 1.0 / 60.0;

PhVariant members(Members values) {
  return PhVariant(std::make_shared<Members>(std::move(values)));
}

PhVariant numbers(std::vector<double> given) {
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const double number : given)
    list->emplace_back(number);
  return PhVariant(std::move(list));
}

PhArchive saved(PhObject *object) {
  return PhReflectionArchive::save(object, object->typeInfo());
}

int countOf(const PhGraphNode *counter) {
  const PhVariant &count = counter->findOutput("count")->value();
  return count.isValid() ? static_cast<int>(count.toReal()) : 0;
}

class PhVariablesTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show = std::make_shared<PhVariablesResource>();
    show->setName("Show");
    show->setVariables({"level (number 0..1) = 0.5: of everything",
                        "tint (color) = [1, 0.5, 0.25]", "at (vec2) = [3, 4]",
                        "on (bool)", "part (text) = intro", "go (pulse)"});
  }
  double level() const { return show->value("level").toReal(); }

  template <class Done> bool within(double seconds, const Done &done) {
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::duration<double>(seconds);
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
  }

  std::shared_ptr<PhVariablesResource> show;
};

} // namespace

TEST_F(PhVariablesTest, ALineDeclaresOne) {
  EXPECT_DOUBLE_EQ(level(), 0.5);
  const auto tint = show->value("tint").getAs<PhColor>();
  ASSERT_TRUE(tint);
  EXPECT_FLOAT_EQ(tint->g, 0.5f);
  EXPECT_FLOAT_EQ(tint->a, 1.0f) << "of three numbers";
  const auto at = show->value("at").getAs<PhVector2f>();
  ASSERT_TRUE(at);
  EXPECT_FLOAT_EQ(at->y(), 4.0f);
  EXPECT_FALSE(show->value("on").toBool());
  EXPECT_EQ(show->value("part").toString(), "intro");
  EXPECT_EQ(show->typeOf("part"), "string");
  EXPECT_FALSE(show->has("go")) << "a pulse is no value";
  EXPECT_FALSE(show->value("gone").isValid());
  EXPECT_EQ(show->variableOptions(), "level\ntint\nat\non\npart\n");
}

TEST_F(PhVariablesTest, IsWhatItWasSetToAndNothingElse) {
  show->setValue("level", 0.25);
  EXPECT_DOUBLE_EQ(level(), 0.25);
  show->setValue("level", 7.0);
  EXPECT_DOUBLE_EQ(level(), 1.0) << "in its range";
  show->setValue("part", 3.0);
  EXPECT_EQ(show->value("part").toString(), "3");
  show->setValue("on", PhVariant(std::string("true")));
  EXPECT_TRUE(show->value("on").toBool());
  show->setValue("tint", numbers({0.0, 1.0, 0.0, 0.5}));
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->a, 0.5f);

  EXPECT_THROW(show->setValue("gone", 1.0), std::invalid_argument);
  EXPECT_THROW(show->setValue("level", PhVariant(std::string("loud"))),
               std::invalid_argument);
  EXPECT_THROW(show->setValue("at", 1.0), std::invalid_argument);
  EXPECT_DOUBLE_EQ(level(), 1.0);

  show->setValue("level", {});
  EXPECT_DOUBLE_EQ(level(), 0.5) << "what it starts with";
}

TEST_F(PhVariablesTest, OnlyWhatTheyStartWithIsSaved) {
  show->setValues(members({{"level", 0.75}, {"at", numbers({5.0, 6.0})}}));
  EXPECT_DOUBLE_EQ(level(), 0.75);
  const PhArchive before = saved(show.get());
  show->setValue("level", 0.1);
  show->setCurrent(members({{"part", PhVariant(std::string("finale"))}}));
  EXPECT_DOUBLE_EQ(level(), 0.1) << "one that is not named stays";
  EXPECT_EQ(saved(show.get()).dump(PhArchive::Format::TOML),
            before.dump(PhArchive::Format::TOML));

  PhVariablesResource read;
  PhReflectionArchive::load(&read, read.typeInfo(), before);
  EXPECT_DOUBLE_EQ(read.value("level").toReal(), 0.75);
  EXPECT_FLOAT_EQ(read.value("at").getAs<PhVector2f>()->x(), 5.0f);
  EXPECT_EQ(read.value("part").toString(), "intro");
}

TEST_F(PhVariablesTest, TheLastSceneToStopPutsThemBack) {
  auto kept = std::make_shared<PhVariablesResource>();
  kept->setVariables({"level (number)"});
  kept->setResetWhenStopped(false);
  EXPECT_FALSE(show->isLive());
  PhGraphScene a;
  PhGraphScene b;
  a.start();
  EXPECT_TRUE(show->isLive());
  b.start();
  show->setValue("level", 0.9);
  kept->setValue("level", 9.0);
  a.stop();
  EXPECT_DOUBLE_EQ(level(), 0.9) << "the other goes on";
  b.pause();
  EXPECT_DOUBLE_EQ(level(), 0.9);
  b.stop();
  EXPECT_DOUBLE_EQ(level(), 0.5);
  EXPECT_FALSE(show->isLive());
  EXPECT_DOUBLE_EQ(kept->value("level").toReal(), 9.0);
}

TEST_F(PhVariablesTest, GetsThereInTime) {
  show->setValue("level", 0.0);
  show->fadeTo("level", 1.0, 0.2, PhTweenEasing::Linear);
  EXPECT_TRUE(show->isFading("level"));
  EXPECT_FALSE(show->isFading("tint"));
  double last = 0.0;
  bool between = false;
  ASSERT_TRUE(within(2.0, [&] {
    const double now = level();
    EXPECT_GE(now, last);
    between = between || (now > 0.0 && now < 1.0);
    last = now;
    return now == 1.0;
  }));
  EXPECT_TRUE(between);
  EXPECT_FALSE(show->isFading());

  // One set meanwhile is where it was set.
  show->fadeTo("level", 0.0, 10.0);
  show->setValue("level", 0.3);
  EXPECT_FALSE(show->isFading());
  EXPECT_DOUBLE_EQ(level(), 0.3);
  // Nothing lies between two texts.
  show->fadeTo("part", PhVariant(std::string("finale")), 10.0);
  EXPECT_EQ(show->value("part").toString(), "finale");
  EXPECT_FALSE(show->isFading());
}

TEST_F(PhVariablesTest, AGraphSetsWhatAnotherReads) {
  PhGraphScene one;
  auto *set = add<PhSetVariableNode>(one);
  auto *done = add<PhPulseCountNode>(one);
  auto *failed = add<PhPulseCountNode>(one);
  wire(one, set, "done", done, "in");
  wire(one, set, "failed", failed, "in");
  set->setVariables(PhRef<PhVariablesResource>(show));
  set->setVariable("level");
  EXPECT_EQ(set->findInput("value")->dataType(), "number");
  PhGraphScene other;
  auto *get = add<PhGetVariableNode>(other);
  get->setVariables(PhRef<PhVariablesResource>(show));
  get->setVariable("level");
  EXPECT_EQ(get->variableOptions(), show->variableOptions());
  EXPECT_EQ(get->findOutput("value")->dataType(), "number");
  const auto read = [&] {
    other.update(kStep);
    return get->findOutput("value")->value().toReal();
  };
  const auto pulse = [&] {
    set->findInput("trigger")->receivePulse();
    one.update(kStep);
  };

  one.start();
  other.start();
  EXPECT_DOUBLE_EQ(read(), 0.5);
  const uint64_t revision = get->findOutput("value")->revision();
  read();
  EXPECT_EQ(get->findOutput("value")->revision(), revision)
      << "what is the same is not sent again";
  set->findInput("value")->setValue(0.75);
  one.update(kStep);
  EXPECT_DOUBLE_EQ(read(), 0.5) << "not before it is triggered";
  pulse();
  EXPECT_DOUBLE_EQ(read(), 0.75);
  EXPECT_EQ(countOf(done), 1);

  // Over a time, `done` is when it is there.
  set->setDuration(0.15);
  set->findInput("value")->setValue(0.0);
  pulse();
  EXPECT_EQ(countOf(done), 1);
  EXPECT_TRUE(set->needsGraphTick());
  ASSERT_TRUE(within(2.0, [&] {
    one.update(kStep);
    return countOf(done) == 2;
  }));
  EXPECT_DOUBLE_EQ(read(), 0.0);

  set->findInput("value")->setValue(PhVariant(std::string("loud")));
  pulse();
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_NE(set->findOutput("error")->value().toString().find("level"),
            std::string::npos);
  EXPECT_EQ(countOf(done), 2);
  get->setVariable("gone");
  read();
  EXPECT_EQ(get->status().severity, PhSeverity::Error);
  one.stop();
  other.stop();
}

TEST_F(PhVariablesTest, AnExpressionReadsOneByTheAssetsName) {
  PhScene3d scene;
  auto *node = scene.createNode("Lamp");
  const auto x = [&] { return node->transform().position().x(); };
  PhSetExpressionCommand(node, "position.x", "@Show.level * 10").execute();
  const auto &entries = PhObjectExpressions::of(*node);
  EXPECT_NE(entries.at("position.x").text.find("@[" + show->id() + "]"),
            std::string::npos)
      << "by its id, so that it may be renamed";
  show->setName("Evening Show");
  EXPECT_EQ(PhExpressionNames(*node).shown(entries.at("position.x").text),
            "@\"Evening Show\".level * 10");

  scene.start();
  scene.update(kStep);
  EXPECT_FLOAT_EQ(x(), 5.0f);
  show->setValue("level", 0.8);
  scene.update(kStep);
  EXPECT_FLOAT_EQ(x(), 8.0f);
  // Gone from the asset it has no answer, and says so.
  show->setVariables({"other (number)"});
  scene.update(kStep);
  EXPECT_NE(entries.at("position.x").error, "");
  scene.stop();
  EXPECT_FLOAT_EQ(x(), 0.0f);

  // An object of that name comes first.
  scene.createNode("Evening Show");
  std::string error;
  const PhExpression text("@\"Evening Show\".position");
  EXPECT_NE(PhExpressionNames(*node).find(text.references()[0], error),
            show->id());
}

TEST_F(PhVariablesTest, APropertyLinkedToOneFollowsIt) {
  PhScene3d scene;
  auto *node = scene.createNode("Lamp");
  const auto x = [&] { return node->transform().position().x(); };
  PhSetExpressionCommand(node, "position.x", "<-> @Show.level").execute();
  scene.previewExpressions();
  EXPECT_FLOAT_EQ(x(), 0.5f) << "while nothing plays, too";
  EXPECT_FALSE(scene.settleLinks(true)) << "nothing has changed";
  show->setValues(members({{"level", 0.25}}));
  EXPECT_TRUE(scene.settleLinks(true));
  EXPECT_FLOAT_EQ(x(), 0.25f);

  node->transform().setPosition({9.0f, 0.0f, 0.0f});
  scene.previewExpressions();
  EXPECT_FLOAT_EQ(x(), 0.25f) << "the variable is not set from here";
  EXPECT_DOUBLE_EQ(level(), 0.25);

  // Over by the time it is looked at again, a fade is followed to its end.
  show->fadeTo("level", 1.0, 0.05);
  EXPECT_TRUE(scene.settleLinks(true));
  EXPECT_LT(x(), 1.0f);
  ASSERT_TRUE(within(2.0, [&] { return !show->isFading(); }));
  EXPECT_TRUE(scene.settleLinks(true));
  EXPECT_FLOAT_EQ(x(), 1.0f);
  EXPECT_FALSE(scene.settleLinks(true));
}

// As the editor makes one, and as a project is opened again.
TEST_F(PhVariablesTest, IsAnAssetThatPlayingDoesNotChange) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const std::string path = "assets://Evening.asset";
  ASSERT_TRUE(assets.createAsset("VariablesResource", path));
  const std::string id = assets.findByPath(path)->id;
  const auto made =
      std::dynamic_pointer_cast<PhVariablesResource>(assets.openAsset(path));
  ASSERT_TRUE(made);
  EXPECT_EQ(PhVariablesResource::find(id), made) << "found from any scene";
  made->setVariables({"level (number) = 1"});
  made->setValues(members({{"level", 2.0}}));
  EXPECT_TRUE(assets.isAssetModified(path));
  assets.saveAssets();
  EXPECT_FALSE(assets.isAssetModified(path));

  PhGraphScene scene;
  scene.start();
  made->setValue("level", 3.0);
  EXPECT_FALSE(assets.isAssetModified(path));
  // By name, as a script, an assistant and Call Method do.
  made->invoke("fadeTo", {PhVariant(std::string("level")), 4.0, 0.0});
  EXPECT_DOUBLE_EQ(made->value("level").toReal(), 4.0);
  scene.stop();
  EXPECT_DOUBLE_EQ(made->value("level").toReal(), 2.0);
}
