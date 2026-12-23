// Variables Presets: what is in one, how the variables get to it, and mixing
// several.

#include <asset/PhAssetServer.hpp>
#include <core/PhColor.hpp>
#include <graph/nodes/variables/PhGoToPresetNode.hpp>
#include <graph/nodes/variables/PhMorphPresetsNode.hpp>
#include <math/PhVector.hpp>
#include <resource/control/PhVariablesPresetResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <map>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using Preset = PhVariablesPresetResource;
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

PhVariant text(const char *given) { return PhVariant(std::string(given)); }

int countOf(const PhGraphNode *counter) {
  const PhVariant &count = counter->findOutput("count")->value();
  return count.isValid() ? static_cast<int>(count.toReal()) : 0;
}

class PhVariablesPresetTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show = std::make_shared<PhVariablesResource>();
    show->setName("Show");
    show->setVariables({"level (number 0..1) = 0.5", "tint (color) = [0, 0, 0]",
                        "part (text) = intro", "on (bool)"});
  }

  std::shared_ptr<Preset> preset(Members values,
                                 std::vector<std::string> excluded = {}) {
    auto made = std::make_shared<Preset>();
    made->setVariables(PhRef<PhVariablesResource>(show));
    made->setValues(members(std::move(values)));
    made->setExcluded(excluded);
    return made;
  }
  double level() const { return show->value("level").toReal(); }
  std::string part() const { return show->value("part").toString(); }

  template <class Done> static bool within(double seconds, const Done &done) {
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

TEST_F(PhVariablesPresetTest, HasAValueForEachVariableItDoesNotLeaveAlone) {
  const auto dark =
      preset({{"level", 0.1}, {"tint", text("no colour")}}, {"part", "gone"});
  EXPECT_DOUBLE_EQ(dark->value("level").toReal(), 0.1);
  EXPECT_TRUE(dark->value("tint").getAs<PhColor>())
      << "what it cannot be is what it starts with";
  EXPECT_FALSE(dark->value("part").isValid());
  EXPECT_EQ(dark->names(), (std::vector<std::string>{"level", "tint", "on"}));

  // It starts with what the asset says it does, not only its line.
  show->setValues(members({{"on", true}}));
  EXPECT_TRUE(dark->value("on").toBool());
  const auto rows = dark->parameters().getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->size(), 3u);
  EXPECT_TRUE(rows->at(2).getAs<Members>()->at("default").toBool());

  show->setValue("level", 0.9);
  show->setValue("part", text("finale"));
  dark->goTo();
  EXPECT_DOUBLE_EQ(level(), 0.1);
  EXPECT_EQ(part(), "finale") << "left alone";
}

TEST_F(PhVariablesPresetTest, StoresWhatTheVariablesAreNow) {
  const auto look = preset({}, {"part"});
  show->setValue("level", 0.25);
  show->setValue("tint", numbers({1.0, 0.0, 0.5}));
  look->store();
  show->reset();
  EXPECT_DOUBLE_EQ(level(), 0.5);
  EXPECT_FALSE(look->values().getAs<Members>()->contains("part"));

  // As its file has it.
  const PhArchive file =
      PhReflectionArchive::save(look.get(), look->typeInfo());
  Preset read;
  PhReflectionArchive::load(&read, read.typeInfo(), file);
  read.setVariables(PhRef<PhVariablesResource>(show));
  read.goToNow();
  EXPECT_DOUBLE_EQ(level(), 0.25);
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->b, 0.5f);
  EXPECT_EQ(read.excluded(), std::vector<std::string>{"part"});

  EXPECT_THROW(Preset().goTo(), std::invalid_argument);
}

TEST_F(PhVariablesPresetTest, SomeSwitchAsAFadeStartsAndSomeAsItEnds) {
  show->setVariables({"level (number)", "scene (number)", "part (text) = intro",
                      "title (text) = Welcome"});
  show->setSwitchAtStart({"scene"});
  show->setSwitchAtEnd({"part"});
  const auto next = preset({{"level", 1.0},
                            {"scene", 3.0},
                            {"part", text("finale")},
                            {"title", text("Goodbye")}});
  next->goTo(0.2, PhTweenEasing::Linear);
  EXPECT_LT(level(), 1.0);
  EXPECT_DOUBLE_EQ(show->value("scene").toReal(), 3.0);
  EXPECT_EQ(show->value("title").toString(), "Goodbye")
      << "a text is there at once unless it is said to wait";
  EXPECT_EQ(part(), "intro");
  EXPECT_TRUE(show->isFading("part"));
  EXPECT_FALSE(show->isFading("scene"));
  ASSERT_TRUE(within(2.0, [&] { return !show->isFading(); }));
  EXPECT_DOUBLE_EQ(level(), 1.0);
  EXPECT_EQ(part(), "finale");
}

TEST_F(PhVariablesPresetTest, WhatIsTheSameIsNoChange) {
  const auto same = preset({});
  const uint64_t before = show->changesOf("part");
  same->goTo();
  EXPECT_EQ(show->changesOf("part"), before);
  EXPECT_EQ(show->changesOf("tint"), before);
  show->setValue("part", text("finale"));
  EXPECT_GT(show->changesOf("part"), before);
}

TEST_F(PhVariablesPresetTest, AGraphGoesToOne) {
  PhGraphScene scene;
  auto *go = add<PhGoToPresetNode>(scene);
  auto *done = add<PhPulseCountNode>(scene);
  auto *failed = add<PhPulseCountNode>(scene);
  wire(scene, go, "done", done, "in");
  wire(scene, go, "failed", failed, "in");
  const auto pulse = [&] {
    go->findInput("trigger")->receivePulse();
    scene.update(kStep);
  };
  scene.start();
  pulse();
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_NE(go->findOutput("error")->value().toString(), "");

  go->setPreset(PhRef<Preset>(preset({{"level", 1.0}})));
  pulse();
  EXPECT_EQ(countOf(done), 1);
  EXPECT_DOUBLE_EQ(level(), 1.0);
  EXPECT_EQ(go->findOutput("error")->value().toString(), "");

  // A new one on the way takes over, and there is one `done` for both.
  go->setDuration(30.0);
  go->setPreset(PhRef<Preset>(preset({{"level", 0.5}})));
  pulse();
  EXPECT_TRUE(go->needsGraphTick());
  go->setDuration(0.15);
  go->setPreset(PhRef<Preset>(preset({{"level", 0.0}})));
  pulse();
  EXPECT_EQ(countOf(done), 1);
  ASSERT_TRUE(within(2.0, [&] {
    scene.update(kStep);
    return countOf(done) == 2;
  }));
  EXPECT_DOUBLE_EQ(level(), 0.0);
  EXPECT_FALSE(go->needsGraphTick());
  scene.stop();
  EXPECT_DOUBLE_EQ(level(), 0.5);
}

TEST_F(PhVariablesPresetTest, MixesByTheirShares) {
  const auto a = preset({{"level", 0.0}, {"tint", numbers({1.0, 0.0, 0.0})}});
  const auto b = preset({{"level", 1.0},
                         {"tint", numbers({0.0, 0.0, 1.0})},
                         {"part", text("finale")}});
  Preset::mix({{a, 3.0}, {b, 1.0}});
  EXPECT_DOUBLE_EQ(level(), 0.25);
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->r, 0.75f);
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->b, 0.25f);
  EXPECT_EQ(part(), "intro") << "of the one there is most of";
  Preset::mix({{a, 1.0}, {b, 3.0}});
  EXPECT_EQ(part(), "finale");

  // One that leaves a variable alone has no say in it.
  Preset::mix({{preset({}, {"level"}), 5.0}, {b, 1.0}});
  EXPECT_DOUBLE_EQ(level(), 1.0);
  // Nothing of any of them, and none at all.
  show->setValue("level", 0.4);
  Preset::mix({{a, 0.0}, {b, -1.0}, {nullptr, 1.0}});
  EXPECT_DOUBLE_EQ(level(), 0.4);

  show->setSwitchAtStart({"level"});
  Preset::mix({{a, 1.0}, {b, 3.0}});
  EXPECT_DOUBLE_EQ(level(), 1.0) << "one that switches does not mix";
}

TEST_F(PhVariablesPresetTest, MorphsByWhereThePresetsAre) {
  PhGraphScene scene;
  auto *morph = add<PhMorphPresetsNode>(scene);
  morph->setPresets({preset({{"level", 0.0}}), preset({{"level", 1.0}})});
  auto *position = morph->findInput("position");
  ASSERT_TRUE(position);
  const auto at = [&](float x, float y) {
    position->setValue(PhVariant(std::make_shared<PhVector2f>(x, y)));
    scene.update(kStep);
    return level();
  };
  scene.start();
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(level(), 0.5) << "nobody has said where yet";
  EXPECT_NEAR(at(0.25f, 0.0f), 0.25, 1e-6) << "in a row, unless placed";
  EXPECT_NEAR(at(0.25f, 9.0f), 0.25, 1e-6);
  EXPECT_NEAR(at(7.0f, 0.0f), 1.0, 1e-6) << "past the last of them";

  // Between its changes the variables are anybody's.
  show->setValue("level", 0.7);
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(level(), 0.7);

  // One in each corner.
  morph->setPresets({preset({{"level", 0.0}}), preset({{"level", 1.0}}),
                     preset({{"level", 1.0}}), preset({{"level", 0.0}})});
  morph->setPositions(
      {PhVector2f(0, 0), PhVector2f(1, 0), PhVector2f(0, 1), PhVector2f(1, 1)});
  EXPECT_EQ(morph->findInput("position"), position) << "the pin stays";
  EXPECT_NEAR(at(0.0f, 0.0f), 0.0, 1e-6);
  EXPECT_NEAR(at(1.0f, 0.0f), 1.0, 1e-6);
  EXPECT_NEAR(at(0.5f, 0.0f), 0.5, 1e-6);
  EXPECT_NEAR(at(0.5f, 0.5f), 0.5, 1e-6);
  // Two in one place share it.
  morph->setPositions(std::vector<PhVector2f>(4, PhVector2f(2, 2)));
  EXPECT_NEAR(at(0.0f, 0.0f), 0.5, 1e-6);
  scene.stop();
}

TEST_F(PhVariablesPresetTest, MorphsByAWeightForEach) {
  PhGraphScene scene;
  auto *morph = add<PhMorphPresetsNode>(scene);
  morph->setPresets({preset({{"level", 0.0}}), preset({{"level", 1.0}})});
  morph->setMode(PhPresetMorphMode::Weights);
  EXPECT_FALSE(morph->findInput("position"));
  ASSERT_TRUE(morph->findInput("weight2"));
  EXPECT_FALSE(morph->findInput("weight3"));
  scene.start();
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(level(), 0.5) << "none of either";
  morph->findInput("weight1")->setValue(1.0);
  morph->findInput("weight2")->setValue(3.0);
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(level(), 0.75);
  scene.stop();
}

// As a project is opened again: the presets are found by their ids, and the
// morph has its places and pins.
TEST_F(PhVariablesPresetTest, AMorphIsReadWithItsPresetsAndPins) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const auto make = [&](const char *type, const std::string &path) {
    EXPECT_TRUE(assets.createAsset(type, path));
    return assets.openAsset(path);
  };
  show = std::dynamic_pointer_cast<PhVariablesResource>(
      make("VariablesResource", "assets://Show.asset"));
  ASSERT_TRUE(show);
  show->setVariables({"level (number)"});
  std::vector<std::shared_ptr<Preset>> looks;
  for (const char *path : {"assets://A.asset", "assets://B.asset"}) {
    looks.push_back(std::dynamic_pointer_cast<Preset>(
        make("VariablesPresetResource", path)));
    ASSERT_TRUE(looks.back());
    looks.back()->setVariables(PhRef<PhVariablesResource>(show));
    looks.back()->setValues(
        members({{"level", static_cast<double>(looks.size())}}));
  }
  assets.saveAssets();

  const PhArchiveRefResolver refs = PhAssetServer::referenceResolver();
  PhMorphPresetsNode node;
  node.setPresets(looks);
  node.setMode(PhPresetMorphMode::Weights);
  node.setPositions({PhVector2f(1, 2), PhVector2f(3, 4)});
  const PhArchive file =
      PhReflectionArchive::save(&node, node.typeInfo(), &refs);
  PhMorphPresetsNode read;
  PhReflectionArchive::load(&read, read.typeInfo(), file, &refs);
  EXPECT_EQ(read.presets(), looks);
  ASSERT_EQ(read.positions().size(), 2u);
  EXPECT_FLOAT_EQ(read.positions()[1].y(), 4.0f);
  EXPECT_TRUE(read.findInput("weight2"));

  const PhArchive preset =
      PhReflectionArchive::save(looks[1].get(), looks[1]->typeInfo(), &refs);
  Preset again;
  PhReflectionArchive::load(&again, again.typeInfo(), preset, &refs);
  EXPECT_EQ(again.variables().shared(), show);
  EXPECT_DOUBLE_EQ(again.value("level").toReal(), 2.0);
}
