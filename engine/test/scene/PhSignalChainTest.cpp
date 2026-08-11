// Where the editing face meets the audio thread: signal pins, and the compile
// that turns a patch into one flat chain.

#include <PhAudioProcessor.hpp>
#include <PhEngine.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphContainer.hpp>
#include <PhGraphExecutor.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhNullSoundBackend.hpp>
#include <PhSignalChainBuilder.hpp>
#include <PhSignalGraphNode.hpp>
#include <PhSoundServer.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace {

// Records the order processors ran in, shared by every node in a test.
using Trace = std::vector<int>;

class TracingProcessor : public PhAudioProcessor {
private:
  Trace *_trace;
  int _tag;

public:
  TracingProcessor(Trace *trace, int tag) : _trace(trace), _tag(tag) {}
  void process(const PhAudioProcessBlock &block) override {
    _trace->push_back(_tag);
    for (int c = 0; c < block.channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f];
  }
};

class TestSignalNode : public PhSignalGraphNode {
private:
  Trace *_trace;
  int _tag;
  uint64_t _revision = 0;

public:
  TestSignalNode(Trace *trace, int tag) : _trace(trace), _tag(tag) {
    addSignalInput("in");
    addSignalOutput("out");
    addDataInput("amount", "number"); // a control pin alongside the signal ones
  }

  std::unique_ptr<PhAudioProcessor> createProcessor() const override {
    return std::make_unique<TracingProcessor>(_trace, _tag);
  }
  uint64_t processorSignature() const override { return _revision; }
  void bumpRevision() { ++_revision; }
};

PhAudioProcessSetup stereoSetup() {
  PhAudioProcessSetup setup;
  setup.channels = 2;
  setup.blockSize = 64;
  return setup;
}

// Adds `count` signal nodes to a container and returns them.
std::vector<TestSignalNode *> populate(PhGraphContainer &container,
                                       Trace *trace, int count) {
  std::vector<TestSignalNode *> nodes;
  for (int i = 0; i < count; ++i) {
    auto node = std::make_shared<TestSignalNode>(trace, i);
    nodes.push_back(node.get());
    container.addNode(std::move(node));
  }
  return nodes;
}

} // namespace

// ── The port type ───────────────────────────────────────────────────────────

TEST(PhSignalChainTest, SignalPinsOnlyConnectToSignalPins) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);

  PhGraphPort *signalOut = nodes[0]->findOutput("out");
  PhGraphPort *signalIn = nodes[1]->findInput("in");
  PhGraphPort *controlIn = nodes[1]->findInput("amount");
  ASSERT_NE(signalOut, nullptr);
  ASSERT_NE(signalIn, nullptr);
  ASSERT_NE(controlIn, nullptr);

  EXPECT_TRUE(PhGraphContainer::canConnect(signalOut, signalIn));
  EXPECT_FALSE(PhGraphContainer::canConnect(signalOut, controlIn))
      << "a place in the DSP chain is not a value a control pin can take";

  // `any` bridges control pins, but must not bridge to a signal pin: it means
  // "some value", and a signal is not one.
  PhGraphNode plain;
  PhGraphPort *anyOut = plain.addDataOutput("out", "any");
  EXPECT_TRUE(PhGraphContainer::canConnect(anyOut, controlIn));
  EXPECT_FALSE(PhGraphContainer::canConnect(anyOut, signalIn));
}

// ── The compile ─────────────────────────────────────────────────────────────

TEST(PhSignalChainTest, ALineOfNodesCompilesInOrder) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 3);

  // Wired 2 -> 0 -> 1, so document order is not the answer.
  container.connect(nodes[2]->findOutput("out"), nodes[0]->findInput("in"));
  container.connect(nodes[0]->findOutput("out"), nodes[1]->findInput("in"));

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  ASSERT_NE(build.chain, nullptr);
  EXPECT_EQ(build.chain->size(), 3u);

  std::vector<float> io(8 * 2, 0.5f);
  build.chain->processInterleaved(io.data(), 2, 8);
  EXPECT_EQ(trace, (Trace{2, 0, 1})) << "signal order, not document order";
}

TEST(PhSignalChainTest, AnEmptyGraphCompilesToAnEmptyChain) {
  PhGraphContainer container;
  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  EXPECT_TRUE(build.error.empty());
  ASSERT_NE(build.chain, nullptr);
  EXPECT_EQ(build.chain->size(), 0u);
}

TEST(PhSignalChainTest, NodesContributingNothingAreNotInTheChain) {
  class SilentNode : public TestSignalNode {
  public:
    using TestSignalNode::TestSignalNode;
    std::unique_ptr<PhAudioProcessor> createProcessor() const override {
      return nullptr;
    }
  };

  Trace trace;
  PhGraphContainer container;
  auto real = std::make_shared<TestSignalNode>(&trace, 0);
  auto silent = std::make_shared<SilentNode>(&trace, 1);
  PhGraphPort *from = real->findOutput("out");
  PhGraphPort *to = silent->findInput("in");
  container.addNode(real);
  container.addNode(silent);
  container.connect(from, to);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  EXPECT_EQ(build.chain->size(), 1u)
      << "two nodes, one processor -- the mapping is a compile, not a copy";
}

// ── What it refuses ─────────────────────────────────────────────────────────

TEST(PhSignalChainTest, FanInIsRefusedRatherThanLinearised) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 3);

  container.connect(nodes[0]->findOutput("out"), nodes[2]->findInput("in"));
  container.connect(nodes[1]->findOutput("out"), nodes[2]->findInput("in"));

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  EXPECT_EQ(build.chain, nullptr);
  EXPECT_NE(build.error.find("sources"), std::string::npos) << build.error;
}

TEST(PhSignalChainTest, SeparateChainsAreRefused) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 4);

  container.connect(nodes[0]->findOutput("out"), nodes[1]->findInput("in"));
  container.connect(nodes[2]->findOutput("out"), nodes[3]->findInput("in"));

  // Running one after the other is not running both at once, and the second
  // would be quietly processing the first one's output.
  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  EXPECT_EQ(build.chain, nullptr);
  EXPECT_NE(build.error.find("separate chains"), std::string::npos)
      << build.error;
}

TEST(PhSignalChainTest, ACycleIsRefused) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);

  container.connect(nodes[0]->findOutput("out"), nodes[1]->findInput("in"));
  container.connect(nodes[1]->findOutput("out"), nodes[0]->findInput("in"));

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  EXPECT_EQ(build.chain, nullptr);
  EXPECT_NE(build.error.find("cycle"), std::string::npos) << build.error;
}

// ── The signature ───────────────────────────────────────────────────────────

TEST(PhSignalChainTest, TheSignatureFollowsTopologyAndSettings) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);

  const uint64_t bare = phSignalChainSignature(container);
  EXPECT_EQ(phSignalChainSignature(container), bare) << "stable when nothing "
                                                        "moved";

  PhGraphConnection *conn =
      container.connect(nodes[0]->findOutput("out"), nodes[1]->findInput("in"));
  const uint64_t wired = phSignalChainSignature(container);
  EXPECT_NE(wired, bare) << "a new connection is a new chain";

  nodes[1]->bumpRevision();
  EXPECT_NE(phSignalChainSignature(container), wired)
      << "editing a value has to reach the audio thread too";

  container.removeConnection(conn);
  nodes[1]->bumpRevision(); // undo the edit above
  EXPECT_NE(phSignalChainSignature(container), wired);
}

TEST(PhSignalChainTest, ControlOnlyEditsDoNotChangeTheSignature) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);
  const uint64_t before = phSignalChainSignature(container);

  // A plain graph node and a control connection are not part of the chain, so
  // they must not cost a rebuild.
  auto plain = std::make_shared<PhGraphNode>();
  PhGraphPort *out = plain->addDataOutput("value", "number");
  container.addNode(plain);
  container.connect(out, nodes[0]->findInput("amount"));

  EXPECT_EQ(phSignalChainSignature(container), before);
}

// ── Automatic rebuild ───────────────────────────────────────────────────────
//
// The executor is what notices. Nothing marks the graph dirty on an edit: it
// walks the signal topology each tick and compares, so an edit cannot fail to
// arrive because someone forgot a flag.

class PhSignalChainRebuildTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().getSubsystem<PhSoundServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullSoundBackend>());
    server->setDefaultBackend(PhNullSoundBackend::kName);
    device = static_cast<PhNullSoundDevice *>(server->getOutputDevice());
    ASSERT_NE(device, nullptr);
  }

  void TearDown() override { server->setChain(nullptr); }

  PhSoundServer *server = nullptr;
  PhNullSoundDevice *device = nullptr;
  PhGraphExecutor executor;
  PhGraphFrameContext frame;
};

TEST_F(PhSignalChainRebuildTest, EditingTheGraphRebuildsWhatTheDeviceRuns) {
  Trace trace;
  PhGraphScene scene;
  auto first = std::make_shared<TestSignalNode>(&trace, 0);
  auto second = std::make_shared<TestSignalNode>(&trace, 1);
  PhGraphPort *from = first->findOutput("out");
  PhGraphPort *to = second->findInput("in");
  scene.addNode(first);
  scene.addNode(second);

  // Two unconnected signal nodes are two chains, which is refused -- so far
  // nothing reaches the device.
  executor.update(scene, frame);
  device->pump(8);
  EXPECT_TRUE(trace.empty()) << "a graph that does not compile runs nothing";

  scene.connect(from, to);
  executor.update(scene, frame);
  device->pump(8);
  EXPECT_EQ(trace, (Trace{0, 1})) << "the edit reached the audio thread";

  // A tick that changed nothing must not republish; the same chain keeps
  // running, so it simply runs again.
  trace.clear();
  executor.update(scene, frame);
  device->pump(8);
  EXPECT_EQ(trace, (Trace{0, 1}));
}
