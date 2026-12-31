// A sound heard from where its node is.
//
// The whole path, driven by hand: a clip playing on a node, a listener
// somewhere else, and the mixer pulled through a null device so the test can
// read the speakers.

#include <PhEngine.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioMixSettings.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAudioListenerComponent3d.hpp>
#include <scene/3d/components/PhAudioSourceComponent3d.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A clip of constant ones, so whatever comes out of the speakers is entirely
// about where the sound was placed.
PhRef<PhAudioClipResource> constantClip(int sampleRate) {
  auto resource = std::make_shared<PhAudioClipResource>();
  auto pcm = std::make_shared<std::vector<float>>(
      static_cast<size_t>(sampleRate), 1.0f);
  resource->setClip(
      std::make_shared<PhAudioClip>(std::move(pcm), 1, sampleRate));
  return PhRef<PhAudioClipResource>(resource);
}

} // namespace

class PhAudio3dTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    ASSERT_NE(device, nullptr);
  }

  // Run a while so the panner's ramp has arrived, then report the last frame.
  std::pair<float, float> settle() {
    device->pump(8192);
    device->pump(8192);
    const auto &buffer = device->buffer();
    const size_t last = (8192 - 1) * 2;
    return {buffer[last], buffer[last + 1]};
  }

  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
};

TEST_F(PhAudio3dTest, ASourceIsHeardFromWhereItIs) {
  PhScene3d scene;
  PhNode3d *listenerNode = scene.createNode("Listener");
  listenerNode->addComponent(std::make_shared<PhAudioListenerComponent3d>());

  PhNode3d *sourceNode = scene.createNode("Source");
  auto sourceComponent = std::make_shared<PhAudioSourceComponent3d>();
  PhAudioSourceComponent3d *source = sourceComponent.get();
  sourceNode->addComponent(std::move(sourceComponent));
  source->setClip(constantClip(server->format().sampleRate));
  source->setLoop(true);

  scene.load();
  scene.start();

  // To the listener's right: Y up, Z forward, right handed, so +X is right.
  sourceNode->transform().setPosition(PhVector3f(3.0f, 0.0f, 0.0f));
  source->onUpdate(0.0);
  auto [leftOfRight, rightOfRight] = settle();
  EXPECT_GT(rightOfRight, leftOfRight) << "placed right, heard right";
  EXPECT_GT(rightOfRight, 0.0f) << "and heard at all";

  // Straight over to the other side.
  sourceNode->transform().setPosition(PhVector3f(-3.0f, 0.0f, 0.0f));
  source->onUpdate(0.0);
  auto [leftOfLeft, rightOfLeft] = settle();
  EXPECT_GT(leftOfLeft, rightOfLeft) << "and it moved when the node did";

  scene.stop();
  scene.unload();
}

TEST_F(PhAudio3dTest, DistanceIsMeasuredFromTheListenerNotTheOrigin) {
  PhScene3d scene;
  PhNode3d *listenerNode = scene.createNode("Listener");
  listenerNode->addComponent(std::make_shared<PhAudioListenerComponent3d>());

  PhNode3d *sourceNode = scene.createNode("Source");
  auto sourceComponent = std::make_shared<PhAudioSourceComponent3d>();
  PhAudioSourceComponent3d *source = sourceComponent.get();
  sourceNode->addComponent(std::move(sourceComponent));
  source->setClip(constantClip(server->format().sampleRate));
  source->setLoop(true);

  scene.load();
  scene.start();

  sourceNode->transform().setPosition(PhVector3f(0.0f, 0.0f, 8.0f));
  source->onUpdate(0.0);
  const auto far = settle();
  const float farLevel = far.first + far.second;

  // Moving the *listener* closer has to be the same as moving the source
  // closer: the geometry is between them, not between the source and nothing.
  listenerNode->transform().setPosition(PhVector3f(0.0f, 0.0f, 7.0f));
  source->onUpdate(0.0);
  const auto near = settle();
  const float nearLevel = near.first + near.second;

  EXPECT_GT(nearLevel, farLevel * 2.0f);

  scene.stop();
  scene.unload();
}

TEST_F(PhAudio3dTest, TheFirstListenerThatIsOnHears) {
  PhScene3d scene;
  EXPECT_EQ(scene.audioListener(), nullptr);
  const auto listenOn = [](PhNode3d &node) {
    auto ears = std::make_shared<PhAudioListenerComponent3d>();
    node.addComponent(ears);
    return ears.get();
  };
  PhNode3d *under = scene.createNode("Above")->createChild("Under");
  PhNode3d *last = scene.createNode("Last");
  auto *second = listenOn(*last);
  EXPECT_EQ(scene.audioListener(), second);
  auto *first = listenOn(*under);
  auto *beside = listenOn(*under->createChild("Beside"));
  EXPECT_EQ(scene.audioListener(), first);
  first->setEnabled(false);
  EXPECT_EQ(scene.audioListener(), beside);
  under->parent()->setActive(false);
  EXPECT_EQ(scene.audioListener(), second);
  under->parent()->setActive(true);
  last->moveTo(*scene.rootNode(), 0);
  EXPECT_EQ(scene.audioListener(), second);
  under->moveTo(*scene.rootNode(), 0);
  EXPECT_EQ(scene.audioListener(), beside);
  beside->node()->removeComponent(beside);
  EXPECT_EQ(scene.audioListener(), second);
  (void)scene.rootNode()->takeChild(last);
  EXPECT_EQ(scene.audioListener(), nullptr);
  first->setEnabled(true);
  EXPECT_EQ(scene.audioListener(), first);
}

TEST_F(PhAudio3dTest, OnHeadphonesBothEarsHearWhatIsToTheSide) {
  PhScene3d scene;
  PhNode3d *listenerNode = scene.createNode("Listener");
  auto ears = std::make_shared<PhAudioListenerComponent3d>();
  listenerNode->addComponent(ears);
  PhNode3d *sourceNode = scene.createNode("Source");
  auto source = std::make_shared<PhAudioSourceComponent3d>();
  sourceNode->addComponent(source);
  source->setClip(constantClip(server->format().sampleRate));
  source->setLoop(true);
  scene.load();
  scene.start();
  sourceNode->transform().setPosition(PhVector3f(3.0f, 0.0f, 0.0f));
  source->onUpdate(0.0);
  const auto room = settle();
  EXPECT_LT(room.first, 0.7f * room.second);

  // What does not move at all goes around the head without loss.
  ears->setHeadphones(true);
  source->onUpdate(0.0);
  const auto head = settle();
  EXPECT_GT(head.first, 0.1f);
  EXPECT_NEAR(head.first, head.second, 1e-3f);

  ears->setHeadphones(false);
  source->onUpdate(0.0);
  EXPECT_NEAR(settle().second, room.second, 1e-3f);

  scene.stop();
  scene.unload();
}

TEST_F(PhAudio3dTest, WithoutAListenerTheSoundStillPlays) {
  PhScene3d scene;
  PhNode3d *sourceNode = scene.createNode("Source");
  auto sourceComponent = std::make_shared<PhAudioSourceComponent3d>();
  PhAudioSourceComponent3d *source = sourceComponent.get();
  sourceNode->addComponent(std::move(sourceComponent));
  source->setClip(constantClip(server->format().sampleRate));
  source->setLoop(true);

  scene.load();
  scene.start();

  sourceNode->transform().setPosition(PhVector3f(50.0f, 0.0f, 0.0f));
  source->onUpdate(0.0);
  const auto level = settle();

  // No ears in the scene is not a reason to go silent -- it is a reason not to
  // pretend the sound is anywhere.
  EXPECT_GT(level.first, 0.0f);
  EXPECT_NEAR(level.first, level.second, 1e-3f);

  scene.stop();
  scene.unload();
}

// The scene says which mix a sound is on; the project says which mixes exist.
TEST_F(PhAudio3dTest, ASourceIsHeardOnTheBusItNames) {
  PhScene3d scene;
  PhNode3d *sourceNode = scene.createNode("Source");
  auto sourceComponent = std::make_shared<PhAudioSourceComponent3d>();
  PhAudioSourceComponent3d *source = sourceComponent.get();
  sourceNode->addComponent(std::move(sourceComponent));
  source->setClip(constantClip(server->format().sampleRate));
  source->setLoop(true);
  source->setBus("Stream");

  scene.load();
  scene.start();
  source->onUpdate(0.0);
  auto [left, right] = settle();
  EXPECT_GT(std::abs(left) + std::abs(right), 0.0f)
      << "no such bus yet, so it is on the master mix";

  // The settings section is how a project declares its buses.
  PhAudioMixSettings mix;
  mix.masterGain = 0.5f;
  mix.buses = {{"Stream", 0, 1.0f, /*toMaster*/ false}};
  mix.applied();
  EXPECT_EQ(server->busNames(), (std::vector<std::string>{"Master", "Stream"}));
  EXPECT_FLOAT_EQ(server->masterBus()->gain(), 0.5f);

  auto [streamLeft, streamRight] = settle();
  EXPECT_FLOAT_EQ(streamLeft, 0.0f)
      << "on a bus that is not sent to the master, so not at the speakers";
  EXPECT_FLOAT_EQ(streamRight, 0.0f);

  // Pointing it back at the master mix is heard at once.
  source->setBus("");
  auto [backLeft, backRight] = settle();
  EXPECT_GT(std::abs(backLeft) + std::abs(backRight), 0.0f);

  scene.stop();
  scene.unload();

  mix = PhAudioMixSettings{};
  mix.applied();
  EXPECT_EQ(server->busNames(), (std::vector<std::string>{"Master"}));
}
