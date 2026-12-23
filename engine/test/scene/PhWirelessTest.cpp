// Send and Receive: wires that are not drawn, for values, pulses, sound and
// notes; and a table read as sound.

#include <audio/dsp/PhAudioChain.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/flow/PhWirelessNodes.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalTableNode.hpp>
#include <resource/control/PhTableResource.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr double kStep = 1.0 / 60.0;
constexpr int kRate = 48000;

template <typename T>
T *end(PhGraphScene &scene, const char *name,
       PhWirelessKind kind = PhWirelessKind::Value) {
  auto *node = add<T>(scene);
  node->setChannel(name);
  node->setCarries(kind);
  return node;
}
template <typename T> T *into(PhGroupNode &group, std::shared_ptr<T> node) {
  return static_cast<T *>(group.addNode(std::move(node)));
}

// What it was last given, as one on the way sees it.
class Seen : public PhGraphNode {
public:
  Seen() {
    setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
    addInput("in", "any");
  }
  void process() override { last = findInput("in")->value(); }
  PhVariant last;
};

// What the graph's sound is, the left channel.
std::vector<float> played(PhGraphScene &scene, int frames,
                          std::string *error = nullptr) {
  PhAudioProcessSetup setup;
  setup.sampleRate = kRate;
  PhSignalChainBuild build =
      phBuildSignalChain(scene.graph().rootContainer(), setup);
  if (error)
    *error = build.error;
  std::vector<float> left;
  if (!build.chain)
    return left;
  PhAudioTransport now;
  while (frames > 0) {
    std::vector<float> io(1024);
    build.chain->processInterleaved(io.data(), 2, 512, now);
    now = now.after(512);
    for (size_t i = 0; i < 512; ++i)
      left.push_back(io[i * 2]);
    frames -= 512;
  }
  return left;
}
float loudest(const std::vector<float> &sound) {
  float most = 0.0f;
  for (const float each : sound)
    most = std::max(most, std::abs(each));
  return most;
}

class PhWirelessTest : public PhGraphAssetsTest {
protected:
  static int countOf(const PhGraphNode *counter) {
    const PhVariant &count = counter->findOutput("count")->value();
    return count.isValid() ? static_cast<int>(count.toReal()) : 0;
  }
  PhGraphScene scene;
};

} // namespace

TEST_F(PhWirelessTest, AValueArrivesTheSameFrame) {
  // The reader is there before what it reads.
  auto *receive = end<PhReceiveNode>(scene, "speed");
  auto *sum = add<Seen>(scene);
  auto *value = add<PhValueNode>(scene);
  auto *send = end<PhSendNode>(scene, "speed");
  wire(scene, receive, "out", sum, "in");
  wire(scene, value, "out", send, "in");
  value->setValue(3.0);
  scene.start();
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(sum->last.toReal(), 3.0);
  value->setValue(4.0);
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(sum->last.toReal(), 4.0);
  EXPECT_EQ(send->status().severity, PhSeverity::Ok);
  EXPECT_EQ(receive->channelOptions(), "speed\n");
  receive->setChannel("other");
  EXPECT_EQ(receive->status().severity, PhSeverity::Warning);
  EXPECT_EQ(send->status().severity, PhSeverity::Warning);
  scene.stop();
}

TEST_F(PhWirelessTest, APulseReachesAllThatReceiveIt) {
  auto *send = end<PhSendNode>(scene, "go", PhWirelessKind::Pulse);
  end<PhSendNode>(scene, "go", PhWirelessKind::Pulse); // never pulsed
  auto *a = add<PhPulseCountNode>(scene);
  auto *b = add<PhPulseCountNode>(scene);
  wire(scene, end<PhReceiveNode>(scene, "go", PhWirelessKind::Pulse), "out", a,
       "in");
  wire(scene, end<PhReceiveNode>(scene, "go", PhWirelessKind::Pulse), "out", b,
       "in");
  auto pulser = std::make_shared<PhGraphNode>();
  pulser->addExecOutput("out");
  auto *source = scene.graph().addNode(std::move(pulser));
  wire(scene, source, "out", send, "in");
  scene.start();
  scene.update(kStep);
  EXPECT_EQ(countOf(a), 0);
  source->trigger("out");
  scene.update(kStep);
  scene.update(kStep);
  EXPECT_EQ(countOf(a), 1);
  EXPECT_EQ(countOf(b), 1);
  scene.stop();
}

TEST_F(PhWirelessTest, ItGoesIntoAGroupAndOut) {
  auto *value = add<PhValueNode>(scene);
  auto *send = end<PhSendNode>(scene, "in");
  wire(scene, value, "out", send, "in");
  auto *group = add<PhGroupNode>(scene);
  auto receive = std::make_shared<PhReceiveNode>();
  receive->setChannel("in");
  auto again = std::make_shared<PhSendNode>();
  again->setChannel("back");
  auto *inside = into(*group, receive);
  auto *outside = into(*group, again);
  ASSERT_NE(group->container().connect(inside->findOutput("out"),
                                       outside->findInput("in")),
            nullptr);
  auto *back = end<PhReceiveNode>(scene, "back");
  auto *result = add<Seen>(scene);
  wire(scene, back, "out", result, "in");
  value->setValue(6.0);
  scene.start();
  scene.update(kStep);
  EXPECT_DOUBLE_EQ(result->last.toReal(), 6.0);
  scene.stop();
}

TEST_F(PhWirelessTest, ALoopIsNoEndlessOne) {
  auto *receive = end<PhReceiveNode>(scene, "loop");
  auto *send = end<PhSendNode>(scene, "loop");
  wire(scene, receive, "out", send, "in");
  scene.start();
  for (int i = 0; i < 5; ++i)
    scene.update(kStep);
  scene.stop();

  PhGraphScene sound;
  auto *from = end<PhReceiveNode>(sound, "loop", PhWirelessKind::Signal);
  auto *to = end<PhSendNode>(sound, "loop", PhWirelessKind::Signal);
  auto *gain = add<PhSignalGainNode>(sound);
  wire(sound, from, "out", gain, "in");
  wire(sound, gain, "out", to, "in");
  wire(sound, gain, "out", add<PhSignalOutputNode>(sound), "in");
  std::string error;
  EXPECT_FLOAT_EQ(loudest(played(sound, 512, &error)), 0.0f);
  EXPECT_FALSE(error.empty()) << "sound needs a Delay Line to go round";
}

TEST_F(PhWirelessTest, SoundOfSeveralIsAddedUp) {
  const auto oscillator = [&](float amplitude) {
    auto *made = add<PhSignalOscillatorNode>(scene);
    made->setFrequency(1000.0f);
    made->setAmplitude(amplitude);
    auto *send = end<PhSendNode>(scene, "mix", PhWirelessKind::Signal);
    wire(scene, made, "out", send, "in");
  };
  auto *receive = end<PhReceiveNode>(scene, "mix", PhWirelessKind::Signal);
  wire(scene, receive, "out", add<PhSignalOutputNode>(scene), "in");
  EXPECT_FLOAT_EQ(loudest(played(scene, 4096)), 0.0f);
  oscillator(0.25f);
  EXPECT_NEAR(loudest(played(scene, 4096)), 0.25f, 0.01f);
  const uint64_t before = phSignalChainSignature(scene.graph().rootContainer());
  oscillator(0.5f);
  EXPECT_NEAR(loudest(played(scene, 4096)), 0.75f, 0.01f);
  EXPECT_NE(phSignalChainSignature(scene.graph().rootContainer()), before);
  receive->setChannel("elsewhere");
  EXPECT_FLOAT_EQ(loudest(played(scene, 4096)), 0.0f);
}

TEST_F(PhWirelessTest, ATableIsAWaveform) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable("y\n0\n1\n0\n-1\n");
  auto *phasor = add<PhSignalPhasorNode>(scene);
  phasor->setFrequency(480.0f); // 100 frames
  auto *read = add<PhSignalTableNode>(scene);
  read->setTable(PhRef<PhTableResource>(table));
  read->setColumn("y");
  read->setWrap(true);
  read->setSmooth(false);
  auto *out = add<PhSignalOutputNode>(scene);
  wire(scene, phasor, "out", read, "at");
  wire(scene, read, "out", out, "in");
  scene.start();
  scene.update(kStep);
  auto sound = played(scene, 1024);
  ASSERT_GE(sound.size(), 1000u);
  EXPECT_NEAR(*std::ranges::max_element(sound), 1.0f, 0.05f);
  EXPECT_NEAR(*std::ranges::min_element(sound), -1.0f, 0.05f);
  EXPECT_NEAR(sound[600], sound[700], 0.02f) << "a hundred frames a turn";

  // Written to, it is the same chain that sounds different.
  const uint64_t before = phSignalChainSignature(scene.graph().rootContainer());
  table->setValue(1, "y", 0.5);
  scene.update(kStep);
  EXPECT_EQ(phSignalChainSignature(scene.graph().rootContainer()), before);
  sound = played(scene, 1024);
  EXPECT_NEAR(*std::ranges::max_element(sound), 0.5f, 0.05f);
  table->addRow(*phValueFromJson("[0]"));
  scene.update(kStep);
  EXPECT_NE(phSignalChainSignature(scene.graph().rootContainer()), before);
  read->setColumn("gone");
  scene.update(kStep);
  EXPECT_NE(read->status().severity, PhSeverity::Ok);
  scene.stop();
}
