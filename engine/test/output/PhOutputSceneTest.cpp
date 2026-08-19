#include "PhCanvasComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhOutputBindings.hpp"
#include "PhOutputComponent2d.hpp"
#include "PhOutputResource.hpp"
#include "PhOutputServer.hpp"
#include "PhOutputTarget.hpp"
#include "PhResourceServer.hpp"
#include "PhScene2d.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>

// An output is a node in an ordinary 2D scene, beside the canvases it shows,
// and it points at a device the way a media player points at a movie. Keeping
// the routing in one scene is what makes it visible: the canvas being drawn and
// the output showing it are in the same picture.
//
// These pin the part that is not just 2D -- that an output node pointed at a
// device becomes a real target, that a plain canvas never does, and that the
// device asset is what decides which target is "the same one".
//
// A stub device keeps this headless: the question is which targets exist and
// what they were built from, not what they look like.
namespace {

struct StubState {
  int openCount = 0;
  int closeCount = 0;
  PhOutputBinding binding;
};

StubState *gStub = nullptr;

class StubTarget : public PhOutputTarget {
public:
  explicit StubTarget(const PhOutputBinding &binding) : _binding(binding) {}

  bool open() override {
    if (gStub) {
      gStub->openCount++;
      gStub->binding = _binding;
    }
    return true;
  }
  void close() override {
    if (gStub)
      gStub->closeCount++;
  }
  void present(PhLayerCompositor &,
               const std::vector<PhCompositeLayer> &) override {}
  std::string describe() const override { return "Stub"; }

private:
  PhOutputBinding _binding;
};

class StubOutputResource : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override {
    return std::make_unique<StubTarget>(binding);
  }

  bool occupiesDisplay() const override { return _occupiesDisplay; }
  void setOccupiesDisplay(bool value) { _occupiesDisplay = value; }

  // Which screen it takes. A stub answers with a number directly; a real device
  // names a screen and resolves it (see PhWindowOutputResourceTest).
  uint32_t occupiedDisplay() const override { return _display; }
  void setOccupiedDisplay(uint32_t display) { _display = display; }

  PhVector2i defaultResolution() const override { return {800, 600}; }

  // Stands in for any authored device property: editing one has to rebuild the
  // target, because a target built from stale values describes a device the
  // project is no longer asking for.
  void setChannel(int channel) {
    _channel = channel;
    invalidateTarget();
  }
  int channel() const { return _channel; }

private:
  bool _occupiesDisplay = false;
  uint32_t _display = 0;
  int _channel = 0;
};

constexpr const char *kShow = "scenes/show.scene";
constexpr const char *kOther = "scenes/other.scene";

class PhOutputSceneTest : public ::testing::Test {
protected:
  static bool _engineReady;
  PhOutputServer *_outputs = nullptr;
  PhSceneServer *_scenes = nullptr;
  PhResourceServer *_resources = nullptr;
  PhOutputBindings *_bindings = nullptr;
  StubState _stub;
  std::vector<std::string> _opened;
  std::vector<std::string> _devices;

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
    _resources = PhEngine::getInstance().getSubsystem<PhResourceServer>();
    _bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_NE(_outputs, nullptr);
    ASSERT_NE(_scenes, nullptr);
    ASSERT_NE(_resources, nullptr);
    ASSERT_NE(_bindings, nullptr);

    gStub = &_stub;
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
    for (const auto &id : _devices)
      _resources->destroy(id);
    _devices.clear();
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
    gStub = nullptr;
  }

  // A device asset. In a project this is a .res in the asset browser; here it
  // is created directly, which is the same object by a shorter route.
  std::shared_ptr<StubOutputResource> addDevice(const std::string &name) {
    const std::string id = "devices/" + name;
    auto device = _resources->create<StubOutputResource>(id);
    EXPECT_NE(device, nullptr);
    if (device)
      device->setName(name);
    _devices.push_back(id);
    return device;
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
                                 std::shared_ptr<PhOutputResource> device) {
    auto *node = new PhNode2d(name);
    scene.getRootNode()->addChild(node);
    node->setSize({1280.0f, 800.0f});
    auto output = std::make_shared<PhOutputComponent2d>();
    output->setTarget(std::move(device));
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

// The premise: an output node pointed at a device is a target. Nothing names
// it and nothing is written back to settings -- putting it there and pointing
// it somewhere is the whole act.
TEST_F(PhOutputSceneTest, AnOutputNodeBecomesATarget) {
  auto scene = openScene(kShow);
  auto device = addDevice("Projector L");
  addCanvas(*scene, "Main");
  addOutput(*scene, "Screen", device);
  publish(kShow);

  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
  EXPECT_EQ(_outputs->getOutputs().front().targetId, device->getId());
}

// The device is a separate asset, so an output can exist before one has been
// chosen. That surface still draws -- it is being laid out -- but there is
// nowhere for it to go.
TEST_F(PhOutputSceneTest, AnOutputPointedAtNothingSendsNothing) {
  auto scene = openScene(kShow);
  auto *output = addOutput(*scene, "Screen", nullptr);
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0);

  output->setTarget(PhSharedRef<PhOutputResource>(addDevice("Projector L")));
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "and goes live once pointed";
}

// A new output sends nothing until someone says so.
TEST_F(PhOutputSceneTest, ANewOutputSendsNothingUntilSwitchedOn) {
  auto scene = openScene(kShow);
  auto *node = new PhNode2d("Screen");
  scene->getRootNode()->addChild(node);
  auto output = std::make_shared<PhOutputComponent2d>();
  output->setTarget(PhSharedRef<PhOutputResource>(addDevice("Projector L")));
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
  auto *output = addOutput(*scene, "Screen", addDevice("Projector L"));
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
  addOutput(*show, "Main", addDevice("Projector L"));
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  auto other = openScene(kOther);
  addOutput(*other, "Desk", addDevice("Desk Monitor"));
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
  addOutput(*scene, "Main", addDevice("Projector L"));
  publish(kShow);

  _outputs->syncOutputs();
  _outputs->syncOutputs();
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
}

// Two outputs pointing at one device share its target -- one stream, two
// layers. The device having an identity of its own is what makes "the same
// one" something you point at rather than a name two nodes have to agree on.
TEST_F(PhOutputSceneTest, OutputsPointingAtOneDeviceShareIt) {
  auto scene = openScene(kShow);
  auto device = addDevice("Program");
  addOutput(*scene, "Left", device);
  addOutput(*scene, "Right", device);
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 1) << "one target, two layers";
}

// Two outputs on two devices are two targets, even where the old naming scheme
// would have collapsed them: the asset is the identity, not a string.
TEST_F(PhOutputSceneTest, TwoDevicesAreTwoTargets) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Left", addDevice("Projector L"));
  addOutput(*scene, "Right", addDevice("Projector R"));
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 2);
}

// A device whose properties were edited has to be built again: a target made
// from values that have since changed is describing a device the project is no
// longer asking for.
TEST_F(PhOutputSceneTest, EditingADeviceRebuildsItsTarget) {
  auto scene = openScene(kShow);
  auto device = addDevice("Program");
  addOutput(*scene, "Screen", device);
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_stub.openCount, 1);

  device->setChannel(2);
  _outputs->syncOutputs();
  EXPECT_EQ(_stub.openCount, 2) << "the edited device was not reopened";
  EXPECT_EQ(_stub.closeCount, 1) << "and the stale target was not closed";
  EXPECT_EQ(_outputs->outputCount(), 1u);
}

// ⚠️ Re-patching a device to other hardware has to rebuild its target. Targets
// are keyed by the device asset, so nothing about the key changes when the
// machine is re-patched -- and a target left standing is an output still going
// out of the card it was opened on while everything says it moved.
TEST_F(PhOutputSceneTest, RepatchingADeviceRebuildsItsTarget) {
  auto scene = openScene(kShow);
  auto device = addDevice("Program");
  addOutput(*scene, "Screen", device);
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_stub.openCount, 1);

  _bindings->recordFor(device->getId()).deviceId = "card1";

  _outputs->syncOutputs();
  EXPECT_EQ(_stub.openCount, 2) << "the output was left on the old hardware";
  EXPECT_EQ(_stub.binding.deviceId, "card1");
  EXPECT_EQ(_outputs->outputCount(), 1u);

  // And idempotent afterwards: the binding now matches what was built from it.
  _outputs->syncOutputs();
  EXPECT_EQ(_stub.openCount, 2) << "an unchanged binding rebuilt anyway";
}

// One screen shows one output. A swapchain is acquired once per window per
// frame, so a second window on the same display could never present -- opening
// one that stays black is worse than saying no.
TEST_F(PhOutputSceneTest, TwoDevicesCannotShareOneScreen) {
  auto scene = openScene(kShow);
  auto left = addDevice("Projector L");
  auto right = addDevice("Projector R");
  left->setOccupiesDisplay(true);
  right->setOccupiesDisplay(true);
  addOutput(*scene, "Left", left);
  addOutput(*scene, "Right", right);
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
}

// A device knows what it runs at, so adding an output does not start with
// typing a resolution.
TEST_F(PhOutputSceneTest, ANewOutputIsSizedByItsDevice) {
  auto scene = openScene(kShow);
  auto *node = new PhNode2d("Screen");
  scene->getRootNode()->addChild(node);
  auto output = std::make_shared<PhOutputComponent2d>();
  output->setTarget(PhSharedRef<PhOutputResource>(addDevice("Projector L")));

  const PhVector2f preferred = output->preferredNodeSize();
  EXPECT_FLOAT_EQ(preferred.x(), 800.0f);
  EXPECT_FLOAT_EQ(preferred.y(), 600.0f);
}

// An output shows other canvases, so it has to be drawn after them. Getting
// this backwards costs a frame of lag that only shows once something moves.
TEST_F(PhOutputSceneTest, OutputsAreDrawnAfterTheCanvasesTheyShow) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Projector L", nullptr); // added first, on purpose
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
  addOutput(*scene, "Main", addDevice("Projector L"));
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
