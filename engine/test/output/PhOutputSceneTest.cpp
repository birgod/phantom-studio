#include "PhCanvasComponent2d.hpp"
#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhOutputBindings.hpp"
#include "PhOutputComponent2d.hpp"
#include "PhOutputServer.hpp"
#include "PhScene2d.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>

// An output is a node in an ordinary 2D scene, beside the canvases it shows.
// Keeping them in one scene is what makes the routing visible: the canvas being
// drawn and the output showing it are in the same picture. These pin the part
// that is not just 2D -- that an output node becomes a real target, and that a
// plain canvas never does.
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

constexpr const char *kShow = "scenes/show.scene";
constexpr const char *kOther = "scenes/other.scene";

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

  std::shared_ptr<PhScene2d> openScene(const std::string &path) {
    auto scene = std::make_shared<PhScene2d>();
    EXPECT_TRUE(_scenes->registerScene(path, scene));
    _opened.push_back(path);
    return scene;
  }

  void closeScene(const std::string &path) {
    _scenes->unregisterScene(path);
    std::erase(_opened, path);
  }

  PhNode2d *addCanvas(PhScene2d &scene, const std::string &name) {
    auto *node = new PhNode2d(name);
    scene.getRootNode()->addChild(node);
    node->setSize({1920.0f, 1080.0f});
    node->addComponent(std::make_shared<PhCanvasComponent2d>());
    return node;
  }

  PhOutputComponent2d *addOutput(PhScene2d &scene, const std::string &name,
                                 const std::string &targetName = {}) {
    auto *node = new PhNode2d(name);
    scene.getRootNode()->addChild(node);
    node->setSize({1280.0f, 800.0f});
    auto output = std::make_shared<PhOutputComponent2d>();
    output->setTargetType("stub");
    output->setTargetName(targetName);
    // Switched on explicitly: an output arrives off, because adding one is the
    // first act of rigging it and nothing should reach a wall before it has
    // been pointed anywhere. Every test that wants a live target says so.
    output->setOutputEnabled(true);
    auto *raw = output.get();
    node->addComponent(std::move(output));
    return raw;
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

// The premise: an output node in an open 2D scene is a target. Nothing names
// it, nothing is written back to settings -- putting it there is the whole act.
TEST_F(PhOutputSceneTest, AnOutputNodeBecomesATarget) {
  auto scene = openScene(kShow);
  addCanvas(*scene, "Main");
  addOutput(*scene, "Projector L");
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
  EXPECT_EQ(_stub.params.title, "Projector L");
}

// A new output sends nothing until someone says so.
TEST_F(PhOutputSceneTest, ANewOutputSendsNothingUntilSwitchedOn) {
  auto scene = openScene(kShow);
  auto *node = new PhNode2d("Projector L");
  scene->getRootNode()->addChild(node);
  auto output = std::make_shared<PhOutputComponent2d>();
  output->setTargetType("stub");
  auto *raw = output.get();
  node->addComponent(std::move(output));
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0) << "adding an output opened a target";

  raw->setOutputEnabled(true);
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
}

// A canvas is content, not a destination. The two being separate concepts is
// what keeps the resolution the artwork was drawn at independent of whatever
// the device happens to run at.
TEST_F(PhOutputSceneTest, APlainCanvasIsNotAnOutput) {
  auto scene = openScene(kShow);
  addCanvas(*scene, "Main");
  addCanvas(*scene, "Second");
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0);
}

// Rigging an output should not require lighting up a projector: switched off,
// the surface still draws so it can be laid out, but nothing is sent.
TEST_F(PhOutputSceneTest, ADisabledOutputDrawsButDoesNotSend) {
  auto scene = openScene(kShow);
  auto *output = addOutput(*scene, "Projector L");
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  output->setOutputEnabled(false);
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);

  output->setOutputEnabled(true);
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "and comes back";
}

// Outputs live wherever their scene does, so several scenes can each carry
// their own and be live at once. Closing one retires only its own.
TEST_F(PhOutputSceneTest, EachOpenSceneCarriesItsOwnOutputs) {
  auto show = openScene(kShow);
  addOutput(*show, "Main");
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  auto other = openScene(kOther);
  addOutput(*other, "Desk");
  publish(kOther);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u);

  closeScene(kShow);
  show.reset();
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
}

// Sync runs whenever anything changes, so it has to be idempotent -- otherwise
// every scene opening or closing anywhere opens another window.
TEST_F(PhOutputSceneTest, RepeatedSyncKeepsOneOutput) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Main");
  publish(kShow);

  _outputs->syncOutputs();
  _outputs->syncOutputs();
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
}

// Two outputs naming the same target share one instance -- one stream, two
// layers -- instead of opening it twice.
TEST_F(PhOutputSceneTest, OutputsNamingOneTargetShareIt) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Left", "Program");
  addOutput(*scene, "Right", "Program");
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 1) << "one target, two layers";
}

// An output shows other canvases, so it has to be drawn after them. Getting
// this backwards costs a frame of lag that only shows once something moves.
TEST_F(PhOutputSceneTest, OutputsAreDrawnAfterTheCanvasesTheyShow) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Projector L"); // added first, on purpose
  addCanvas(*scene, "Main");

  const auto canvases = scene->getCanvases();
  ASSERT_EQ(canvases.size(), 2u);
  EXPECT_EQ(canvases.front()->getName(), "Main");
  EXPECT_EQ(canvases.back()->getName(), "Projector L");
}

// The master switch takes everything down rather than freezing the last frame
// in the windows -- "off" should not still look like a running show.
TEST_F(PhOutputSceneTest, TheMasterSwitchTakesEverythingDown) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Main");
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  _bindings->outputEnabled = false;
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);

  _bindings->outputEnabled = true;
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
}

// A stored SDL_DisplayID is only valid for the run that wrote it. When the ids
// have been renumbered, the screen's name is what still identifies it.
TEST_F(PhOutputSceneTest, BindingFollowsTheDisplayNameWhenIdsChange) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to bind to";

  auto scene = openScene(kShow);
  auto *output = addOutput(*scene, "Main");
  const std::string nodeId = output->getNode()->getId();
  publish(kShow);

  const PhDisplayInfo &target = displays.back();
  PhOutputBinding binding;
  binding.output = nodeId;
  // The id a previous run wrote, which now belongs to nothing.
  binding.display = 9999;
  binding.displayName = target.name;
  _bindings->bindings.push_back(binding);

  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.params.display, target.id)
      << "a stale id must not silently mean the primary screen";
}
