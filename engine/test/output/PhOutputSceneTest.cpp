#include "PhOutputScene.hpp"
#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhObjectPreset.hpp"
#include "PhOutputBindings.hpp"
#include "PhOutputServer.hpp"
#include "PhScene2d.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhScreenComponent2d.hpp"
#include "PhSettingsServer.hpp"
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>

// An output scene is the venue: which screens exist and where each one goes.
// It is a 2D scene so that placing, cropping, warping and blending are the
// editors that already exist -- and a separate type so that only these scenes
// produce outputs and only they offer output components.
//
// A stub target keeps this headless: the question is which outputs exist and
// with what parameters, not what they look like.
namespace {

struct StubState {
  int openCount = 0;
  PhOutputTargetParams params;
};

StubState *gStub = nullptr;

class StubTarget : public PhOutputTarget {
public:
  explicit StubTarget(const PhOutputTargetParams &params) : _params(params) {}

  bool open() override {
    if (gStub) {
      gStub->openCount++;
      gStub->params = _params;
    }
    return true;
  }
  void close() override {}
  void present(PhLayerCompositor &,
               const std::vector<PhCompositeLayer> &) override {}
  std::string describe() const override { return "Stub"; }

private:
  PhOutputTargetParams _params;
};

constexpr const char *kVenue = "output/venue.scene";
constexpr const char *kRehearsal = "output/rehearsal.scene";
constexpr const char *kContent = "scenes/show.scene";

class PhOutputSceneTest : public ::testing::Test {
protected:
  static bool _engineReady;
  PhOutputServer *_outputs = nullptr;
  PhSceneServer *_scenes = nullptr;
  PhOutputBindings *_bindings = nullptr;
  StubState _stub;
  std::vector<std::string> _opened;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
    _scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
    _bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_NE(_outputs, nullptr);
    ASSERT_NE(_scenes, nullptr);
    ASSERT_NE(_bindings, nullptr);

    gStub = &_stub;
    _outputs->registerTargetType({"stub", "Stub Target", false},
                                 [](const PhOutputTargetParams &params) {
                                   return std::make_unique<StubTarget>(params);
                                 });
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
    _outputs->clear();
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _outputs->clear();
    for (const auto &path : _opened)
      _scenes->unregisterScene(path);
    _opened.clear();
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
    _outputs->unregisterTargetType("stub");
    gStub = nullptr;
  }

  std::shared_ptr<PhOutputScene> openOutputScene(const std::string &path) {
    auto scene = std::make_shared<PhOutputScene>();
    EXPECT_TRUE(_scenes->registerScene(path, scene));
    _opened.push_back(path);
    return scene;
  }

  void closeScene(const std::string &path) {
    _scenes->unregisterScene(path);
    std::erase(_opened, path);
  }

  // One target surface.
  std::string addScreen(PhScene2d &scene, const std::string &name,
                        const std::string &targetName = {}) {
    auto *node = new PhNode2d(name);
    scene.getRootNode()->addChild(node);
    node->setSize({1920.0f, 1080.0f});
    auto screen = std::make_shared<PhScreenComponent2d>();
    screen->setTargetType("stub");
    screen->setTargetName(targetName);
    node->addComponent(std::move(screen));
    return node->getId();
  }

  // The server reads the runtime's published directory, so the scene has to
  // have been stepped once before it can see anything.
  void publish(const std::string &path) {
    auto runtime = _scenes->getRuntimeForSceneId(_scenes->getSceneId(path));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
  }
};

bool PhOutputSceneTest::_engineReady = false;

} // namespace

// The premise: an output scene with a screen in it produces an output. Nothing
// names it, nothing is written back to settings -- opening it is the whole act.
TEST_F(PhOutputSceneTest, AScreenInAnOpenOutputSceneBecomesAnOutput) {
  auto venue = openOutputScene(kVenue);
  addScreen(*venue, "Projector L");
  publish(kVenue);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
  EXPECT_EQ(_stub.params.title, "Projector L");
}

// The separation the type buys. A content scene can hold canvases all day and
// none of them light up a projector -- which is the whole reason the venue and
// the programme are different documents.
TEST_F(PhOutputSceneTest, AnOrdinary2dSceneNeverProducesOutputs) {
  auto content = std::make_shared<PhScene2d>();
  ASSERT_TRUE(_scenes->registerScene(kContent, content));
  _opened.push_back(kContent);
  addScreen(*content, "Not An Output");
  publish(kContent);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0);
}

// Several venue profiles can live in one project, and more than one can be
// open. Which is live is not a setting -- it is which one you opened.
TEST_F(PhOutputSceneTest, ProfilesAreLiveWhileTheyAreOpen) {
  auto venue = openOutputScene(kVenue);
  addScreen(*venue, "Main");
  publish(kVenue);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  auto rehearsal = openOutputScene(kRehearsal);
  addScreen(*rehearsal, "Desk");
  publish(kRehearsal);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u) << "both profiles are open";

  closeScene(kVenue);
  venue.reset();
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "closing one retires only its own";
}

// Sync runs whenever anything changes, so it has to be idempotent -- otherwise
// every scene opening or closing anywhere opens another window.
TEST_F(PhOutputSceneTest, RepeatedSyncKeepsOneOutput) {
  auto venue = openOutputScene(kVenue);
  addScreen(*venue, "Main");
  publish(kVenue);

  _outputs->syncOutputs();
  _outputs->syncOutputs();
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
}

// Two screens naming the same target share one instance -- one stream, two
// layers -- instead of opening it twice.
TEST_F(PhOutputSceneTest, ScreensNamingOneTargetShareIt) {
  auto venue = openOutputScene(kVenue);
  addScreen(*venue, "Left", "Program");
  addScreen(*venue, "Right", "Program");
  publish(kVenue);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 1) << "one target, two layers";
}

// Opening a profile to look at it must not have to light up the real
// projectors, so the master switch closes the targets rather than freezing the
// last frame in them -- "off" should not still look like a running show.
TEST_F(PhOutputSceneTest, TheMasterSwitchTakesEverythingDown) {
  auto venue = openOutputScene(kVenue);
  addScreen(*venue, "Main");
  publish(kVenue);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  _bindings->outputEnabled = false;
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);

  _bindings->outputEnabled = true;
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "and comes back";
}

// Output components are Component2d, so without a filter they would be offered
// in every content scene -- where adding one does nothing, which is the worst
// kind of nothing a menu can do.
TEST_F(PhOutputSceneTest, OutputComponentsAreOfferedOnlyInOutputScenes) {
  auto has = [](PhSceneKind kind, const char *id) {
    const auto presets = PhObjectPresetRegistry::presets(kind);
    return std::any_of(presets.begin(), presets.end(),
                       [&](const PhObjectPreset &p) { return p.id == id; });
  };

  EXPECT_TRUE(has(PhSceneKind::Output, "ScreenComponent2d"));
  EXPECT_TRUE(has(PhSceneKind::Output, "OutputSourceComponent2d"));
  EXPECT_TRUE(has(PhSceneKind::Output, "EdgeBlendComponent2d"));

  EXPECT_FALSE(has(PhSceneKind::Scene2d, "ScreenComponent2d"));
  EXPECT_FALSE(has(PhSceneKind::Scene2d, "OutputSourceComponent2d"));
  EXPECT_FALSE(has(PhSceneKind::Scene2d, "EdgeBlendComponent2d"));

  // The shared 2D tools stay available on both sides: a screen still needs a
  // renderer, and warping a projected surface is the point.
  EXPECT_TRUE(has(PhSceneKind::Output, "RendererComponent2d"));
  EXPECT_TRUE(has(PhSceneKind::Scene2d, "RendererComponent2d"));
}

// A stored SDL_DisplayID is only valid for the run that wrote it. When the ids
// have been renumbered, the screen's name is what still identifies it.
TEST_F(PhOutputSceneTest, BindingFollowsTheDisplayNameWhenIdsChange) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to bind to";

  auto venue = openOutputScene(kVenue);
  const std::string screenId = addScreen(*venue, "Main");
  publish(kVenue);

  const PhDisplayInfo &target = displays.back();
  PhOutputBinding binding;
  binding.output = screenId;
  // The id a previous run wrote, which now belongs to nothing.
  binding.display = 9999;
  binding.displayName = target.name;
  _bindings->bindings.push_back(binding);

  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.params.display, target.id)
      << "a stale id must not silently mean the primary screen";
}
