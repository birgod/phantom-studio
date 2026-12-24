#include "PhEngine.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "output/PhOutputBindings.hpp"
#include "output/PhOutputServer.hpp"
#include "output/PhOutputTarget.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/output/PhOutputResource.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhOutputLayerComponent.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

// An output is a component on a canvas, and it points at a device the way a
// media player points at a movie. The canvas is what goes out; there is no
// second surface and no layer routing the first into it.
//
// These pin the part that is not just 2D -- that an output pointed at a device
// becomes a real target, that a canvas without one never does, that one canvas
// can carry several, and that the device asset is what decides which target is
// "the same one".
//
// A stub device keeps this headless: the question is which targets exist and
// what they were built from, not what they look like.
namespace {

struct StubState {
  int openCount = 0;
  int closeCount = 0;
  PhOutputBinding binding;
  // Atomic: a target on the presentation thread counts there.
  std::atomic<int> presentCount = 0;
  // Presents still to fail, the way a window with no swapchain image free does.
  std::atomic<int> undeliverable = 0;
  // Presented by the outputs' own thread instead of the main one.
  bool onWorker = false;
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
  void present(PhOutputCompositor &,
               const std::vector<PhOutputFeed> &) override {
    _delivered = true;
    if (!gStub)
      return;
    gStub->presentCount++;
    if (gStub->undeliverable > 0) {
      --gStub->undeliverable;
      _delivered = false;
    }
  }
  bool lastPresentDelivered() const override { return _delivered; }
  PhOutputTargetCaps caps() const override {
    PhOutputTargetCaps caps;
    caps.requiresMainThread = !(gStub && gStub->onWorker);
    return caps;
  }
  std::string describe() const override { return "Stub"; }

private:
  PhOutputBinding _binding;
  bool _delivered = true;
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
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    _resources = PhEngine::instance().findSubsystem<PhResourceServer>();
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

  std::shared_ptr<PhSceneComposite> openScene(const std::string &path) {
    auto scene = std::make_shared<PhSceneComposite>();
    EXPECT_TRUE(_scenes->registerScene(path, scene));
    _opened.push_back(path);
    return scene;
  }

  void closeScene(const std::string &path) {
    _scenes->unregisterScene(path);
    std::erase(_opened, path);
  }

  PhLayer *addCanvas(PhSceneComposite &scene, const std::string &name) {
    auto *node = scene.rootLayer()->addChild(std::make_unique<PhLayer>(name));
    node->setSize({1920.0f, 1080.0f});
    node->addComponent(std::make_shared<PhCanvasLayerComponent>());
    return node;
  }

  // An output on an existing node -- a canvas, unless the test is about what
  // happens without one.
  PhOutputLayerComponent *
  addOutputTo(PhLayer &node, std::shared_ptr<PhOutputResource> device) {
    auto output = std::make_shared<PhOutputLayerComponent>();
    output->setTarget(std::move(device));
    // Switched on explicitly: an output arrives off, because adding one is the
    // first act of rigging it and nothing should reach a wall before it has
    // been pointed anywhere. Every test that wants a live target says so.
    output->setOutputEnabled(true);
    auto *raw = output.get();
    node.addComponent(std::move(output));
    return raw;
  }

  // A canvas sent out through `device`: the whole of rigging one.
  PhOutputLayerComponent *addOutput(PhSceneComposite &scene,
                                    const std::string &name,
                                    std::shared_ptr<PhOutputResource> device) {
    return addOutputTo(*addCanvas(scene, name), std::move(device));
  }

  // The server reads the runtime's published directory, so the scene has to
  // have been stepped once before it can see anything.
  void publish(const std::string &path) {
    auto runtime = _scenes->findRuntimeForSceneId(_scenes->getSceneId(path));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
  }
};

bool PhOutputSceneTest::_engineReady = false;

} // namespace

// The premise: a canvas with an output pointed at a device goes out through
// it. Nothing names it and nothing is written back to settings -- adding the
// component and pointing it somewhere is the whole act.
TEST_F(PhOutputSceneTest, ACanvasWithAnOutputBecomesATarget) {
  auto scene = openScene(kShow);
  auto device = addDevice("Projector L");
  auto *canvas = addCanvas(*scene, "Main");
  addOutputTo(*canvas, device);
  publish(kShow);

  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);
  const PhOutputInfo info = _outputs->outputs().front();
  EXPECT_EQ(info.targetId, device->id());
  EXPECT_EQ(info.canvasId, canvas->id()) << "the canvas itself goes out";
}

// ⚠️ A frame the target could not take is offered again, not written off: the
// next new frame is a whole scene frame away, and the screen would hold the
// one before for an extra refresh -- a stutter. And once it is taken, the same
// frame is not sent twice.
TEST_F(PhOutputSceneTest, AnUndeliveredFrameIsOfferedAgain) {
  auto scene = openScene(kShow);
  addOutput(*scene, "Main", addDevice("Projector L"));
  publish(kShow);
  _outputs->present(); // builds the target
  ASSERT_EQ(_outputs->outputCount(), 1u);

  auto runtime = _scenes->findRuntimeForSceneId(_scenes->getSceneId(kShow));
  runtime->update(); // renders the canvas for its output
  _stub.presentCount = 0;
  _stub.undeliverable = 1;
  _outputs->present();
  if (_stub.presentCount == 0)
    GTEST_SKIP() << "no frame was rendered (no GPU)";
  ASSERT_EQ(_stub.presentCount, 1);

  _outputs->present();
  EXPECT_EQ(_stub.presentCount, 2) << "the undelivered frame was written off";
  _outputs->present();
  EXPECT_EQ(_stub.presentCount, 2) << "a delivered frame was sent again";
}

// The outputs' own thread sleeps until a scene publishes a frame, and presents
// it then -- and a frame the target could not take it offers again a moment
// later, not when its longest sleep (100 ms) runs out.
TEST_F(PhOutputSceneTest, TheOutputsThreadPresentsAFrameAsItIsPublished) {
  _stub.onWorker = true;
  auto scene = openScene(kShow);
  addOutput(*scene, "Main", addDevice("Projector L"));
  publish(kShow);
  _outputs->present(); // builds the target
  ASSERT_EQ(_outputs->outputCount(), 1u);

  auto runtime = _scenes->findRuntimeForSceneId(_scenes->getSceneId(kShow));
  _stub.presentCount = 0;
  _stub.undeliverable = 1;
  const auto published = std::chrono::steady_clock::now();
  runtime->update(); // renders the canvas and publishes it
  const auto deadline = published + std::chrono::seconds(2);
  while (_stub.presentCount < 2 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  if (_stub.presentCount == 0)
    GTEST_SKIP() << "no frame was rendered (no GPU)";
  EXPECT_EQ(_stub.presentCount, 2) << "the undelivered frame was not retried";
  EXPECT_LT(std::chrono::steady_clock::now() - published,
            std::chrono::milliseconds(80));
}

// One canvas, several devices: a stream for the audience and a window on the
// desk show the same picture. Each output is its own component, so each is its
// own target, and removing one leaves the other running.
TEST_F(PhOutputSceneTest, OneCanvasGoesOutThroughSeveralDevices) {
  auto scene = openScene(kShow);
  auto *canvas = addCanvas(*scene, "Main");
  auto *stream = addOutputTo(*canvas, addDevice("Program"));
  addOutputTo(*canvas, addDevice("Desk Monitor"));
  publish(kShow);

  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 2);
  for (const auto &info : _outputs->outputs())
    EXPECT_EQ(info.canvasId, canvas->id());

  canvas->removeComponent(stream);
  publish(kShow);
  _outputs->syncOutputs();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.closeCount, 1) << "only the removed device closes";
}

// An output sends the canvas on its node. On a node with no canvas there is
// nothing to send -- and nothing to crash over either.
TEST_F(PhOutputSceneTest, AnOutputWithoutACanvasSendsNothing) {
  auto scene = openScene(kShow);
  auto *node = scene->rootLayer()->addChild(std::make_unique<PhLayer>("Loose"));
  addOutputTo(*node, addDevice("Projector L"));
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0);

  node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "and goes out once it has one";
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

  output->setTarget(PhRef<PhOutputResource>(addDevice("Projector L")));
  publish(kShow);
  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 1u) << "and goes live once pointed";
}

// A new output sends nothing until someone says so.
TEST_F(PhOutputSceneTest, ANewOutputSendsNothingUntilSwitchedOn) {
  auto scene = openScene(kShow);
  auto *node = addCanvas(*scene, "Screen");
  auto output = std::make_shared<PhOutputLayerComponent>();
  output->setTarget(PhRef<PhOutputResource>(addDevice("Projector L")));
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

// A canvas goes nowhere until an output is added to it.
TEST_F(PhOutputSceneTest, ACanvasWithoutAnOutputSendsNothing) {
  auto scene = openScene(kShow);
  addCanvas(*scene, "Main");
  addCanvas(*scene, "Second");
  publish(kShow);

  _outputs->syncOutputs();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_stub.openCount, 0);
}

// Rigging an output should not require lighting up a projector: switched off,
// the canvas still draws so it can be laid out, but nothing is sent.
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

// Two canvases pointing at one device share its target -- one stream, two
// layers. The device having an identity of its own is what makes "the same
// one" something you point at rather than a name two canvases have to agree on.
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

// Where several machines play one show, each opens the devices that name it,
// and those that name nobody.
TEST_F(PhOutputSceneTest, ADeviceOfAnotherMachineIsLeftAlone) {
  auto *show = PhSettingsServer::section<PhShowGroupSettings>();
  ASSERT_NE(show, nullptr);
  const std::string before = show->machine;
  auto scene = openScene(kShow);
  auto left = addDevice("Projector L");
  left->setMachine("Left");
  auto right = addDevice("Projector R");
  right->setMachine("Right");
  addOutput(*scene, "Left", left);
  addOutput(*scene, "Right", right);
  addOutput(*scene, "Both", addDevice("Monitor"));
  publish(kShow);

  show->machine = ""; // where the show is made
  _outputs->present();
  EXPECT_EQ(_outputs->outputCount(), 3u);
  show->machine = "Left";
  _outputs->present();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  for (const PhOutputInfo &output : _outputs->outputs())
    EXPECT_NE(output.targetId, right->id());
  // Named by both now: what is edited while it runs is taken up.
  right->setMachine("Left");
  _outputs->present();
  EXPECT_EQ(_outputs->outputCount(), 3u);
  show->machine = "Stage";
  EXPECT_EQ(right->machineOptions(), "Left\nStage"); // to choose from
  show->machine = before;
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

  _bindings->recordFor(device->id()).deviceId = "card1";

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

// ⚠️ The canvas is the resolution the content was authored at. Choosing a
// device -- even one whose raster differs -- must not resize it; the
// compositor fits the canvas into the device instead.
TEST_F(PhOutputSceneTest, ChoosingADeviceDoesNotResizeTheCanvas) {
  auto scene = openScene(kShow);
  auto *canvas = addCanvas(*scene, "Main");
  auto *output = addOutputTo(*canvas, nullptr);
  output->setTarget(PhRef<PhOutputResource>(addDevice("Projector L")));

  EXPECT_FLOAT_EQ(canvas->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(canvas->size().y(), 1080.0f);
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
