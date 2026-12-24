// What is slow in a patch, and the rest of it that waits: a sound that goes two
// ways is heard once.

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioWait.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphExecutor.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/PhSignalGraphNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/nodes/signal/PhSignalDelayLineNode.hpp>
#include <graph/nodes/signal/PhSignalDynamicsNodes.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalPitchCorrectionNode.hpp>
#include <graph/nodes/signal/PhSignalShiftNodes.hpp>
#include <graph/nodes/signal/PhSpectralNode.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

// As a plugin that looks ahead: what comes in goes out, frames later.
class SlowNode : public PhSignalGraphNode {
private:
  struct Slow : PhAudioProcessor {
    std::vector<std::vector<float>> all;
    size_t frames;
    explicit Slow(int late) : frames(static_cast<size_t>(late)) {}
    void prepare(const PhAudioProcessSetup &setup) override {
      all.assign(static_cast<size_t>(setup.outputChannels),
                 std::vector<float>(frames, 0.0f));
    }
    void process(const PhAudioProcessBlock &block) override {
      for (int c = 0; c < block.outputChannels; ++c)
        for (int f = 0; f < block.frames; ++f) {
          auto &held = all[static_cast<size_t>(c)];
          held.push_back(block.input[c][f]);
          block.output[c][f] = held[held.size() - 1 - frames];
        }
    }
  };

public:
  int frames;
  int says; // may not be what it does
  explicit SlowNode(int frames) : frames(frames), says(frames) {
    addSignalInput("in");
    addSignalOutput("out");
  }
  int latency(const PhAudioProcessSetup &) const override { return says; }
  uint64_t processorSignature() const override {
    return static_cast<uint64_t>(frames) * 100000 + static_cast<uint64_t>(says);
  }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return std::make_unique<Slow>(frames);
  }
};

// Gives a note at a frame, and is a click there too.
class NoteNode : public PhSignalGraphNode {
private:
  struct Source : PhAudioProcessor {
    int64_t at;
    explicit Source(int64_t at) : at(at) {}
    void process(const PhAudioProcessBlock &block) override {
      std::fill_n(block.output[0], block.frames, 0.0f);
      const int64_t offset = at - block.transport.frame;
      if (offset < 0 || offset >= block.frames)
        return;
      block.output[0][offset] = 1.0f;
      PhAudioEvent on;
      on.offset = static_cast<int>(offset);
      on.note = 7;
      block.eventsOut()->add(on);
      on.type = PhAudioEventType::NoteOff;
      block.eventsOut()->add(on);
    }
  };

public:
  int64_t at;
  explicit NoteNode(int64_t at) : at(at) {
    addSignalOutput("out");
    addEventOutput("notes");
  }
  int outputChannels(int, int) const override { return 1; }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return std::make_unique<Source>(at);
  }
};

// Clicks where a note begins, a tenth as loud, on what comes in; and writes
// down when, and where the music was.
class HearingNode : public PhSignalGraphNode {
private:
  struct Hearing : PhAudioProcessor {
    HearingNode *node;
    explicit Hearing(HearingNode *node) : node(node) {}
    void process(const PhAudioProcessBlock &block) override {
      const PhAudioPort in = block.inputPort(0);
      for (int f = 0; f < block.frames; ++f) {
        block.output[0][f] = in.connected ? block.input[in.first][f] : 0.0f;
        if (block.output[0][f] == 1.0f) {
          node->sound = block.transport.frame + f;
          node->quarter =
              block.transport.quarter + f * block.transport.perFrame;
        }
      }
      for (const PhAudioEvent &event : block.eventsIn()) {
        if (event.type == PhAudioEventType::NoteOff)
          ++node->ends;
        if (event.type != PhAudioEventType::NoteOn)
          continue;
        node->note = block.transport.frame + event.offset;
        block.output[0][event.offset] += 0.1f;
      }
    }
  };

public:
  int64_t sound = -1;
  int64_t note = -1;
  double quarter = -100.0;
  int ends = 0;
  HearingNode() {
    addSignalInput("in");
    addEventInput("notes");
    addSignalOutput("out");
  }
  int outputChannels(int, int) const override { return 1; }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return std::make_unique<Hearing>(const_cast<HearingNode *>(this));
  }
};

template <typename T, typename... Of>
T *addTo(PhGraphContainer &container, Of &&...of) {
  auto node = std::make_shared<T>(std::forward<Of>(of)...);
  T *raw = node.get();
  for (PhGraphPort *input : node->inputs())
    input->setAllowsMultipleConnections(true);
  container.addNode(std::move(node));
  return raw;
}
void wire(PhGraphContainer &container, PhGraphNode *from, PhGraphNode *to,
          const char *output = "out", const char *input = "in") {
  ASSERT_NE(container.connect(from->findOutput(output), to->findInput(input)),
            nullptr);
}

struct Patch {
  PhGraphContainer container;
  std::unique_ptr<PhAudioChain> chain;
  PhAudioTransport now;
  int latency = 0;
  std::string error;

  template <typename T, typename... Of> T *add(Of &&...of) {
    return addTo<T>(container, std::forward<Of>(of)...);
  }
  void link(PhGraphNode *from, PhGraphNode *to, const char *output = "out",
            const char *input = "in") {
    wire(container, from, to, output, input);
  }
  void compile(int atLeast = 0) {
    PhAudioProcessSetup setup;
    setup.blockSize = 64;
    PhSignalChainBuild build =
        phBuildSignalChain(container, setup, {}, atLeast);
    error = build.error;
    latency = build.latency;
    ASSERT_NE(build.chain, nullptr) << error;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // The first channel, with a click coming in at `click`.
  std::vector<float> play(int frames, int click = -1) {
    if (!chain)
      compile();
    std::vector<float> io(static_cast<size_t>(frames) * 2, 0.0f);
    if (click >= 0)
      io[static_cast<size_t>(click) * 2] =
          io[static_cast<size_t>(click) * 2 + 1] = 1.0f;
    // In blocks of any length.
    for (int at = 0, n = 0; chain && at < frames; at += n) {
      n = std::min(at % 3 == 0 ? 61 : 40, frames - at);
      chain->processInterleaved(io.data() + at * 2, 2, n, now);
      now = now.after(n);
    }
    std::vector<float> left(static_cast<size_t>(frames));
    for (size_t f = 0; f < left.size(); ++f)
      left[f] = io[f * 2];
    return left;
  }
};

// Where there is anything, and how much.
std::vector<std::pair<int, float>> clicks(const std::vector<float> &sound) {
  std::vector<std::pair<int, float>> found;
  for (size_t f = 0; f < sound.size(); ++f)
    if (std::abs(sound[f]) > 1e-3f)
      found.emplace_back(static_cast<int>(f),
                         std::round(sound[f] * 1000.0f) / 1000.0f);
  return found;
}
using Clicks = std::vector<std::pair<int, float>>;

} // namespace

TEST(PhLatencyTest, WhatGoesAroundIsHeardWithWhatGoesThrough) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  auto *slow = patch.add<SlowNode>(100);
  auto *slower = patch.add<SlowNode>(150);
  auto *out = patch.add<PhSignalOutputNode>();
  patch.link(in, slow);
  patch.link(slow, slower);
  patch.link(slower, out);
  patch.link(slow, out);
  patch.link(in, out);
  EXPECT_EQ(clicks(patch.play(600, 10)), (Clicks{{260, 3.0f}}));
  EXPECT_EQ(patch.latency, 250);

  // With nothing slow in it nothing waits.
  slow->frames = slow->says = 0;
  slower->frames = slower->says = 0;
  patch.chain.reset();
  EXPECT_EQ(clicks(patch.play(600, 10)), (Clicks{{10, 3.0f}}));
  EXPECT_EQ(patch.latency, 0);
}

TEST(PhLatencyTest, TwoOutputsAreHeardAtOnce) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  auto *slow = patch.add<SlowNode>(70);
  auto *out = patch.add<PhSignalOutputNode>();
  auto *other = patch.add<PhSignalOutputNode>();
  patch.link(in, slow);
  patch.link(slow, out);
  patch.link(in, other);
  EXPECT_EQ(clicks(patch.play(300, 5)), (Clicks{{75, 2.0f}}));
  // And with what is on another bus.
  patch.chain.reset();
  patch.compile(200);
  EXPECT_EQ(patch.latency, 200);
  EXPECT_EQ(clicks(patch.play(300, 5)), (Clicks{{205, 2.0f}}));
}

TEST(PhLatencyTest, AnEchoIsAsLongAsItWas) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  auto *slow = patch.add<SlowNode>(50);
  auto *line = patch.add<PhSignalDelayLineNode>();
  line->setTime(0.005f); // 240 frames
  auto *gain = patch.add<PhSignalGainNode>();
  gain->setGain(0.5f);
  auto *out = patch.add<PhSignalOutputNode>();
  patch.link(in, slow);
  patch.link(slow, line);
  patch.link(in, line);
  patch.link(line, gain);
  patch.link(gain, line);
  patch.link(line, out);
  patch.link(in, out);
  EXPECT_EQ(clicks(patch.play(800, 0)),
            (Clicks{{50, 1.0f}, {290, 2.0f}, {530, 1.0f}, {770, 0.5f}}));
}

TEST(PhLatencyTest, WhatIsSlowInALoopLetsItGoRound) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  auto *line = patch.add<PhSignalDelayLineNode>();
  line->setTime(0.005f);
  auto *slow = patch.add<SlowNode>(50);
  auto *gain = patch.add<PhSignalGainNode>();
  gain->setGain(0.5f);
  auto *out = patch.add<PhSignalOutputNode>();
  patch.link(in, line);
  patch.link(line, slow);
  patch.link(slow, gain);
  patch.link(gain, line);
  patch.link(line, out);
  ASSERT_EQ(clicks(patch.play(900, 0)),
            (Clicks{{240, 1.0f}, {530, 0.5f}, {820, 0.25f}}));
  EXPECT_EQ(patch.latency, 0) << "what is heard is not slow";
}

TEST(PhLatencyTest, OneLoopWaitsForAnother) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  // The later of them first: no order is any help.
  auto *second = patch.add<PhSignalDelayLineNode>();
  auto *first = patch.add<PhSignalDelayLineNode>();
  auto *slow = patch.add<SlowNode>(30);
  auto *out = patch.add<PhSignalOutputNode>();
  std::vector<PhSignalGainNode *> gains;
  for (auto *line : {second, first}) {
    line->setTime(0.0025f); // 120
    auto *gain = patch.add<PhSignalGainNode>();
    gain->setGain(0.0f);
    patch.link(line, gain);
    patch.link(gain, line);
  }
  patch.link(in, slow);
  patch.link(slow, first);
  patch.link(first, second);
  patch.link(second, out);
  patch.link(in, out);
  EXPECT_EQ(clicks(patch.play(500, 0)), (Clicks{{30, 1.0f}, {270, 1.0f}}));
}

TEST(PhLatencyTest, NotesWaitAndTheMusicIsWhereItWas) {
  Patch patch;
  patch.now.playing = true;
  patch.now.perFrame = 0.01;
  auto *notes = patch.add<NoteNode>(20);
  auto *slow = patch.add<SlowNode>(333);
  auto *hearing = patch.add<HearingNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  patch.link(notes, slow);
  patch.link(slow, hearing);
  patch.link(notes, hearing, "notes", "notes");
  patch.link(hearing, out);
  EXPECT_EQ(clicks(patch.play(600)), (Clicks{{353, 1.1f}}));
  EXPECT_EQ(hearing->sound, 353);
  EXPECT_EQ(hearing->note, 353);
  EXPECT_EQ(hearing->ends, 1);
  EXPECT_NEAR(hearing->quarter, 0.2, 1e-9);
}

TEST(PhLatencyTest, AnEditIsNotHeardInWhatWaits) {
  Patch patch;
  auto *in = patch.add<PhSignalMixInputNode>();
  auto *notes = patch.add<NoteNode>(20);
  auto *slow = patch.add<SlowNode>(200);
  auto *hearing = patch.add<HearingNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  auto *cut = patch.add<PhSignalGainNode>();
  cut->setGain(0.0f);
  patch.link(in, cut);
  patch.link(cut, slow);
  patch.link(slow, hearing);
  patch.link(notes, hearing, "notes", "notes");
  patch.link(hearing, out);
  patch.link(in, out);
  EXPECT_TRUE(clicks(patch.play(100, 30)).empty());
  patch.add<PhSignalGainNode>();
  patch.compile();
  EXPECT_EQ(clicks(patch.play(300)), (Clicks{{120, 0.1f}, {130, 1.0f}}));
  EXPECT_EQ(hearing->ends, 1);
}

TEST(PhLatencyTest, TheEnginesOwnAreKnownToBeLate) {
  // Less what went around it, what went through is nothing.
  const auto left = [](auto make) {
    Patch patch;
    auto *in = patch.add<PhSignalMixInputNode>();
    auto *node = make(patch);
    auto *minus = patch.add<PhSignalGainNode>();
    minus->setGain(-1.0f);
    auto *out = patch.add<PhSignalOutputNode>();
    patch.link(in, node);
    patch.link(node, out);
    patch.link(in, minus);
    patch.link(minus, out);
    patch.compile();
    // A sound that never repeats, loud enough to miss.
    std::vector<float> io(20000 * 2);
    float loudest = 0.0f;
    uint32_t seed = 1;
    for (float &sample : io) {
      seed = seed * 1664525u + 1013904223u;
      sample = static_cast<float>(seed >> 8) / 16777216.0f - 0.5f;
    }
    patch.chain->processInterleaved(io.data(), 2, 20000);
    for (size_t i = 10000 * 2; i < io.size(); ++i)
      loudest = std::max(loudest, std::abs(io[i]));
    return std::pair(patch.latency, loudest);
  };
  const auto spectral = left([](Patch &patch) {
    auto *node = patch.add<PhSpectralNode>();
    node->setSize(1024);
    PhGraphNode *from = nullptr;
    PhGraphNode *to = nullptr;
    for (PhGraphNode *inside : node->container().nodes())
      if (dynamic_cast<PhGraphInputNode *>(inside))
        from = inside;
      else if (dynamic_cast<PhGraphOutputNode *>(inside))
        to = inside;
    wire(node->container(), from, to, "in", "out");
    return node;
  });
  EXPECT_EQ(spectral.first, 1024);
  EXPECT_LT(spectral.second, 1e-3f);
  const auto shift = left([](Patch &patch) {
    auto *node = patch.add<PhSignalPitchShiftNode>();
    node->setSize(512);
    return node;
  });
  EXPECT_EQ(shift.first, 512);
  EXPECT_LT(shift.second, 1e-3f);
  const auto limiter =
      left([](Patch &patch) { return patch.add<PhSignalLimiterNode>(); });
  EXPECT_EQ(limiter.first, 239);
  EXPECT_LT(limiter.second, 1e-3f);
  const auto tuned = left(
      [](Patch &patch) { return patch.add<PhSignalPitchCorrectionNode>(); });
  EXPECT_GT(tuned.first, 0);
  EXPECT_LT(tuned.second, 1e-3f);
  // One that nothing is to wait for.
  const auto quick = left([](Patch &patch) {
    auto *node = patch.add<PhSignalPitchShiftNode>();
    node->setCompensate(false);
    return node;
  });
  EXPECT_EQ(quick.first, 0);
  EXPECT_GT(quick.second, 0.5f);
}

TEST(PhLatencyTest, AVoiceIsAsLateAsWhatIsInIt) {
  Patch patch;
  auto *notes = patch.add<NoteNode>(20);
  auto *voices = patch.add<PhVoicesNode>();
  voices->setVoices(3);
  voices->setTail(0.01f);
  auto *out = patch.add<PhSignalOutputNode>();
  PhGraphNode *from = nullptr;
  PhGraphNode *to = nullptr;
  for (PhGraphNode *inside : voices->container().nodes())
    if (dynamic_cast<PhGraphInputNode *>(inside))
      from = inside;
    else if (dynamic_cast<PhGraphOutputNode *>(inside))
      to = inside;
  auto *hearing = addTo<HearingNode>(voices->container());
  // Longer than a voice goes on after its note.
  auto *slow = addTo<SlowNode>(voices->container(), 900);
  wire(voices->container(), from, hearing, "notes", "notes");
  wire(voices->container(), hearing, slow);
  wire(voices->container(), slow, to, "out", "out");
  wire(voices->container(), hearing, to, "out", "out");
  patch.link(notes, voices, "notes", "notes");
  patch.link(voices, out);
  patch.link(notes, out);
  EXPECT_EQ(clicks(patch.play(2000)), (Clicks{{920, 1.2f}}));
  EXPECT_EQ(patch.latency, 900);
}

TEST(PhLatencyTest, TooManyNotesStillEnd) {
  PhAudioEventWait wait;
  wait.prepare(100000);
  int begun = 0;
  int ended = 0;
  for (int block = 0; block < 3000; ++block) {
    PhAudioEventList in;
    PhAudioEventList out;
    PhAudioEvent event;
    event.note = static_cast<uint32_t>(block + 1);
    if (block < 700) {
      in.add(event);
      event.type = PhAudioEventType::NoteOff;
      event.offset = 1;
      in.add(event);
    }
    wait.process(in, out, 64);
    for (const PhAudioEvent &each : out)
      (each.type == PhAudioEventType::NoteOn ? begun : ended) += 1;
  }
  EXPECT_LT(begun, 700);
  EXPECT_GE(ended, begun);
}

// ── What plays ───────────────────────────────────────────────────────────────

class PhLatencyPlayedTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }
};

TEST_F(PhLatencyPlayedTest, ThePatchIsHeardAtOnceOnEveryBus) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(server, nullptr);
  server->registerBackend(std::make_shared<PhNullAudioBackend>());
  server->setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  auto *device = static_cast<PhNullAudioDevice *>(server->outputDevice());
  ASSERT_NE(device, nullptr);
  PhAudioBusConfig bus; // heard at the desk too
  bus.name = "side";
  server->setBusLayout(std::vector{bus});

  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  PhGraphContainer &graph = scene.graph().rootContainer();
  auto *notes = addTo<NoteNode>(graph, server->mixFrame() + 1000);
  auto *slow = addTo<SlowNode>(graph, 480);
  auto *out = addTo<PhSignalOutputNode>(graph);
  auto *side = addTo<PhSignalOutputNode>(graph);
  side->setBus("side");
  auto *quiet = addTo<PhSignalGainNode>(graph); // the device stops at 1
  quiet->setGain(0.25f);
  wire(graph, notes, quiet);
  wire(graph, quiet, slow);
  wire(graph, slow, side);
  wire(graph, quiet, out);
  PhGraphFrameContext frame;
  executor.update(frame);
  EXPECT_NEAR(out->playedLatency() * device->format().sampleRate, 480.0, 1e-6);
  EXPECT_EQ(out->playedLatency(), side->playedLatency());

  device->pump(4096);
  std::vector<float> left;
  for (size_t i = 0; i < device->buffer().size();
       i += static_cast<size_t>(device->format().channels))
    left.push_back(device->buffer()[i]);
  const Clicks heard = clicks(left);
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_NEAR(heard.front().second, 0.5f, 1e-3f);

  // One that finds out by and by how slow it is, as a plugin does.
  slow->says = 0;
  executor.update(frame);
  EXPECT_EQ(out->playedLatency(), 0.0);
}
