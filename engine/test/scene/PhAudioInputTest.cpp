// An input in a scene: a microphone asset that is some channels of a device,
// read by the graph, and heard in the mix through an Audio Input component.
//
// The engine's own audio server, with devices that are driven by hand.

#include <PhEngine.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <audio/device/PhAudioMixSettings.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <resource/PhResourceClaim.hpp>
#include <resource/audio/PhMicrophoneResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAudioInputLayerComponent.hpp>

#include <memory>
#include <vector>

#include "../audio/PhFakeAudioBackend.hpp"
#include <gtest/gtest.h>

class PhAudioInputTest : public ::testing::Test {
protected:
  static constexpr int kInputs = 4;

  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    desk = std::make_shared<FakeBackend>("desk", "out");
    rack = std::make_shared<FakeBackend>("rack", "iface");
    rack->hardwareChannels = kInputs;
    server->registerBackend(desk);
    server->registerBackend(rack);
    server->setOutputDeviceId("desk:out");
    output = desk->last;
    ASSERT_NE(output, nullptr);

    mic = std::make_shared<PhMicrophoneResource>();
    server->setInputDevices({{mic->getId(), "rack:iface"}});
  }

  void TearDown() override {
    mic.reset();
    server->setInputDevices({});
    server->setOutputDeviceId("");
    server->unregisterBackend("desk");
    server->unregisterBackend("rack");
  }

  // Capture `frames` in which channel c carries 0.1 * (c + 1).
  void capture(int frames) {
    PhNullAudioDevice *input = rack->last;
    auto &buffer = input->buffer();
    buffer.resize(static_cast<size_t>(frames) * kInputs);
    for (size_t i = 0; i < buffer.size(); ++i)
      buffer[i] = 0.1f * static_cast<float>(i % kInputs + 1);
    input->pump(frames);
  }

  PhAudioServer *server = nullptr;
  std::shared_ptr<FakeBackend> desk;
  std::shared_ptr<FakeBackend> rack;
  PhNullAudioDevice *output = nullptr;
  std::shared_ptr<PhMicrophoneResource> mic;
};

// The asset says which channels; the machine says which device.
TEST_F(PhAudioInputTest, AMicrophoneAssetIsTheChannelsItNames) {
  mic->setChannel(1);
  mic->setChannels(2);
  EXPECT_FALSE(mic->isCapturing()) << "nothing uses it yet";
  EXPECT_EQ(rack->opens, 0) << "and so its device is not held";

  PhResourceClaim<PhMicrophoneResource> use;
  use.set(mic);
  use.setActive(true);
  EXPECT_TRUE(mic->isCapturing());
  EXPECT_EQ(mic->deviceName(), "iface");
  EXPECT_EQ(mic->deviceChannels(), kInputs);

  capture(256);
  auto block = mic->acquireAudioBuffer();
  ASSERT_NE(block, nullptr);
  ASSERT_EQ(block->channels(), 2);
  EXPECT_EQ(block->frameCount(), 256);
  EXPECT_NEAR(block->samples()[0], 0.2f, 1e-5f) << "the device's second";
  EXPECT_NEAR(block->samples()[1], 0.3f, 1e-5f) << "and its third";
  EXPECT_EQ(mic->acquireAudioBuffer(), nullptr) << "drained";

  // Re-patched while in use: what comes next is the new channels.
  mic->setChannel(3);
  mic->setChannels(1);
  capture(64);
  block = mic->acquireAudioBuffer();
  ASSERT_NE(block, nullptr);
  ASSERT_EQ(block->channels(), 1);
  EXPECT_NEAR(block->samples()[0], 0.4f, 1e-5f);

  use.setActive(false);
  EXPECT_FALSE(mic->isCapturing());
}

TEST_F(PhAudioInputTest, AnInputComponentIsHeardOnceUnmuted) {
  mic->setChannel(2);

  PhSceneComposite scene;
  PhLayer *node = scene.createLayer("Vocal");
  auto component = std::make_shared<PhAudioInputLayerComponent>();
  PhAudioInputLayerComponent *input = component.get();
  node->addComponent(std::move(component));
  input->setInput(PhRef<PhMicrophoneResource>(mic));
  EXPECT_TRUE(input->getMute())
      << "a microphone is not put on the speakers by adding a component";

  scene.load();
  ASSERT_TRUE(input->isOpen());

  capture(4096);
  output->pump(64);
  EXPECT_FLOAT_EQ(output->buffer()[0], 0.0f) << "muted";

  input->setMute(false);
  capture(4096);
  output->pump(4096);
  capture(4096);
  output->pump(64);
  EXPECT_NEAR(output->buffer()[0], 0.3f, 1e-4f) << "the device's third channel";
  EXPECT_NEAR(output->buffer()[1], 0.3f, 1e-4f) << "on both speakers";

  // The asset is pointed at another channel while the scene is using it.
  mic->setChannel(0);
  scene.updateContent();
  capture(4096);
  output->pump(4096);
  capture(4096);
  output->pump(64);
  EXPECT_NEAR(output->buffer()[0], 0.1f, 1e-4f);

  scene.unload();
  EXPECT_FALSE(input->isOpen());
  EXPECT_FALSE(server->getInput(mic->getId()).open)
      << "and the device is let go";
}

TEST_F(PhAudioInputTest, AnInputGoesToTheBusItNames) {
  PhSceneComposite scene;
  PhLayer *node = scene.createLayer("Vocal");
  auto component = std::make_shared<PhAudioInputLayerComponent>();
  PhAudioInputLayerComponent *input = component.get();
  node->addComponent(std::move(component));
  input->setInput(PhRef<PhMicrophoneResource>(mic));
  input->setMute(false);
  input->setBus("Stream");
  scene.load();

  PhAudioMixSettings mix;
  mix.buses = {{"Stream", 1, 1.0f, /*toMaster*/ false}};
  mix.applied();

  capture(4096);
  output->pump(4096);
  capture(4096);
  output->pump(64);
  EXPECT_FLOAT_EQ(output->buffer()[0], 0.0f)
      << "on a bus that is not sent to the master";
  EXPECT_NEAR(server->getBusLevels("Stream")[0], 0.1f, 1e-3f)
      << "where a stream that names the bus would find it";

  scene.unload();
  mix = PhAudioMixSettings{};
  mix.applied();
}
