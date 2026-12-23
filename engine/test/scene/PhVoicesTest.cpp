// Chords: the contents of a Voices once for each note, and groups whose nodes
// are in the chain as if they were not in one.

#include <audio/dsp/PhAudioChain.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/music/PhNoteBridgeNodes.hpp>
#include <graph/nodes/music/PhVoiceSignalNodes.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/nodes/signal/PhSignalDelayLineNode.hpp>
#include <graph/nodes/signal/PhSignalEnvelopeNode.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalMeterNodes.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
using Type = PhAudioEventType;

// Plays what it is told to, by the frame of the mix.
class Player : public PhSignalGraphNode {
public:
  struct Played {
    int64_t frame = 0;
    PhAudioEvent event;
  };
  std::shared_ptr<std::vector<Played>> score =
      std::make_shared<std::vector<Played>>();

  Player() { addEventOutput("notes"); }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<std::vector<Played>> score;
      void process(const PhAudioProcessBlock &block) override {
        for (Played played : *score)
          if (const int64_t at = played.frame - block.transport.frame;
              at >= 0 && at < block.frames) {
            played.event.offset = static_cast<int>(at);
            block.eventsOut()->add(played.event);
          }
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->score = score;
    return processor;
  }
  void add(int64_t frame, Type type, uint32_t note, int number, float value,
           int channel = 1) {
    PhAudioEvent event;
    event.type = type;
    event.note = note;
    event.number = static_cast<int16_t>(number);
    event.value = value;
    event.channel = static_cast<int16_t>(channel);
    score->push_back({frame, event});
  }
  void on(int64_t frame, uint32_t note, int number, int channel = 1) {
    add(frame, Type::NoteOn, note, number, 1.0f, channel);
  }
  void off(int64_t frame, uint32_t note, int number, int channel = 1) {
    add(frame, Type::NoteOff, note, number, 0.0f, channel);
  }
};

struct Patch {
  PhGraphContainer container;
  PhAudioTransport now;
  std::unique_ptr<PhAudioChain> chain;
  std::string error;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(container.connect(from->findOutput(output), to->findInput(input)),
              nullptr);
  }
  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    error = build.error;
    if (!build.chain)
      return;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // Both channels, one after the other in each frame.
  std::vector<float> play(int64_t frames, int block = 512) {
    if (!chain)
      compile();
    std::vector<float> sound;
    while (chain && frames > 0) {
      const int n = static_cast<int>(std::min<int64_t>(frames, block));
      std::vector<float> io(static_cast<size_t>(n) * 2);
      chain->processInterleaved(io.data(), 2, n, now);
      sound.insert(sound.end(), io.begin(), io.end());
      now = now.after(n);
      frames -= n;
    }
    return sound;
  }
};

template <typename T> T *nodeOf(PhContainerNode &group) {
  for (PhGraphNode *node : group.container().nodes())
    if (auto *found = dynamic_cast<T *>(node))
      return found;
  return nullptr;
}
template <typename T> T *addTo(PhContainerNode &group) {
  return static_cast<T *>(group.addNode(std::make_shared<T>()));
}
void wireIn(PhContainerNode &group, PhGraphNode *from, const char *output,
            PhGraphNode *to, const char *input) {
  ASSERT_NE(
      group.container().connect(from->findOutput(output), to->findInput(input)),
      nullptr)
      << output << " to " << input;
}

double hertz(int number) { return 440.0 * std::exp2((number - 69) / 12.0); }

// How much of `frequency` there is in the left channel, as an amplitude.
double strength(const std::vector<float> &sound, double frequency,
                size_t from = 0) {
  double re = 0.0;
  double im = 0.0;
  const size_t frames = sound.size() / 2;
  for (size_t f = from; f < frames; ++f) {
    const double angle = 2.0 * std::numbers::pi * frequency * f / kRate;
    re += sound[f * 2] * std::cos(angle);
    im += sound[f * 2] * std::sin(angle);
  }
  return 2.0 * std::hypot(re, im) / static_cast<double>(frames - from);
}
double loudest(const std::vector<float> &sound, size_t channel = 0) {
  double most = 0.0;
  for (size_t i = channel; i < sound.size(); i += 2)
    most = std::max(most, std::abs(static_cast<double>(sound[i])));
  return most;
}

// A sine for each note, on for as long as it is held, with the release given.
struct Instrument : Patch {
  Player *player = nullptr;
  PhVoicesNode *voices = nullptr;
  PhNotesToSignalNode *notes = nullptr;
  PhSignalOscillatorNode *oscillator = nullptr;
  PhSignalEnvelopeNode *envelope = nullptr;
  PhSignalMultiplyNode *shaped = nullptr;

  explicit Instrument(float release = 0.01f) {
    player = add<Player>();
    voices = add<PhVoicesNode>();
    auto *out = add<PhSignalOutputNode>();
    notes = addTo<PhNotesToSignalNode>(*voices);
    oscillator = addTo<PhSignalOscillatorNode>(*voices);
    oscillator->setFrequency(0.0f);
    oscillator->setAmplitude(0.1f);
    envelope = addTo<PhSignalEnvelopeNode>(*voices);
    envelope->setAttack(0.001f);
    envelope->setSustain(1.0f);
    envelope->setRelease(release);
    shaped = addTo<PhSignalMultiplyNode>(*voices);
    auto *in = nodeOf<PhGraphInputNode>(*voices);
    auto *result = nodeOf<PhGraphOutputNode>(*voices);
    wireIn(*voices, in, "notes", notes, "notes");
    wireIn(*voices, notes, "frequency", oscillator, "fm");
    wireIn(*voices, notes, "gate", envelope, "gate");
    wireIn(*voices, oscillator, "out", shaped, "a");
    wireIn(*voices, envelope, "out", shaped, "b");
    wireIn(*voices, shaped, "out", result, "out");
    wire(player, "notes", voices, "notes");
    wire(voices, "out", out, "in");
  }
};

} // namespace

TEST(PhVoicesTest, AChordIsAllOfItsNotes) {
  Instrument patch;
  patch.player->on(100, 1, 60);
  patch.player->on(100, 2, 64);
  patch.player->on(100, 3, 67);
  const auto sound = patch.play(kRate);
  ASSERT_EQ(patch.error, "");
  for (const int number : {60, 64, 67})
    EXPECT_NEAR(strength(sound, hertz(number), 4800), 0.1, 0.01) << number;
  EXPECT_LT(strength(sound, hertz(62), 4800), 0.01);
  EXPECT_EQ(patch.voices->playing(), 3);
}

TEST(PhVoicesTest, ItSoundsTheSameWhateverTheBlocksAre) {
  std::vector<std::vector<float>> sounds;
  for (const int block : {512, 128, 37}) {
    Instrument patch;
    patch.player->on(100, 1, 60);
    patch.player->on(777, 2, 64);
    patch.player->off(5000, 1, 60);
    sounds.push_back(patch.play(9000, block));
  }
  for (size_t i = 0; i < sounds[0].size(); ++i) {
    ASSERT_NEAR(sounds[0][i], sounds[1][i], 1e-5) << i;
    ASSERT_NEAR(sounds[0][i], sounds[2][i], 1e-5) << i;
  }
}

TEST(PhVoicesTest, AVoiceRestsOnceItsNoteHasFaded) {
  Instrument patch(0.05f);
  patch.voices->setTail(0.05f);
  patch.player->on(0, 1, 60);
  patch.player->off(4800, 1, 60);
  patch.play(4800);
  EXPECT_EQ(patch.voices->playing(), 1);
  patch.play(2400);
  EXPECT_EQ(patch.voices->playing(), 1) << "it is still fading";
  EXPECT_LT(loudest(patch.play(kRate)), 0.01);
  EXPECT_EQ(patch.voices->playing(), 0);

  patch.player->on(patch.now.frame + 10, 2, 64);
  EXPECT_NEAR(strength(patch.play(kRate), hertz(64), 4800), 0.1, 0.01)
      << "and plays again";
}

TEST(PhVoicesTest, ANoteTooManyTakesTheOldest) {
  Instrument patch;
  patch.voices->setVoices(2);
  patch.player->on(0, 1, 60);
  patch.player->on(100, 2, 64);
  patch.player->on(4800, 3, 67);
  auto sound = patch.play(kRate);
  EXPECT_LT(strength(sound, hertz(60), 9600), 0.01);
  EXPECT_NEAR(strength(sound, hertz(64), 9600), 0.1, 0.01);
  EXPECT_NEAR(strength(sound, hertz(67), 9600), 0.1, 0.01);

  // The end of the one that was taken ends nobody else.
  patch.player->off(patch.now.frame, 1, 60);
  EXPECT_NEAR(strength(patch.play(kRate), hertz(67)), 0.1, 0.01);

  Instrument polite;
  polite.voices->setVoices(2);
  polite.voices->setStealing(PhVoiceStealing::None);
  polite.player->on(0, 1, 60);
  polite.player->on(100, 2, 64);
  polite.player->on(4800, 3, 67);
  sound = polite.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 9600), 0.1, 0.01);
  EXPECT_LT(strength(sound, hertz(67), 9600), 0.01);
}

TEST(PhVoicesTest, AFadingVoiceIsTakenBeforeOneThatIsHeld) {
  Instrument patch(2.0f);
  patch.voices->setVoices(2);
  patch.player->on(0, 1, 60);
  patch.player->on(100, 2, 64);
  patch.player->off(4000, 2, 64);
  patch.player->on(4800, 3, 67);
  const auto sound = patch.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 9600), 0.1, 0.01);
  EXPECT_LT(strength(sound, hertz(64), 9600), 0.01);
  EXPECT_NEAR(strength(sound, hertz(67), 9600), 0.1, 0.01);
}

TEST(PhVoicesTest, ThePedalHoldsWhatIsLetGoOf) {
  Instrument patch;
  patch.player->on(0, 1, 60);
  patch.player->add(1000, Type::Control, 0, 64, 1.0f);
  patch.player->off(2000, 1, 60);
  EXPECT_NEAR(strength(patch.play(kRate), hertz(60), 4800), 0.1, 0.01);
  patch.player->add(patch.now.frame, Type::Control, 0, 64, 0.0f);
  patch.play(4800);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3) << "until it is lifted";

  Instrument without;
  without.voices->setPedal(false);
  without.player->on(0, 1, 60);
  without.player->add(1000, Type::Control, 0, 64, 1.0f);
  without.player->off(2000, 1, 60);
  without.play(9600);
  EXPECT_LT(loudest(without.play(4800)), 1e-3);
}

TEST(PhVoicesTest, TheMiddlePedalHoldsOnlyWhatIsOn) {
  Instrument patch;
  patch.player->on(0, 1, 60);
  patch.player->add(1000, Type::Control, 0, 66, 1.0f);
  patch.player->on(2000, 2, 64);
  patch.player->off(3000, 1, 60);
  patch.player->off(3000, 2, 64);
  auto sound = patch.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 9600), 0.1, 0.01);
  EXPECT_LT(strength(sound, hertz(64), 9600), 0.01);

  // The other pedal comes and goes, and it is still held.
  const int64_t now = patch.now.frame;
  patch.player->add(now, Type::Control, 0, 64, 1.0f);
  patch.player->add(now + 1000, Type::Control, 0, 64, 0.0f);
  sound = patch.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 9600), 0.1, 0.01);
  patch.player->add(patch.now.frame, Type::Control, 0, 66, 0.0f);
  patch.play(4800);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
}

TEST(PhVoicesTest, AKeyStillDownOutlastsTheMiddlePedal) {
  Instrument patch;
  patch.player->on(0, 1, 60);
  patch.player->add(1000, Type::Control, 0, 66, 1.0f);
  patch.player->add(2000, Type::Control, 0, 66, 0.0f);
  EXPECT_NEAR(strength(patch.play(kRate), hertz(60), 4800), 0.1, 0.01);
  patch.player->off(patch.now.frame, 1, 60);
  patch.play(4800);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
}

TEST(PhVoicesTest, TheSoftPedalMakesNotesSofter) {
  // What comes out is how hard the note is.
  const auto level = [](bool pedal) {
    Patch patch;
    auto *player = patch.add<Player>();
    auto *voices = patch.add<PhVoicesNode>();
    auto *notes = addTo<PhNotesToSignalNode>(*voices);
    wireIn(*voices, nodeOf<PhGraphInputNode>(*voices), "notes", notes, "notes");
    wireIn(*voices, notes, "velocity", nodeOf<PhGraphOutputNode>(*voices),
           "out");
    patch.wire(player, "notes", voices, "notes");
    patch.wire(voices, "out", patch.add<PhSignalOutputNode>(), "in");
    voices->setPedal(pedal);
    player->add(0, Type::Control, 0, 67, 1.0f);
    player->on(100, 1, 60);
    return loudest(patch.play(4800));
  };
  EXPECT_NEAR(level(true) / level(false), 2.0 / 3.0, 0.01);
}

TEST(PhVoicesTest, ThePedalIsThatOfItsChannel) {
  Instrument patch;
  patch.player->add(0, Type::Control, 0, 64, 1.0f, 2);
  patch.player->on(10, 1, 60, 1);
  patch.player->on(10, 2, 64, 2);
  patch.player->off(2000, 1, 60, 1);
  patch.player->off(2000, 2, 64, 2);
  const auto sound = patch.play(kRate);
  EXPECT_LT(strength(sound, hertz(60), 9600), 0.01);
  EXPECT_NEAR(strength(sound, hertz(64), 9600), 0.1, 0.01);
}

TEST(PhVoicesTest, SilenceEndsEveryNote) {
  Instrument patch;
  for (uint32_t i = 0; i < 6; ++i)
    patch.player->on(0, i + 1, 60 + static_cast<int>(i));
  patch.player->add(4800, Type::Control, 0, 64, 1.0f);
  patch.player->add(9600, Type::Silence, 0, 0, 0.0f);
  patch.play(14400);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
  patch.play(kRate);
  EXPECT_EQ(patch.voices->playing(), 0);
}

TEST(PhVoicesTest, WhatBeginsAsEverythingIsSilencedEnds) {
  Instrument patch;
  // All on one sample, the short note between the long one and the silence.
  patch.player->on(100, 1, 60);
  patch.player->on(100, 2, 64);
  patch.player->off(100, 2, 64);
  patch.player->add(100, Type::Silence, 0, 0, 0.0f);
  patch.play(9600);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
}

TEST(PhVoicesTest, EachNoteIsBentByItsOwnChannel) {
  Instrument patch;
  patch.notes->setBendRange(12.0f);
  // Before its note, while the voice rests: it is told as it wakes.
  patch.player->add(0, Type::PitchBend, 0, 0, 1.0f, 2);
  patch.player->on(1000, 1, 60, 1);
  patch.player->on(1000, 2, 64, 2);
  const auto sound = patch.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 4800), 0.1, 0.01);
  EXPECT_NEAR(strength(sound, hertz(76), 4800), 0.1, 0.01);
  EXPECT_LT(strength(sound, hertz(64), 4800), 0.01);
}

TEST(PhVoicesTest, EachNoteHasItsOwnPressure) {
  Patch patch;
  auto *player = patch.add<Player>();
  auto *voices = patch.add<PhVoicesNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  voices->setApart(true);
  voices->setVoices(2);
  auto *pressure = addTo<PhControlToSignalNode>(*voices);
  pressure->setControl(PhPlayedControl::Pressure);
  pressure->setInitial(0.25f);
  pressure->setSmoothing(0.0f);
  wireIn(*voices, nodeOf<PhGraphInputNode>(*voices), "notes", pressure,
         "notes");
  wireIn(*voices, pressure, "out", nodeOf<PhGraphOutputNode>(*voices), "out");
  patch.wire(player, "notes", voices, "notes");
  patch.wire(voices, "out", out, "in");
  player->on(0, 1, 60);
  player->on(0, 2, 64);
  player->add(100, Type::Pressure, 2, 64, 0.75f);
  const auto sound = patch.play(200);
  ASSERT_EQ(patch.error, "");
  EXPECT_FLOAT_EQ(sound[199 * 2], 0.25f);
  EXPECT_FLOAT_EQ(sound[99 * 2 + 1], 0.25f);
  EXPECT_FLOAT_EQ(sound[100 * 2 + 1], 0.75f) << "on its sample";

  player->off(300, 2, 64);
  player->on(400, 3, 67);
  EXPECT_FLOAT_EQ(patch.play(300)[299 * 2 + 1], 0.0f)
      << "the next note is not pressed for it";
}

TEST(PhVoicesTest, ApartEachVoiceHasAChannel) {
  Instrument patch;
  patch.voices->setVoices(2);
  patch.voices->setApart(true);
  patch.player->on(0, 1, 60);
  patch.player->on(0, 2, 64);
  const auto sound = patch.play(kRate);
  EXPECT_NEAR(strength(sound, hertz(60), 4800), 0.1, 0.01);
  EXPECT_LT(strength(sound, hertz(64), 4800), 0.01) << "it is on the right";
  std::vector<float> right(sound.begin() + 1, sound.end());
  right.push_back(0.0f);
  EXPECT_NEAR(strength(right, hertz(64), 4800), 0.1, 0.01);
}

TEST(PhVoicesTest, WithNoNotesAllOfThemPlay) {
  Patch patch;
  auto *voices = patch.add<PhVoicesNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  nodeOf<PhGraphInputNode>(*voices)->setParameters({"in (signal)"});
  voices->setVoices(4);
  auto *number = addTo<PhVoiceNumberNode>(*voices);
  auto *sum = addTo<PhSignalAddNode>(*voices);
  wireIn(*voices, number, "number", sum, "a");
  wireIn(*voices, nodeOf<PhGraphInputNode>(*voices), "in", sum, "b");
  wireIn(*voices, sum, "out", nodeOf<PhGraphOutputNode>(*voices), "out");
  auto *half = patch.add<PhSignalConstantNode>();
  half->setValue(0.5f);
  patch.wire(half, "out", voices, "in");
  patch.wire(voices, "out", out, "in");
  EXPECT_FLOAT_EQ(patch.play(10)[18], 1 + 2 + 3 + 4 + 4 * 0.5f);
}

TEST(PhVoicesTest, NoiseIsNotTheSameInTwoVoices) {
  Patch patch;
  auto *voices = patch.add<PhVoicesNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  nodeOf<PhGraphInputNode>(*voices)->setParameters({});
  voices->setVoices(2);
  voices->setApart(true);
  auto *noise = addTo<PhSignalNoiseNode>(*voices);
  wireIn(*voices, noise, "out", nodeOf<PhGraphOutputNode>(*voices), "out");
  patch.wire(voices, "out", out, "in");
  const auto sound = patch.play(kRate);
  double together = 0.0;
  double alone = 0.0;
  for (size_t f = 0; f < sound.size(); f += 2) {
    together += sound[f] * sound[f + 1];
    alone += sound[f] * sound[f];
  }
  EXPECT_GT(alone, 100.0);
  EXPECT_LT(std::abs(together / alone), 0.05);
}

TEST(PhVoicesTest, AnEditLeavesTheNotesOn) {
  Instrument patch;
  patch.player->on(0, 1, 60);
  patch.player->on(0, 2, 64);
  const auto before = patch.play(4800);
  patch.oscillator->setWaveform(PhSignalWaveform::Triangle);
  patch.compile();
  EXPECT_GT(strength(patch.play(kRate), hertz(64)), 0.07);
  // More voices: those there were go on, and the ends reach them.
  patch.voices->setVoices(12);
  patch.compile();
  const auto after = patch.play(4800);
  EXPECT_GT(strength(after, hertz(60)), 0.07);
  patch.player->off(patch.now.frame, 1, 60);
  patch.player->off(patch.now.frame, 2, 64);
  patch.play(9600);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
}

TEST(PhVoicesTest, WhatIsUnpluggedLetsGo) {
  Instrument patch;
  patch.player->on(0, 1, 60);
  patch.play(4800);
  for (PhGraphConnection *conn :
       patch.container.connectionsForNode(patch.player))
    patch.container.removeConnection(conn);
  patch.compile();
  patch.play(9600);
  EXPECT_LT(loudest(patch.play(4800)), 1e-3);
}

TEST(PhVoicesTest, WhatListensDoesNotGoInAVoice) {
  Instrument patch;
  EXPECT_NE(patch.voices->status().severity, PhSeverity::Error);
  addTo<PhSignalOutputNode>(*patch.voices);
  EXPECT_EQ(patch.voices->status().severity, PhSeverity::Error);
  patch.compile();
  EXPECT_NE(patch.error, "");
}

TEST(PhVoicesTest, ItIsSavedWithWhatIsInIt) {
  PhGraphScene scene;
  auto made = std::make_shared<PhVoicesNode>();
  made->setVoices(5);
  made->setStealing(PhVoiceStealing::Quietest);
  addTo<PhNotesToSignalNode>(*made);
  scene.graph().addNode(made);
  const std::string id = made->id();
  const PhArchive saved = PhGraphArchive::saveNode(*made);
  const auto loaded = std::dynamic_pointer_cast<PhVoicesNode>(
      PhGraphArchive::createNode(saved));
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->voices(), 5);
  EXPECT_EQ(loaded->stealing(), PhVoiceStealing::Quietest);
  EXPECT_NE(nodeOf<PhNotesToSignalNode>(*loaded), nullptr);
  ASSERT_NE(loaded->findInput("notes"), nullptr);
  EXPECT_NE(loaded->slotForPort(loaded->findInput("notes")->id()), nullptr);
}

// --- Groups -----------------------------------------------------------------

TEST(PhVoicesTest, AGroupsNodesAreInTheChainAsIfHere) {
  Patch patch;
  auto *mix = patch.add<PhSignalMixInputNode>();
  auto *group = patch.add<PhGroupNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  nodeOf<PhGraphInputNode>(*group)->setParameters({"in (signal)"});
  nodeOf<PhGraphOutputNode>(*group)->setResults({"out (signal)"});
  auto *delay = addTo<PhSignalDelayLineNode>(*group);
  delay->setTime(10.0f / kRate);
  // And one in it, with a processor of its own.
  auto *inner = static_cast<PhGroupNode *>(
      group->addNode(std::make_shared<PhGroupNode>()));
  nodeOf<PhGraphInputNode>(*inner)->setParameters({"in (signal)"});
  nodeOf<PhGraphOutputNode>(*inner)->setResults({"out (signal)"});
  auto *gain = addTo<PhSignalGainNode>(*inner);
  wireIn(*inner, nodeOf<PhGraphInputNode>(*inner), "in", gain, "in");
  wireIn(*inner, gain, "out", nodeOf<PhGraphOutputNode>(*inner), "out");
  wireIn(*group, nodeOf<PhGraphInputNode>(*group), "in", delay, "in");
  wireIn(*group, delay, "out", inner, "in");
  wireIn(*group, inner, "out", nodeOf<PhGraphOutputNode>(*group), "out");
  patch.wire(mix, "out", group, "in");
  patch.wire(group, "out", out, "in");
  patch.compile();
  ASSERT_EQ(patch.error, "");
  std::vector<float> io(64, 0.0f);
  io[0] = 0.5f;
  patch.chain->processInterleaved(io.data(), 2, 32);
  EXPECT_NEAR(io[20], 0.5f, 1e-4) << "ten frames on";
  EXPECT_NEAR(io[0], 0.0f, 1e-4);

  const uint64_t before = phSignalChainSignature(patch.container);
  addTo<PhSignalGainNode>(*inner);
  EXPECT_NE(phSignalChainSignature(patch.container), before);
}

TEST(PhVoicesTest, ALoopMayRunThroughAGroup) {
  Patch patch;
  auto *mix = patch.add<PhSignalMixInputNode>();
  auto *group = patch.add<PhGroupNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  nodeOf<PhGraphInputNode>(*group)->setParameters({"in (signal)"});
  nodeOf<PhGraphOutputNode>(*group)->setResults({"out (signal)"});
  auto *delay = addTo<PhSignalDelayLineNode>(*group);
  delay->setTime(1000.0f / kRate);
  wireIn(*group, nodeOf<PhGraphInputNode>(*group), "in", delay, "in");
  wireIn(*group, delay, "out", nodeOf<PhGraphOutputNode>(*group), "out");
  auto *sum = patch.add<PhSignalAddNode>();
  auto *half = patch.add<PhSignalConstantNode>();
  half->setValue(0.5f);
  auto *less = patch.add<PhSignalMultiplyNode>();
  patch.wire(mix, "out", sum, "a");
  patch.wire(sum, "out", group, "in");
  patch.wire(group, "out", less, "a");
  patch.wire(half, "out", less, "b");
  patch.wire(less, "out", sum, "b");
  patch.wire(group, "out", out, "in");
  patch.compile();
  ASSERT_EQ(patch.error, "");
  std::vector<float> io(8000, 0.0f);
  io[0] = io[1] = 0.8f;
  patch.chain->processInterleaved(io.data(), 2, 4000);
  EXPECT_NEAR(io[2000], 0.8f, 1e-3);
  EXPECT_NEAR(io[4000], 0.4f, 1e-3);
  EXPECT_NEAR(io[6000], 0.2f, 1e-3);
}

TEST(PhVoicesTest, AWholePatchMayBeInAGroup) {
  Patch patch;
  auto *player = patch.add<Player>();
  auto *group = patch.add<PhGroupNode>();
  nodeOf<PhGraphInputNode>(*group)->setParameters({"notes (events)"});
  auto *notes = addTo<PhNotesToSignalNode>(*group);
  auto *oscillator = addTo<PhSignalOscillatorNode>(*group);
  oscillator->setFrequency(0.0f);
  auto *shaped = addTo<PhSignalMultiplyNode>(*group);
  auto *out = addTo<PhSignalOutputNode>(*group);
  wireIn(*group, nodeOf<PhGraphInputNode>(*group), "notes", notes, "notes");
  wireIn(*group, notes, "frequency", oscillator, "fm");
  wireIn(*group, oscillator, "out", shaped, "a");
  wireIn(*group, notes, "gate", shaped, "b");
  wireIn(*group, shaped, "out", out, "in");
  patch.wire(player, "notes", group, "notes");
  EXPECT_EQ(phSignalBuses(patch.container).size(), 1u);
  player->on(0, 1, 69);
  EXPECT_NEAR(strength(patch.play(kRate), 440.0), 0.5, 0.01);
}

// --- Notes to Signal --------------------------------------------------------

TEST(PhVoicesTest, ANoteThatBeginsAsAnotherEndsIsHeardToBegin) {
  Patch patch;
  auto *player = patch.add<Player>();
  auto *notes = patch.add<PhNotesToSignalNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  patch.wire(player, "notes", notes, "notes");
  patch.wire(notes, "gate", out, "in");
  player->on(0, 1, 60);
  player->off(100, 1, 60);
  player->on(100, 2, 60);
  const auto sound = patch.play(200);
  EXPECT_EQ(sound[99 * 2], 1.0f);
  EXPECT_EQ(sound[100 * 2], 0.0f) << "for a sample";
  EXPECT_EQ(sound[101 * 2], 1.0f);
}
