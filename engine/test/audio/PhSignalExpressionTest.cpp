// gen~: a group of per-sample operators folded into one program.
//
// The point of folding is not speed. A chain runs a whole block per step, so
// two signals cannot meet at one operator and no value can reach back a
// sample; both are ordinary once the whole group is one instruction list.

#include <audio/dsp/PhAudioExpression.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/PhSignalExpressionCompiler.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <resource/control/PhTableResource.hpp>

#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Adds a node and hands it back, so a test reads as the patch it is building.
template <typename T> T *add(PhGraphContainer &container) {
  auto node = std::make_shared<T>();
  T *raw = node.get();
  container.addNode(std::move(node));
  return raw;
}

void wire(PhGraphContainer &container, PhGraphNode *from, const char *fromPort,
          PhGraphNode *to, const char *toPort) {
  ASSERT_NE(
      container.connect(from->findOutput(fromPort), to->findInput(toPort)),
      nullptr);
}

PhAudioProcessSetup monoSetup() {
  PhAudioProcessSetup setup;
  setup.inputChannels = 1;
  setup.outputChannels = 1;
  setup.blockSize = 64;
  return setup;
}

// Runs a program over `input` and returns what came out.
std::vector<float> run(const PhAudioExpressionProgram &program,
                       const std::vector<float> &input) {
  PhAudioExpressionProcessor processor(program);
  processor.prepare(monoSetup());

  std::vector<float> in = input;
  std::vector<float> out(input.size(), 0.0f);
  const float *inPlanes[1] = {in.data()};
  float *outPlanes[1] = {out.data()};

  PhAudioProcessBlock block;
  block.input = inPlanes;
  block.output = outPlanes;
  block.inputChannels = 1;
  block.outputChannels = 1;
  block.frames = static_cast<int>(input.size());
  processor.process(block);
  return out;
}

PhSignalExpressionBuild compile(const PhGraphContainer &container) {
  return phCompileSignalExpressions(container, 1, 1);
}

} // namespace

TEST(PhSignalExpressionTest, TwoSignalsMeetAtOneOperator) {
  PhGraphContainer container;
  auto *in = add<PhSignalMixInputNode>(container);
  auto *half = add<PhSignalConstantNode>(container);
  half->setValue(0.5f);
  auto *multiply = add<PhSignalMultiplyNode>(container);
  auto *out = add<PhSignalOutputNode>(container);

  wire(container, in, "out", multiply, "a");
  wire(container, half, "out", multiply, "b");
  wire(container, multiply, "out", out, "in");

  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;

  // A chain could not express this at all: its steps have one input bus each.
  const std::vector<float> result = run(build.program, {1.0f, 2.0f, -4.0f});
  ASSERT_EQ(result.size(), 3u);
  EXPECT_FLOAT_EQ(result[0], 0.5f);
  EXPECT_FLOAT_EQ(result[1], 1.0f);
  EXPECT_FLOAT_EQ(result[2], -2.0f);
}

TEST(PhSignalExpressionTest, OperatorsFoldInDependencyOrder) {
  PhGraphContainer container;
  // Built back to front, so document order is not the answer.
  auto *out = add<PhSignalOutputNode>(container);
  auto *negate = add<PhSignalNegateNode>(container);
  auto *absolute = add<PhSignalAbsoluteNode>(container);
  auto *in = add<PhSignalMixInputNode>(container);

  wire(container, in, "out", absolute, "in");
  wire(container, absolute, "out", negate, "in");
  wire(container, negate, "out", out, "in");

  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;

  const std::vector<float> result = run(build.program, {-3.0f, 3.0f});
  EXPECT_FLOAT_EQ(result[0], -3.0f);
  EXPECT_FLOAT_EQ(result[1], -3.0f);
}

TEST(PhSignalExpressionTest, AnUnconnectedOperandReadsZero) {
  PhGraphContainer container;
  auto *in = add<PhSignalMixInputNode>(container);
  auto *add2 = add<PhSignalAddNode>(container);
  auto *out = add<PhSignalOutputNode>(container);

  wire(container, in, "out", add2, "a"); // "b" left alone

  wire(container, add2, "out", out, "in");
  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;

  const std::vector<float> result = run(build.program, {2.0f});
  EXPECT_FLOAT_EQ(result[0], 2.0f) << "nothing is zero, not garbage";
}

TEST(PhSignalExpressionTest, ADividedByZeroIsZeroNotAnInfinity) {
  PhGraphContainer container;
  auto *in = add<PhSignalMixInputNode>(container);
  auto *zero = add<PhSignalConstantNode>(container);
  auto *divide = add<PhSignalDivideNode>(container);
  auto *out = add<PhSignalOutputNode>(container);

  wire(container, in, "out", divide, "a");
  wire(container, zero, "out", divide, "b");
  wire(container, divide, "out", out, "in");

  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;

  // An infinity does not stay local: it reaches the speakers and poisons
  // every filter it passes through on the way.
  const std::vector<float> result = run(build.program, {1.0f});
  EXPECT_FLOAT_EQ(result[0], 0.0f);
  EXPECT_TRUE(std::isfinite(result[0]));
}

// ── Time ────────────────────────────────────────────────────────────────────

TEST(PhSignalExpressionTest, ADelayIsExactlyOneSample) {
  PhGraphContainer container;
  auto *in = add<PhSignalMixInputNode>(container);
  auto *delay = add<PhSignalDelayNode>(container);
  auto *out = add<PhSignalOutputNode>(container);

  wire(container, in, "out", delay, "in");
  wire(container, delay, "out", out, "in");

  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;
  EXPECT_EQ(build.program.memorySlotCount, 1);

  const std::vector<float> result = run(build.program, {1.0f, 2.0f, 3.0f});
  EXPECT_FLOAT_EQ(result[0], 0.0f) << "nothing was there yet";
  EXPECT_FLOAT_EQ(result[1], 1.0f);
  EXPECT_FLOAT_EQ(result[2], 2.0f) << "one sample, not two";
}

TEST(PhSignalExpressionTest, FeedbackThroughADelayIsAFilter) {
  // y[n] = x[n] + 0.5 * y[n-1]. A chain refuses this shape outright; here the
  // cycle passes through a delay, which is what a delay is for.
  PhGraphContainer container;
  auto *in = add<PhSignalMixInputNode>(container);
  auto *delay = add<PhSignalDelayNode>(container);
  auto *half = add<PhSignalConstantNode>(container);
  half->setValue(0.5f);
  auto *scale = add<PhSignalMultiplyNode>(container);
  auto *sum = add<PhSignalAddNode>(container);
  auto *out = add<PhSignalOutputNode>(container);

  wire(container, delay, "out", scale, "a");
  wire(container, half, "out", scale, "b");
  wire(container, in, "out", sum, "a");
  wire(container, scale, "out", sum, "b");
  wire(container, sum, "out", delay, "in"); // the loop closes here
  wire(container, sum, "out", out, "in");

  PhSignalExpressionBuild build = compile(container);
  ASSERT_TRUE(build.error.empty()) << build.error;

  // An impulse decays by half each sample, which is the filter this describes.
  const std::vector<float> result =
      run(build.program, {1.0f, 0.0f, 0.0f, 0.0f, 0.0f});
  EXPECT_FLOAT_EQ(result[0], 1.0f);
  EXPECT_FLOAT_EQ(result[1], 0.5f);
  EXPECT_FLOAT_EQ(result[2], 0.25f);
  EXPECT_FLOAT_EQ(result[3], 0.125f);
}

TEST(PhSignalExpressionTest, ALoopWithNoDelayIsRefused) {
  PhGraphContainer container;
  auto *a = add<PhSignalNegateNode>(container);
  auto *b = add<PhSignalAbsoluteNode>(container);
  add<PhSignalOutputNode>(container);

  wire(container, a, "out", b, "in");
  wire(container, b, "out", a, "in");

  PhSignalExpressionBuild build = compile(container);
  EXPECT_NE(build.error.find("delay"), std::string::npos) << build.error;
}

// ── What it will not fold ───────────────────────────────────────────────────

TEST(PhSignalExpressionTest, ABlockProcessorCannotBeFolded) {
  PhGraphContainer container;
  add<PhSignalMixInputNode>(container);
  add<PhSignalGainNode>(container);
  add<PhSignalOutputNode>(container);

  // A gain has state measured in blocks and a ramp measured in samples of
  // wall clock; there is no honest place for it inside a per-sample loop.
  PhSignalExpressionBuild build = compile(container);
  EXPECT_NE(build.error.find("per-sample"), std::string::npos) << build.error;
}

TEST(PhSignalExpressionTest, AGroupWithNoOutputIsRefused) {
  PhGraphContainer container;
  add<PhSignalMixInputNode>(container);
  PhSignalExpressionBuild build = compile(container);
  EXPECT_FALSE(build.error.empty());
}

// ── A folded group inside a chain ───────────────────────────────────────────
//
// The two halves meeting: a chain of block processors, with one step that is a
// whole patch folded into a per-sample program.

TEST(PhSignalExpressionTest, AGroupIsOneStepOfTheChain) {
  PhGraphContainer root;
  auto *mix = add<PhSignalMixInputNode>(root);
  auto group = std::make_shared<PhContainerNode>("Fold");
  PhContainerNode *fold = group.get();
  root.addNode(std::move(group));
  auto *out = add<PhSignalOutputNode>(root);

  // The group's interface: signal in, signal out.
  fold->addSlot(PhGraphPortDirection::Input, "in", "signal");
  fold->addSlot(PhGraphPortDirection::Output, "out", "signal");

  // Inside: halve it, twice over, through two operators that could not be two
  // chain steps -- each needs two signals at once.
  auto *inside = fold->addNode(std::make_shared<PhSignalMixInputNode>());
  auto quarterNode = std::make_shared<PhSignalConstantNode>();
  quarterNode->setValue(0.25f);
  auto *quarter = fold->addNode(std::move(quarterNode));
  auto *multiply = fold->addNode(std::make_shared<PhSignalMultiplyNode>());
  auto *insideOut = fold->addNode(std::make_shared<PhSignalOutputNode>());

  ASSERT_NE(fold->container().connect(inside->findOutput("out"),
                                      multiply->findInput("a")),
            nullptr);
  ASSERT_NE(fold->container().connect(quarter->findOutput("out"),
                                      multiply->findInput("b")),
            nullptr);
  ASSERT_NE(fold->container().connect(multiply->findOutput("out"),
                                      insideOut->findInput("in")),
            nullptr);

  ASSERT_NE(root.connect(mix->findOutput("out"), fold->findInput("in")),
            nullptr);
  ASSERT_NE(root.connect(fold->findOutput("out"), out->findInput("in")),
            nullptr);

  PhAudioProcessSetup setup;
  setup.inputChannels = 1;
  setup.outputChannels = 1;
  setup.blockSize = 64;

  PhSignalChainBuild build = phBuildSignalChain(root, setup);
  ASSERT_TRUE(build.error.empty()) << build.error;
  ASSERT_NE(build.chain, nullptr);

  std::vector<float> io(4, 1.0f);
  build.chain->processInterleaved(io.data(), 1, 4);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 0.25f) << "the group ran as one step";
}

TEST(PhSignalExpressionTest, EditingInsideAGroupIsANewChain) {
  PhGraphContainer root;
  auto group = std::make_shared<PhContainerNode>("Fold");
  PhContainerNode *fold = group.get();
  root.addNode(std::move(group));
  fold->addSlot(PhGraphPortDirection::Output, "out", "signal");

  auto value = std::make_shared<PhSignalConstantNode>();
  PhSignalConstantNode *constant = value.get();
  fold->addNode(std::move(value));

  const uint64_t before = phSignalChainSignature(root);
  constant->setValue(0.5f);

  // Nothing in the root moved, but a group is folded whole, so a change
  // anywhere inside it is a different program. The same walk finds it -- which
  // is why the signature descends rather than trusting a flag.
  EXPECT_NE(phSignalChainSignature(root), before);
}

// What reads the rows does so before what writes them, wherever they are in the
// patch; but what waits for the writer reads what it wrote.
TEST(PhSignalExpressionTest, RowsAreReadBeforeTheyAreWritten) {
  for (const bool readerFirst : {true, false}) {
    auto table = std::make_shared<PhTableResource>();
    table->setTable("y\n0\n0\n");
    PhGraphContainer container;
    PhSignalReadRowNode *read = nullptr;
    if (readerFirst)
      read = add<PhSignalReadRowNode>(container);
    auto *in = add<PhSignalMixInputNode>(container);
    auto *write = add<PhSignalWriteRowNode>(container);
    if (!readerFirst)
      read = add<PhSignalReadRowNode>(container);
    auto *after = add<PhSignalReadRowNode>(container);
    auto *none = add<PhSignalConstantNode>(container);
    auto *times = add<PhSignalMultiplyNode>(container);
    auto *ten = add<PhSignalConstantNode>(container);
    ten->setValue(10.0f);
    auto *tenfold = add<PhSignalMultiplyNode>(container);
    auto *sum = add<PhSignalAddNode>(container);
    auto *out = add<PhSignalOutputNode>(container);
    for (PhSignalRowsNode *node :
         std::initializer_list<PhSignalRowsNode *>{read, write, after}) {
      node->setTable(table);
      node->setColumn("y");
    }
    wire(container, in, "out", write, "in");
    // Row 0, once it is written.
    wire(container, write, "out", times, "a");
    wire(container, none, "out", times, "b");
    wire(container, times, "out", after, "row");
    wire(container, after, "out", tenfold, "a");
    wire(container, ten, "out", tenfold, "b");
    wire(container, tenfold, "out", sum, "a");
    wire(container, read, "out", sum, "b");
    wire(container, sum, "out", out, "in");
    const PhSignalExpressionBuild build = compile(container);
    ASSERT_TRUE(build.error.empty()) << build.error;
    EXPECT_EQ(build.program.tables.size(), 1u) << "one for all three";
    EXPECT_EQ(run(build.program, {1, 2, 3}), (std::vector<float>{10, 21, 32}));
  }
}

// Its work is what it writes: it is there with nothing wired to what it gives.
TEST(PhSignalExpressionTest, AGroupThatWritesRowsRuns) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable("y\n0\n");
  PhGraphContainer root;
  auto *in = add<PhSignalMixInputNode>(root);
  auto group = std::make_shared<PhContainerNode>("Fold");
  PhContainerNode *fold = group.get();
  root.addNode(std::move(group));
  fold->addSlot(PhGraphPortDirection::Input, "in", "signal");
  auto node = std::make_shared<PhSignalWriteRowNode>();
  PhSignalWriteRowNode *write = node.get();
  fold->addNode(std::move(node));
  write->setTable(table);
  write->setColumn("y");
  const PhGraphPort *pin = fold->findInput("in");
  ASSERT_NE(pin, nullptr);
  PhGraphPort *inside = fold->proxyPort(*fold->slotForPort(pin->id()));
  ASSERT_NE(fold->container().connect(inside, write->findInput("in")), nullptr);
  ASSERT_NE(root.connect(in->findOutput("out"), fold->findInput("in")),
            nullptr);
  EXPECT_EQ(phSignalBuses(root), std::vector<std::string>{""});
  PhSignalChainBuild build = phBuildSignalChain(root, {});
  ASSERT_TRUE(build.error.empty()) << build.error;
  ASSERT_NE(build.chain, nullptr);
  std::vector<float> sound{0.5f, 0.5f, 0.25f, 0.25f};
  build.chain->processInterleaved(sound.data(), 2, 2);
  write->process();
  EXPECT_EQ(table->numbers("y"), std::vector<double>{0.25});
  EXPECT_EQ(sound[0], 0.5f) << "and the bus is as it was";
  // Many at once would write over one another.
  EXPECT_FALSE(phWhyNotVoice(root).empty());
}
