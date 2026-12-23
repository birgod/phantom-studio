// Instruments and effects of other makers, without one of theirs: a format of
// the test's own, found, opened, played, turned and taken away again.

#include <PhEngine.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/plugin/PhAudioPluginServer.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphExecutor.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalPluginNode.hpp>
#include <os/PhFilePath.hpp>
#include <resource/audio/PhAudioPluginResource.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

// An effect that is as loud as its one knob says, and an instrument that gives
// the number of notes that are on.
struct FakePlugin : PhAudioPlugin {
  PhAudioPluginHost &host;
  bool instrument;
  std::vector<PhAudioPluginParameter> knobs{
      {7, "Gain", "", 0.0, 2.0, 1.0, 0, false},
      {9, "Gain", "", 0.0, 3.0, 0.0, 3, false},
      {11, "Level", "", 0.0, 1.0, 0.0, 0, true}};
  std::map<uint32_t, double> values{{7, 1.0}, {9, 0.0}, {11, 0.0}};
  PhAudioPluginSetup setup;
  bool started = false;
  int starts = 0;
  int notes = 0;
  int silences = 0;
  int idles = 0;
  // Turned by itself in the next block.
  std::atomic<double> turnsTo{-1.0};
  std::atomic<bool> overlaps{false}; // calls that must not
  std::atomic<bool> inProcess{false};

  // Whether it is as late as it says.
  static inline bool isSlow = false;
  // Each gives ten times the one before it.
  static inline std::vector<PhAudioPluginBus> further;
  // Each is heard ten times as loud as the one before it.
  static inline std::vector<PhAudioPluginBus> furtherInputs;
  // How many there can be at once.
  static inline int most = 1000;
  // That were on in any of them.
  static inline std::atomic<int> mostNotes{0};
  std::vector<float> held = std::vector<float>(480 * 2);
  size_t heldAt = 0;

  static inline FakePlugin *last = nullptr;
  static inline std::atomic<int> alive{0};

  FakePlugin(PhAudioPluginHost &host, bool instrument)
      : host(host), instrument(instrument) {
    last = this;
    ++alive;
  }
  ~FakePlugin() override {
    --alive;
    if (last == this)
      last = nullptr;
  }

  PhAudioPluginShape shape() const override {
    return {instrument ? 0 : 2, instrument ? 0 : 1, 2, further, furtherInputs};
  }
  std::vector<PhAudioPluginParameter> parameters() const override {
    return knobs;
  }
  double value(uint32_t id) const override { return values.at(id); }
  std::string text(uint32_t, double value) const override {
    return std::to_string(static_cast<int>(value * 100)) + " %";
  }
  void apply(std::span<const PhAudioPluginChange> changes) override {
    if (inProcess)
      overlaps = true;
    for (const auto &change : changes)
      values[change.id] = change.value;
  }
  bool start(const PhAudioPluginSetup &with) override {
    if (inProcess)
      overlaps = true;
    setup = with;
    started = true;
    ++starts;
    return with.sampleRate != 12345;
  }
  void stop() override {
    if (inProcess)
      overlaps = true;
    started = false;
  }
  int latency() const override { return 480; }
  std::vector<uint8_t> state() const override {
    const auto gain = static_cast<float>(values.at(7));
    std::vector<uint8_t> bytes(sizeof(gain));
    std::memcpy(bytes.data(), &gain, sizeof(gain));
    return bytes;
  }
  bool setState(std::span<const uint8_t> state) override {
    float gain = 0.0f;
    if (state.size() != sizeof(gain))
      return false;
    std::memcpy(&gain, state.data(), sizeof(gain));
    values[7] = gain;
    return true;
  }
  void idle() override { ++idles; }

  void process(const PhAudioPluginBlock &block) override {
    inProcess = true;
    for (const auto &change : block.changes)
      values[change.id] = change.value;
    if (const double to = turnsTo.exchange(-1.0); to >= 0.0) {
      values[7] = to;
      block.reports->moved(7, to);
    }
    size_t at = 0;
    for (int f = 0; f < block.frames; ++f) {
      for (; at < block.notes->size() && (*block.notes)[at].offset <= f; ++at) {
        const PhAudioEvent &event = (*block.notes)[at];
        notes += event.type == PhAudioEventType::NoteOn    ? 1
                 : event.type == PhAudioEventType::NoteOff ? -1
                                                           : 0;
        mostNotes = std::max(mostNotes.load(), notes);
        if (block.played)
          block.played->add(event);
      }
      for (int c = 0; c < 2; ++c)
        block.output[c][f] =
            instrument ? static_cast<float>(notes)
                       : block.input[c][f] * static_cast<float>(values[7]) +
                             block.sidechain[0][f];
      float louder = 10.0f;
      for (int c = 0; const PhAudioPluginBus &each : furtherInputs) {
        for (int n = 0; n < each.channels; ++n, ++c)
          block.output[n % 2][f] += louder * block.furtherInput[c][f];
        louder *= 10.0f;
      }
      for (int c = 0; isSlow && c < 2; ++c) {
        std::swap(held[heldAt], block.output[c][f]);
        heldAt = (heldAt + 1) % held.size();
      }
    }
    int channel = 2;
    float level = 0.001f;
    for (const PhAudioPluginBus &each : further) {
      for (int c = 0; c < each.channels; ++c, ++channel)
        if (float *to = block.output[channel])
          std::fill_n(to, block.frames, level);
      level *= 10.0f;
    }
    inProcess = false;
  }
  void silence() override {
    ++silences;
    notes = 0;
  }
};

struct FakeFormat : PhAudioPluginFormat {
  std::vector<PhAudioPluginCandidate> places{{"/fake/effect", "1"},
                                             {"/fake/synth", "1"}};
  int looks = 0;

  std::string name() const override { return "Fake"; }
  std::vector<PhAudioPluginCandidate> candidates() const override {
    return places;
  }
  std::vector<PhAudioPluginInfo> look(const std::string &path) override {
    ++looks;
    if (path == "/fake/bad")
      throw std::runtime_error("no");
    const bool synth = path == "/fake/synth";
    PhAudioPluginInfo info;
    info.id = synth ? "test.synth" : "test.effect";
    info.name = synth ? "Synth" : "Effect";
    info.vendor = "Test";
    info.instrument = synth;
    return {info};
  }
  std::unique_ptr<PhAudioPlugin> open(const PhAudioPluginInfo &info,
                                      PhAudioPluginHost &host,
                                      std::string &why) override {
    if (info.id != "test.effect" && info.id != "test.synth") {
      why = "it is none of ours";
      return nullptr;
    }
    if (FakePlugin::alive >= FakePlugin::most) {
      why = "it is there often enough";
      return nullptr;
    }
    return std::make_unique<FakePlugin>(host, info.instrument);
  }
};

class PhAudioPluginTest : public ::testing::Test {
protected:
  static inline std::filesystem::path folder;
  std::shared_ptr<FakeFormat> format = std::make_shared<FakeFormat>();

  static void SetUpTestSuite() {
    // This process's own: the tests of a suite run beside each other.
    folder = std::filesystem::temp_directory_path() /
             ("PhAudioPluginTest_" + std::to_string(std::random_device{}()));
    std::filesystem::remove_all(folder);
  }
  static void TearDownTestSuite() { std::filesystem::remove_all(folder); }

  void start() {
    PhEngineConfig config;
    config.userDir = folder.string();
    config.safeMode = true; // none of the machine's plugins
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
    providers().add<PhAudioPluginFormat>(format);
  }
  void SetUp() override {
    start();
    server().look(true);
    settle();
  }
  void TearDown() override { PhEngine::instance().finalize(); }

  static PhAudioPluginServer &server() {
    return PhEngine::instance().getSubsystem<PhAudioPluginServer>();
  }
  static PhProviderServer &providers() {
    return PhEngine::instance().getSubsystem<PhProviderServer>();
  }
  static void settle(int updates = 6) {
    for (int i = 0; i < updates; ++i)
      PhEngine::instance().update();
  }

  static std::shared_ptr<PhAudioPluginResource> asset(const char *key) {
    auto asset = std::make_shared<PhAudioPluginResource>();
    asset->setPlugin(key);
    asset->load();
    return asset;
  }

  // A node, played by hand.
  struct Player {
    PhSignalPluginNode node;
    std::unique_ptr<PhAudioProcessor> processor;
    PhAudioProcessSetup setup;
    int64_t frame = 0;
    PhAudioEventList notes;
    PhAudioEventList played;

    explicit Player(const std::shared_ptr<PhAudioPluginResource> &asset) {
      node.setPlugin(asset);
      setup.blockSize = 64;
    }
    void make() {
      auto next = node.createProcessor(setup);
      next->prepare(setup);
      if (processor)
        next->takeOver(*processor);
      processor = std::move(next);
    }
    // The last frame of the first channel of one block.
    float play(float in = 0.25f, float side = 0.0f) {
      if (!processor)
        make();
      std::vector<float> input(64, in), key(64, side), l(64), r(64);
      const float *from[3] = {input.data(), input.data(), key.data()};
      float *to[2] = {l.data(), r.data()};
      const PhAudioPort ports[2] = {{0, 2, in != 0.0f}, {2, 1, side != 0.0f}};
      const PhAudioPort out{0, 2, true};
      const PhAudioEventList *heard[1] = {&notes};
      PhAudioEventList *made[1] = {&played};
      float numbers[2];
      node.parameters()->read(numbers, 2);
      PhAudioProcessBlock block;
      block.input = from;
      block.output = to;
      block.inputChannels = 3;
      block.outputChannels = 2;
      block.frames = 64;
      block.params = numbers;
      block.paramCount = 2;
      block.inputPorts = ports;
      block.inputPortCount = 2;
      block.outputPorts = &out;
      block.outputPortCount = 1;
      block.eventInputs = heard;
      block.eventInputCount = 1;
      block.eventOutputs = made;
      block.eventOutputCount = 1;
      block.transport.frame = frame;
      processor->process(block);
      frame += 64;
      notes.clear();
      return l.back();
    }
  };
};

TEST_F(PhAudioPluginTest, WhatThereIsIsFoundOnce) {
  const auto found = server().library().all();
  ASSERT_EQ(found.size(), 2u);
  EXPECT_EQ(found[0].key(), "Fake:test.effect");
  EXPECT_TRUE(found[1].instrument);
  EXPECT_EQ(PhAudioPluginResource().pluginOptions(),
            "Fake:test.effect\tTest: Effect (Fake, effect)\n"
            "Fake:test.synth\tTest: Synth (Fake, instrument)");
  // Another run knows them without looking.
  PhEngine::instance().finalize();
  const int looks = format->looks;
  start();
  server().look();
  settle();
  EXPECT_EQ(server().library().all().size(), 2u);
  EXPECT_EQ(format->looks, looks);
  // Until one is another.
  format->places[0].stamp = "2";
  format->places.push_back({"/fake/bad", "1"});
  server().look(true);
  settle();
  EXPECT_EQ(format->looks, looks + 2);
  format->places.resize(1);
  server().look(true);
  EXPECT_EQ(server().library().all().size(), 1u);
}

TEST_F(PhAudioPluginTest, OneThatEndsTheProgramIsLetBe) {
  // As if it had, while looking into the one and opening the other.
  const auto marked = [&](const std::string &what) {
    const auto mark = PhFilePath::localRoot() / "audio-plugins.running";
    PhEngine::instance().finalize();
    std::ofstream(mark, std::ios::binary) << what;
    start();
    server().look();
    settle();
  };
  marked("Fake\n/fake/effect\n1");
  EXPECT_EQ(server().library().refused(),
            std::vector<std::string>{"/fake/effect"});
  EXPECT_EQ(server().library().all().size(), 1u);
  server().look(true);
  settle();
  EXPECT_TRUE(server().library().refused().empty());
  EXPECT_EQ(server().library().all().size(), 2u);

  marked("opening Fake:test.synth");
  const auto held = asset("Fake:test.synth");
  EXPECT_EQ(held->instance(), nullptr);
  EXPECT_EQ(held->status().severity, PhSeverity::Error);
  ASSERT_EQ(held->status().actions, std::vector<std::string>{"openAgain"});
  held->openAgain();
  EXPECT_NE(held->instance(), nullptr);
}

TEST_F(PhAudioPluginTest, AnEffectIsPlayedOnceItHasStarted) {
  const auto held = asset("Fake:test.effect");
  Player player(held);
  EXPECT_EQ(player.play(), 0.25f) << "the sound goes by until then";
  settle(1);
  ASSERT_NE(FakePlugin::last, nullptr);
  EXPECT_EQ(FakePlugin::last->setup.blockSize, 64);
  held->setParameter("Gain", 2.0);
  for (int i = 0; i < 40; ++i)
    player.play();
  EXPECT_NEAR(player.play(), 0.5f, 1e-4f);
  EXPECT_NEAR(player.play(0.25f, 0.1f), 0.6f, 1e-4f) << "the sidechain";
  player.node.setMix(0.0f);
  for (int i = 0; i < 80; ++i)
    player.play();
  EXPECT_NEAR(player.play(), 0.25f, 1e-4f);
  settle(1);
  EXPECT_NEAR(held->latency(), 0.01, 1e-3);
  EXPECT_EQ(held->status().severity, PhSeverity::Ok);
}

TEST_F(PhAudioPluginTest, WhatIsAroundItWaitsForIt) {
  const auto held = asset("Fake:test.effect");
  Player player(held);
  const PhAudioProcessSetup setup;
  const uint64_t before = player.node.processorSignature();
  EXPECT_EQ(player.node.latency(setup), 0) << "until it has started";
  player.play();
  settle(1);
  EXPECT_EQ(player.node.latency(setup), 480);
  EXPECT_NE(player.node.processorSignature(), before) << "a new chain";
  PhAudioProcessSetup voice;
  voice.voices = 4;
  EXPECT_EQ(player.node.latency(voice), 480);

  // What it lets by comes when what it makes does.
  player.node.setMix(0.0f);
  player.make();
  for (int i = 0; i < 80; ++i)
    player.play(0.25f);
  int blocks = 0;
  while (blocks < 20 && player.play(0.5f) < 0.4f)
    ++blocks;
  EXPECT_EQ(blocks, 7) << "480 frames, of 64";

  const uint64_t waited = player.node.processorSignature();
  player.node.setCompensate(false);
  EXPECT_EQ(player.node.latency(setup), 0);
  EXPECT_NE(player.node.processorSignature(), waited);
}

// The whole of it: a patch that learns how late its plugin is as it plays.
TEST_F(PhAudioPluginTest, APatchIsHeardOnceAroundIt) {
  auto &audio = PhEngine::instance().getSubsystem<PhAudioServer>();
  audio.registerBackend(std::make_shared<PhNullAudioBackend>());
  audio.setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  auto *device = static_cast<PhNullAudioDevice *>(audio.outputDevice());
  ASSERT_NE(device, nullptr);
  FakePlugin::isSlow = true;
  {
    PhGraphScene scene;
    PhGraphExecutor executor(scene.graph().rootContainer());
    const auto add = [&]<typename T>(std::shared_ptr<T> node) {
      for (PhGraphPort *input : node->inputs())
        input->setAllowsMultipleConnections(true);
      scene.graph().addNode(node);
      return node.get();
    };
    auto *tone = add(std::make_shared<PhSignalOscillatorNode>());
    tone->setFrequency(50.0f); // half a turn in 480 frames
    tone->setAmplitude(0.25f);
    auto *plugin = add(std::make_shared<PhSignalPluginNode>());
    plugin->setPlugin(asset("Fake:test.effect"));
    auto *out = add(std::make_shared<PhSignalOutputNode>());
    const auto wire = [&](PhGraphNode *from, PhGraphNode *to) {
      ASSERT_NE(
          scene.graph().connect(from->findOutput("out"), to->findInput("in")),
          nullptr);
    };
    wire(tone, plugin);
    wire(plugin, out);
    wire(tone, out);
    const auto loudest = [&] {
      for (int i = 0; i < 8; ++i) {
        PhEngine::instance().update();
        executor.update({});
        device->pump(1024);
      }
      float loud = 0.0f;
      for (const float sample : device->buffer())
        loud = std::max(loud, std::abs(sample));
      return loud;
    };
    EXPECT_NEAR(loudest(), 0.5f, 0.01f) << "both are one";
    EXPECT_NEAR(out->playedLatency(), 0.01, 1e-6);
    plugin->setCompensate(false);
    EXPECT_NEAR(loudest(), 0.0f, 0.01f) << "the one undoes the other";
    EXPECT_EQ(out->playedLatency(), 0.0);
  }
  FakePlugin::isSlow = false;
  device->pump(4096);
}

TEST_F(PhAudioPluginTest, FurtherOutputsHavePinsOfTheirOwn) {
  auto &audio = PhEngine::instance().getSubsystem<PhAudioServer>();
  audio.registerBackend(std::make_shared<PhNullAudioBackend>());
  audio.setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  auto *device = static_cast<PhNullAudioDevice *>(audio.outputDevice());
  ASSERT_NE(device, nullptr);
  FakePlugin::further = {{"Snare", 1}, {"", 2}, {"Snare", 1}, {"out", 2}};
  {
    PhGraphScene scene;
    PhGraphExecutor executor(scene.graph().rootContainer());
    const auto plugin = std::make_shared<PhSignalPluginNode>();
    const auto held = asset("Fake:test.synth");
    plugin->setPlugin(held);
    EXPECT_EQ(plugin->outputOptions(), "Snare\nOutput 3\nSnare 2\nout 2");
    plugin->setAddOutput("Snare 2");
    plugin->setAddOutput("Output 3");
    plugin->setAddOutput("out"); // it has that
    EXPECT_EQ(plugin->moreOutputs(),
              (std::vector<std::string>{"Snare 2", "Output 3"}));
    ASSERT_NE(plugin->findOutput("Snare 2"), nullptr);
    const std::vector<int> none;
    EXPECT_EQ(plugin->outputPortChannels(0, none, 2), 2);
    EXPECT_EQ(plugin->outputPortChannels(1, none, 2), 1);
    EXPECT_EQ(plugin->outputPortChannels(2, none, 2), 2);
    const auto out = std::make_shared<PhSignalOutputNode>();
    scene.graph().addNode(plugin);
    scene.graph().addNode(out);
    const auto heard = [&](const char *from) {
      if (from)
        EXPECT_NE(scene.graph().connect(plugin->findOutput(from),
                                        out->findInput("in")),
                  nullptr);
      for (int i = 0; i < 10; ++i) {
        PhEngine::instance().update();
        executor.update({});
        device->pump(1024);
      }
      return device->buffer().back();
    };
    // One digit for each that is heard.
    EXPECT_NEAR(heard("Snare 2"), 0.1f, 1e-5f);
    EXPECT_NEAR(heard("Output 3"), 0.11f, 1e-5f);
    // Its wire is there again when it is.
    plugin->setMoreOutputs({});
    EXPECT_EQ(plugin->findOutput("Output 3"), nullptr);
    plugin->setMoreOutputs({"Snare", "Output 3"});
    EXPECT_NEAR(heard(nullptr), 0.01f, 1e-5f);
    EXPECT_NEAR(heard("Snare"), 0.011f, 1e-5f);

    // Another number of them, all of a sudden, as another preset may have it.
    FakePlugin::further = {{"Snare", 2}};
    FakePlugin::last->host.restartNeeded();
    EXPECT_NEAR(heard(nullptr), 0.001f, 1e-5f);
    EXPECT_EQ(plugin->status().severity, PhSeverity::Warning) << "Output 3";
  }
  FakePlugin::further.clear();
  device->pump(4096);
}

TEST_F(PhAudioPluginTest, FurtherInputsHavePinsOfTheirOwn) {
  auto &audio = PhEngine::instance().getSubsystem<PhAudioServer>();
  audio.registerBackend(std::make_shared<PhNullAudioBackend>());
  audio.setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  auto *device = static_cast<PhNullAudioDevice *>(audio.outputDevice());
  ASSERT_NE(device, nullptr);
  FakePlugin::furtherInputs = {{"Voice", 2}, {"", 2}, {"in", 2}, {"Gain", 2}};
  {
    PhGraphScene scene;
    PhGraphExecutor executor(scene.graph().rootContainer());
    const auto plugin = std::make_shared<PhSignalPluginNode>();
    plugin->setPlugin(asset("Fake:test.effect"));
    EXPECT_EQ(plugin->inputOptions(), "Voice\nInput 4\nin 2\nGain 3")
        << "beside the pins and the knobs";
    plugin->setAddInput("Input 4");
    plugin->setAddKnob("Gain"); // no pin for sound
    plugin->setAddInput("Voice");
    plugin->setAddInput("sidechain"); // it has that
    EXPECT_EQ(plugin->moreInputs(),
              (std::vector<std::string>{"Input 4", "Voice"}));
    const auto out = std::make_shared<PhSignalOutputNode>();
    const auto tone = std::make_shared<PhSignalConstantNode>();
    tone->setValue(0.001f);
    scene.graph().addNode(plugin);
    scene.graph().addNode(out);
    scene.graph().addNode(tone);
    ASSERT_NE(
        scene.graph().connect(plugin->findOutput("out"), out->findInput("in")),
        nullptr);
    const auto heard = [&](const char *to) {
      if (to)
        EXPECT_NE(scene.graph().connect(tone->findOutput("out"),
                                        plugin->findInput(to)),
                  nullptr);
      for (int i = 0; i < 10; ++i) {
        PhEngine::instance().update();
        executor.update({});
        device->pump(1024);
      }
      return device->buffer().back();
    };
    EXPECT_NEAR(heard("Voice"), 0.01f, 1e-5f);
    EXPECT_NEAR(heard("Input 4"), 0.11f, 1e-5f);
    EXPECT_NEAR(heard("in"), 0.111f, 1e-5f);
    // Its wire is there again when it is.
    plugin->setMoreInputs({"Voice"});
    EXPECT_NEAR(heard(nullptr), 0.011f, 1e-5f);
    plugin->setMoreInputs({"Voice", "Input 4"});
    EXPECT_NEAR(heard(nullptr), 0.111f, 1e-5f);
    EXPECT_EQ(plugin->status().severity, PhSeverity::Ok);

    FakePlugin::furtherInputs = {{"Voice", 2}};
    FakePlugin::last->host.restartNeeded();
    EXPECT_NEAR(heard(nullptr), 0.011f, 1e-5f);
    EXPECT_EQ(plugin->status().severity, PhSeverity::Warning) << "Input 4";
  }
  FakePlugin::furtherInputs.clear();
  device->pump(4096);
}

// A patch with one in a Voices: each voice has its own, and a chord is as many
// notes of one each.
class PhAudioPluginVoicesTest : public PhAudioPluginTest {
protected:
  std::shared_ptr<PhVoicesNode> voices = std::make_shared<PhVoicesNode>();
  std::shared_ptr<PhSignalPluginNode> plugin =
      std::make_shared<PhSignalPluginNode>();
  PhAudioProcessSetup setup;

  void put(const std::shared_ptr<PhAudioPluginResource> &held, int count) {
    voices->setVoices(count);
    plugin->setPlugin(held);
    voices->container().addNode(plugin);
  }
  // As the chain of the patch does it.
  std::vector<std::unique_ptr<PhAudioProcessor>> made;
  void make() {
    made.clear();
    for (int i = 0; i < voices->voices(); ++i) {
      PhAudioProcessSetup own = setup;
      own.voice = i;
      own.voices = voices->voices();
      made.push_back(plugin->createProcessor(own));
      made.back()->prepare(own);
    }
  }
};

TEST_F(PhAudioPluginVoicesTest, EachVoiceHasOneOfItsOwn) {
  const auto held = asset("Fake:test.synth");
  held->setParameter("Gain", 1.5);
  put(held, 4);
  make();
  EXPECT_EQ(plugin->status().severity, PhSeverity::Info);
  settle(2);
  const uint64_t before = plugin->processorSignature();
  EXPECT_GT(FakePlugin::alive, 1);
  EXPECT_EQ(held->instance()->voices(), 1) << "all of them at once";
  settle();
  EXPECT_NE(plugin->processorSignature(), before) << "a new chain, with all";
  EXPECT_EQ(FakePlugin::alive, 4);
  make();
  settle(1);
  EXPECT_EQ(plugin->status().severity, PhSeverity::Ok);
  const auto first = held->instance();
  EXPECT_EQ(first->voices(), 4);
  EXPECT_EQ(first->voice(4), nullptr);
  for (int i = 1; i < 4; ++i) {
    ASSERT_NE(first->voice(i), nullptr);
    EXPECT_EQ(first->voice(i)->value(0), 1.5) << "set as the first is";
  }

  // A knob turned is turned in all, and so is one turned in the window.
  held->setParameter("Gain", 0.5);
  EXPECT_EQ(first->voice(3)->value(0), 0.5);
  settle();
  // Nothing of it is anybody else's to save.
  const std::string saved = held->state();
  EXPECT_FALSE(saved.empty());

  // Nobody plays it any more: they go, but not at once.
  made.clear();
  settle();
  EXPECT_EQ(FakePlugin::alive, 4);
  std::this_thread::sleep_for(2100ms);
  settle();
  EXPECT_EQ(FakePlugin::alive, 1);
  EXPECT_EQ(first->voices(), 1);
}

TEST_F(PhAudioPluginVoicesTest, AnotherStateIsThatOfAll) {
  const auto other = asset("Fake:test.effect");
  other->setParameter("Gain", 1.75);
  settle();
  const std::string preset = other->state();
  other->unload();

  const auto held = asset("Fake:test.effect");
  put(held, 3);
  make();
  settle(8);
  const auto first = held->instance();
  ASSERT_EQ(first->voices(), 3);
  held->setState(preset);
  settle();
  EXPECT_EQ(first->value(0), 1.75);
  std::this_thread::sleep_for(550ms);
  settle();
  EXPECT_EQ(first->voice(1)->value(0), 1.75);
  EXPECT_EQ(first->voice(2)->value(0), 1.75);

  // The asset goes, and all of them with it.
  held->unload();
  settle();
  EXPECT_EQ(FakePlugin::alive, 0);
}

TEST_F(PhAudioPluginVoicesTest, OneThatCannotBeOpenedSoOftenSaysSo) {
  FakePlugin::most = 2;
  const auto held = asset("Fake:test.synth");
  put(held, 4);
  make();
  settle(8);
  EXPECT_EQ(FakePlugin::alive, 2);
  EXPECT_EQ(held->instance()->voices(), 2) << "those that could be";
  EXPECT_EQ(plugin->status().severity, PhSeverity::Warning);
  FakePlugin::most = 1000;
}

// Notes that go on from the first block.
class ChordNode : public PhSignalGraphNode {
public:
  int count = 3;

  ChordNode() { addEventOutput("notes"); }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      int left = 0;
      void process(const PhAudioProcessBlock &block) override {
        for (; left > 0; --left) {
          PhAudioEvent on;
          on.note = static_cast<uint32_t>(left);
          on.number = static_cast<int16_t>(60 + left);
          on.value = 1.0f;
          block.eventsOut()->add(on);
        }
      }
    };
    auto made = std::make_unique<Processor>();
    made->left = count;
    return made;
  }
};

// The whole of it, through the chain of a patch.
TEST_F(PhAudioPluginVoicesTest, AChordIsOneNoteForEach) {
  put(asset("Fake:test.synth"), 4);
  PhGraphContainer &inside = voices->container();
  PhGraphNode *in = nullptr;
  PhGraphNode *result = nullptr;
  for (PhGraphNode *node : inside.nodes()) {
    if (node->findOutput("notes"))
      in = node;
    else if (node != plugin.get())
      result = node;
  }
  ASSERT_NE(in, nullptr);
  ASSERT_NE(result, nullptr);
  ASSERT_NE(inside.connect(in->findOutput("notes"), plugin->findInput("notes")),
            nullptr);
  ASSERT_NE(inside.connect(plugin->findOutput("out"), result->findInput("out")),
            nullptr);
  PhGraphContainer patch;
  const auto chord = std::make_shared<ChordNode>();
  const auto out = std::make_shared<PhSignalOutputNode>();
  patch.addNode(chord);
  patch.addNode(voices);
  patch.addNode(out);
  ASSERT_NE(
      patch.connect(chord->findOutput("notes"), voices->findInput("notes")),
      nullptr);
  ASSERT_NE(patch.connect(voices->findOutput("out"), out->findInput("in")),
            nullptr);

  const uint64_t before = phSignalChainSignature(patch);
  ASSERT_EQ(phBuildSignalChain(patch, setup).error, "");
  settle(8);
  EXPECT_NE(phSignalChainSignature(patch), before);
  PhSignalChainBuild build = phBuildSignalChain(patch, setup);
  ASSERT_EQ(build.error, "");
  settle(1);
  FakePlugin::mostNotes = 0;
  std::vector<float> sound(128 * 2);
  PhAudioTransport now;
  for (int i = 0; i < 20; ++i) {
    std::ranges::fill(sound, 0.0f);
    build.chain->processInterleaved(sound.data(), 2, 128, now);
    now = now.after(128);
  }
  EXPECT_NEAR(sound.back(), 3.0f, 1e-3f);
  EXPECT_EQ(FakePlugin::mostNotes, 1) << "not all of them of one plugin";
  EXPECT_EQ(voices->playing(), 3);
  EXPECT_EQ(plugin->status().severity, PhSeverity::Ok);
}

TEST_F(PhAudioPluginTest, ItsPinsAreSavedWithTheirWires) {
  PhGraphScene scene;
  const auto plugin = std::make_shared<PhSignalPluginNode>();
  const auto out = std::make_shared<PhSignalOutputNode>();
  plugin->setKnobs({"Gain"});
  plugin->setMoreInputs({"Voice"});
  plugin->setMoreOutputs({"Snare", "Room"});
  scene.graph().addNode(plugin);
  scene.graph().addNode(out);
  ASSERT_NE(
      scene.graph().connect(plugin->findOutput("Room"), out->findInput("in")),
      nullptr);
  const PhArchive saved = PhGraphArchive::saveGraph(scene.graph());

  // With no plugin there to ask.
  PhGraphScene opened;
  ASSERT_TRUE(PhGraphArchive::loadGraph(opened.graph(), saved));
  const auto *node =
      dynamic_cast<PhSignalPluginNode *>(opened.graph().findNode(plugin->id()));
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->moreOutputs(), (std::vector<std::string>{"Snare", "Room"}));
  EXPECT_EQ(node->moreInputs(), std::vector<std::string>{"Voice"});
  EXPECT_EQ(node->inputs().size(), plugin->inputs().size());
  ASSERT_EQ(node->outputs().size(), 4u) << "each once";
  const auto wires = opened.graph().rootContainer().connections();
  ASSERT_EQ(wires.size(), 1u);
  EXPECT_EQ(wires[0]->fromPort(), node->findOutput("Room"));
}

TEST_F(PhAudioPluginTest, NotesReachAnInstrumentAtTheirSample) {
  Player player(asset("Fake:test.synth"));
  player.play(0.0f);
  settle(1);
  player.play(0.0f);
  PhAudioEvent on;
  on.offset = 10;
  on.note = 1;
  player.notes.add(on);
  EXPECT_NEAR(player.play(0.0f), 1.0f, 1e-3f);
  ASSERT_EQ(player.played.size(), 1u);
  EXPECT_EQ(player.played[0].offset, 10);
  // An edit of the graph is nothing to it.
  player.make();
  EXPECT_NEAR(player.play(0.0f), 1.0f, 1e-3f);
  // Left alone for a while, what was on is over.
  player.frame += 48000;
  EXPECT_NEAR(player.play(0.0f), 0.0f, 1e-3f);
}

TEST_F(PhAudioPluginTest, OnePlaysItAtATime) {
  const auto held = asset("Fake:test.effect");
  held->setParameter("Gain", 2.0);
  Player first(held);
  Player second(held);
  first.play();
  settle(1);
  for (int i = 0; i < 40; ++i) {
    first.play();
    second.play();
  }
  EXPECT_NEAR(first.play(), 0.5f, 1e-4f);
  EXPECT_NEAR(second.play(), 0.25f, 1e-4f);
  EXPECT_EQ(second.node.status().severity, PhSeverity::Warning);
  EXPECT_EQ(first.node.status().severity, PhSeverity::Ok);
  // Once the first has stopped, it is the second's.
  second.frame += 48000;
  for (int i = 0; i < 80; ++i)
    second.play();
  EXPECT_NEAR(second.play(), 0.5f, 1e-4f);
}

TEST_F(PhAudioPluginTest, KnobsHaveNamesOfTheirOwnAndEnds) {
  const auto held = asset("Fake:test.effect");
  EXPECT_EQ(held->parameterOptions(), "Gain\nGain 2");
  held->setParameter("Gain", 5.0);
  EXPECT_EQ(held->parameter("Gain"), 2.0);
  held->setParameter("Gain 2", 1.4);
  EXPECT_EQ(held->parameter("Gain 2"), 1.0) << "of three steps";
  held->setParameter("Level", 0.5);
  EXPECT_EQ(held->parameter("Level"), 0.0) << "is only to be read";
  held->setParameter("Nothing", 1.0);
  EXPECT_EQ(held->parameterText("Gain"), "200 %");
  // With nothing playing it is told all the same.
  settle();
  EXPECT_EQ(FakePlugin::last->values[7], 2.0);
  EXPECT_EQ(FakePlugin::last->values[9], 1.0);
}

TEST_F(PhAudioPluginTest, WhatIsTurnedIsSaved) {
  const auto held = asset("Fake:test.effect");
  int told = 0;
  held->propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    told += event.propertyPath == "values" ? 1 : 0;
  });
  held->setParameter("Gain", 1.5);
  settle();
  EXPECT_GT(told, 0);
  const std::string saved = held->state();
  EXPECT_FALSE(saved.empty());

  auto copy = std::make_shared<PhAudioPluginResource>();
  copy->setPlugin("Fake:test.effect");
  copy->setState(saved);
  EXPECT_EQ(copy->state(), saved) << "as it was read, with no plugin yet";
  copy->load();
  EXPECT_EQ(copy->parameter("Gain"), 1.5);

  // In its window, and by itself while it plays.
  FakePlugin::last->values[7] = 0.5;
  FakePlugin::last->host.parameterMoved(7, 0.5);
  settle(1);
  EXPECT_EQ(copy->parameter("Gain"), 0.5);
  EXPECT_NE(copy->state(), saved);
  Player player(copy);
  player.play();
  settle(1);
  FakePlugin::last->turnsTo = 0.75;
  player.play();
  settle(1);
  EXPECT_EQ(copy->parameter("Gain"), 0.75);

  // Another plugin has nothing of it, until the choice is undone.
  const std::string now = copy->state();
  copy->setPlugin("Fake:test.synth");
  EXPECT_NE(copy->state(), now);
  copy->setPlugin("Fake:test.effect");
  EXPECT_EQ(copy->state(), now);
  EXPECT_EQ(copy->parameter("Gain"), 0.75);
}

TEST_F(PhAudioPluginTest, AWireTurnsAKnobAndIsNotSaved) {
  const auto held = asset("Fake:test.effect");
  held->setParameter("Gain", 1.5);
  settle();
  const std::string saved = held->state();
  PhSignalPluginNode node;
  node.setPlugin(held);
  EXPECT_EQ(node.knobOptions(), "Gain\nGain 2");
  node.setAddKnob("Gain");
  node.setAddKnob("Gain 2");
  node.setAddKnob("in");
  ASSERT_NE(node.findInput("Gain"), nullptr);
  EXPECT_EQ(node.findInput("in")->dataType(), "signal");
  node.findInput("Gain")->setValue(PhVariant(0.25));
  node.process();
  EXPECT_EQ(held->parameter("Gain"), 0.25);
  // A wire that rests leaves it to whoever turns it.
  held->instance()->setValue(0, 1.0, false);
  node.process();
  EXPECT_EQ(held->parameter("Gain"), 1.0);
  held->instance()->setValue(0, 1.5, false);
  settle();
  EXPECT_EQ(held->state(), saved);
  node.setKnobs({"Gain 2"});
  EXPECT_EQ(node.findInput("Gain"), nullptr);
}

TEST_F(PhAudioPluginTest, AFormatThatGoesTakesItsPluginsWithIt) {
  const auto held = asset("Fake:test.effect");
  held->setParameter("Gain", 2.0);
  Player player(held);
  player.play();
  settle(1);
  const std::string saved = held->state();
  EXPECT_EQ(FakePlugin::alive, 1);
  providers().remove(PhAudioPluginFormat::kKind, "Fake");
  EXPECT_EQ(FakePlugin::alive, 0) << "before its code does";
  EXPECT_EQ(player.play(), 0.25f);
  settle();
  EXPECT_NE(held->status().severity, PhSeverity::Ok);
  EXPECT_EQ(held->state(), saved);
  // And is back with it.
  providers().add<PhAudioPluginFormat>(format);
  settle();
  EXPECT_EQ(FakePlugin::alive, 1);
  EXPECT_EQ(held->parameter("Gain"), 2.0);
}

TEST_F(PhAudioPluginTest, AnUnloadedOneIsClosed) {
  const auto held = asset("Fake:test.effect");
  EXPECT_EQ(FakePlugin::alive, 1);
  held->unload();
  settle();
  EXPECT_EQ(FakePlugin::alive, 0);
  held->load();
  EXPECT_EQ(FakePlugin::alive, 1);
}

TEST_F(PhAudioPluginTest, OneThatIsNotThereIsNamed) {
  const auto held = asset("Fake:test.other");
  settle();
  EXPECT_EQ(held->status().severity, PhSeverity::Error);
  EXPECT_NE(held->status().message.find("Fake:test.other"), std::string::npos);
}

// Turned, saved, started anew and played, all at once.
TEST_F(PhAudioPluginTest, TheAudioThreadNeverWaitsAndNeverOverlaps) {
  const auto held = asset("Fake:test.effect");
  Player player(held);
  player.play();
  settle(1);
  std::atomic<bool> done{false};
  std::thread audio([&] {
    while (!done)
      player.play();
  });
  std::thread turning([&] {
    for (int i = 0; !done; ++i)
      held->setParameter("Gain", (i % 200) / 100.0);
  });
  const auto end = std::chrono::steady_clock::now() + 700ms;
  for (int i = 0; std::chrono::steady_clock::now() < end; ++i) {
    PhEngine::instance().update();
    if (i % 5 == 0)
      FakePlugin::last->host.restartNeeded();
    if (i % 7 == 0)
      FakePlugin::last->host.parametersChanged();
    held->state();
  }
  done = true;
  audio.join();
  turning.join();
  EXPECT_FALSE(FakePlugin::last->overlaps);
  EXPECT_GT(FakePlugin::last->starts, 2);
}

} // namespace
