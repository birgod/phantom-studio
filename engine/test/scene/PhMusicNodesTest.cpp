// Music in time: the clock, the notes on their samples, and the nodes that
// play them, whatever the blocks are and whatever is edited meanwhile.

#include <PhEngine.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/PhBeatWait.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/PhMusicalScale.hpp>
#include <audio/PhMusicalText.hpp>
#include <audio/PhMusicalTransport.hpp>
#include <audio/PhNoteClip.hpp>
#include <audio/PhScoreFollower.hpp>
#include <audio/PhTapTempo.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioNotes.hpp>
#include <audio/plugin/PhAudioPluginMidi.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/audio/PhBeatTrackerNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/music/PhClockNodes.hpp>
#include <graph/nodes/music/PhExpressiveNotesNode.hpp>
#include <graph/nodes/music/PhNoteBridgeNodes.hpp>
#include <graph/nodes/music/PhNoteClipNodes.hpp>
#include <graph/nodes/music/PhNoteEffectNodes.hpp>
#include <graph/nodes/music/PhOnTheBeatNode.hpp>
#include <graph/nodes/music/PhScoreFollowerNode.hpp>
#include <graph/nodes/music/PhSequencerNodes.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/nodes/signal/PhSignalClipPlayerNode.hpp>
#include <graph/nodes/signal/PhSignalEnvelopeNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/audio/PhNoteClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
using Type = PhAudioEventType;

// What was played, by the frame of the mix.
struct Played {
  int64_t frame = 0;
  PhAudioEvent event;
};
using Take = std::vector<Played>;

// Writes down what comes in.
class Listener : public PhSignalGraphNode {
public:
  std::shared_ptr<Take> take = std::make_shared<Take>();

  Listener() { addEventInput("notes"); }
  bool isListener() const override { return true; }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<Take> take;
      void process(const PhAudioProcessBlock &block) override {
        for (const PhAudioEvent &event : block.eventsIn())
          take->push_back({block.transport.frame + event.offset, event});
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->take = take;
    return processor;
  }
};

// Plays what it is told to.
class Player : public PhSignalGraphNode {
public:
  std::shared_ptr<Take> score = std::make_shared<Take>();

  Player() { addEventOutput("notes"); }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<Take> score;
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
  void on(int64_t frame, uint32_t note, int number, float velocity = 0.5f) {
    add(frame, Type::NoteOn, note, number, velocity);
  }
  void off(int64_t frame, uint32_t note, int number) {
    add(frame, Type::NoteOff, note, number, 0.0f);
  }
  void add(int64_t frame, Type type, uint32_t note, int number, float value) {
    PhAudioEvent event;
    event.type = type;
    event.note = note;
    event.number = static_cast<int16_t>(number);
    event.value = value;
    score->push_back({frame, event});
  }
};

// A patch and the music it is in, at 120: a sixteenth is 6000 frames.
struct Patch {
  static constexpr int64_t kSixteenth = 6000;

  PhGraphContainer container;
  PhAudioTransport now;
  std::unique_ptr<PhAudioChain> chain;

  Patch() {
    now.playing = true;
    now.perFrame = 2.0 / kRate;
  }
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
    ASSERT_TRUE(build.error.empty()) << build.error;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // `frames` of it, `block` at a time.
  std::vector<float> play(int64_t frames, int block = 512) {
    if (!chain)
      compile();
    std::vector<float> sound;
    while (frames > 0) {
      const int n = static_cast<int>(std::min<int64_t>(frames, block));
      std::vector<float> io(static_cast<size_t>(n) * 2);
      chain->processInterleaved(io.data(), 2, n, now);
      for (int f = 0; f < n; ++f)
        sound.push_back(io[static_cast<size_t>(f) * 2]);
      now = now.after(n);
      frames -= n;
    }
    return sound;
  }
};

std::vector<int64_t> framesOf(const Take &take, Type type) {
  std::vector<int64_t> frames;
  for (const Played &played : take)
    if (played.event.type == type)
      frames.push_back(played.frame);
  return frames;
}
std::vector<int> numbersOf(const Take &take) {
  std::vector<int> numbers;
  for (const Played &played : take)
    if (played.event.type == Type::NoteOn)
      numbers.push_back(played.event.number);
  return numbers;
}
// How many notes are still on at the end; every end is of one that was.
int leftOn(const Take &take) {
  std::map<uint32_t, int> on;
  for (const Played &played : take) {
    if (played.event.type == Type::Silence)
      on.clear();
    if (played.event.type == Type::NoteOn)
      EXPECT_EQ(on[played.event.note]++, 0);
    if (played.event.type == Type::NoteOff)
      EXPECT_EQ(on.erase(played.event.note), 1u) << played.frame;
  }
  return static_cast<int>(on.size());
}

} // namespace

// --- Text -------------------------------------------------------------------

TEST(PhMusicalTextTest, ALengthIsReadAsAMusicianSaysIt) {
  const auto quarters = [](const char *text) {
    const auto length = PhMusicalLength::parse(text);
    if (!length)
      return -1.0;
    PhAudioTransport transport;
    transport.perFrame = 2.0 / kRate;
    transport.bar = 3.0;
    return length->quarters(transport, kRate);
  };
  EXPECT_DOUBLE_EQ(quarters("1/4"), 1.0);
  EXPECT_DOUBLE_EQ(quarters("1/8"), 0.5);
  EXPECT_DOUBLE_EQ(quarters(" 3/16 "), 0.75);
  EXPECT_DOUBLE_EQ(quarters("1/4."), 1.5);
  EXPECT_DOUBLE_EQ(quarters("1/8t"), 1.0 / 3.0);
  EXPECT_DOUBLE_EQ(quarters("2 bars"), 6.0);
  EXPECT_DOUBLE_EQ(quarters("250 ms"), 0.5);
  EXPECT_DOUBLE_EQ(quarters("0.5s"), 1.0);
  for (const char *text : {"", "1", "1/0", "-1/4", "1/4x", "bar", "0 s", "1/"})
    EXPECT_EQ(quarters(text), -1.0) << text;
  // Each that is offered can be read.
  std::string options = PhMusicalLength::options() + "\n";
  for (size_t at = 0, end; (end = options.find('\n', at)) != std::string::npos;
       at = end + 1)
    EXPECT_GT(quarters(options.substr(at, end - at).c_str()), 0.0)
        << options.substr(at, end - at);
}

TEST(PhMusicalTextTest, NotesHaveNames) {
  EXPECT_EQ(phParseNote("C4"), 60);
  EXPECT_EQ(phParseNote("a4"), 69);
  EXPECT_EQ(phParseNote("F#3"), 54);
  EXPECT_EQ(phParseNote("Bb2"), 46);
  EXPECT_EQ(phParseNote("C-1"), 0);
  EXPECT_EQ(phParseNote("G9"), 127);
  EXPECT_EQ(phParseNote("60"), 60);
  for (const char *text : {"", "H4", "C", "G#9", "128", "-1", "C4x", "Cb-1"})
    EXPECT_FALSE(phParseNote(text)) << text;
  for (int note = 0; note < 128; ++note)
    EXPECT_EQ(phParseNote(phNoteName(note)), note);
}

TEST(PhMusicalTextTest, APatternIsReadAStepAWord) {
  const auto steps = phParseSteps("C4 . 62:0.5 _ _ | C4+E4?0.25 _ .");
  ASSERT_TRUE(steps);
  ASSERT_EQ(steps->size(), 8u);
  EXPECT_EQ((*steps)[0].notes, std::vector<int>{60});
  EXPECT_TRUE((*steps)[1].notes.empty());
  EXPECT_FLOAT_EQ((*steps)[2].velocity, 0.5f);
  EXPECT_EQ((*steps)[2].steps, 3);
  EXPECT_EQ((*steps)[5].notes, (std::vector<int>{60, 64}));
  EXPECT_FLOAT_EQ((*steps)[5].chance, 0.25f);
  EXPECT_EQ((*steps)[5].steps, 2);
  for (const char *text : {"H4", "C4:", "C4:2", "C4+", "C4 , D4"}) {
    std::string why;
    EXPECT_FALSE(phParseSteps(text, &why)) << text;
    EXPECT_FALSE(why.empty());
  }
}

// --- Events -----------------------------------------------------------------

TEST(PhAudioEventsTest, EventsAreInTheOrderTheyHappen) {
  PhAudioEventList list;
  const auto add = [&](int offset, Type type, uint32_t note) {
    PhAudioEvent event;
    event.offset = offset;
    event.type = type;
    event.note = note;
    list.add(event);
  };
  add(5, Type::NoteOn, 2);
  add(1, Type::NoteOn, 1);
  add(5, Type::NoteOff, 1); // before what begins there
  add(5, Type::NoteOff, 2); // but not before its own beginning
  ASSERT_EQ(list.size(), 4u);
  EXPECT_EQ(list[0].offset, 1);
  EXPECT_EQ(list[1].note, 1u);
  EXPECT_EQ(list[2].type, Type::NoteOn);
  EXPECT_EQ(list[3].note, 2u);

  // There is always room for an end.
  for (int i = 0; i < 1000; ++i)
    add(6, Type::NoteOn, 3);
  EXPECT_GT(list.dropped(), 0u);
  const size_t before = list.size();
  add(7, Type::NoteOff, 3);
  EXPECT_EQ(list.size(), before + 1);
}

TEST(PhAudioEventsTest, WhoeverReadsALogKeepsAPlace) {
  auto log = std::make_unique<PhAudioEventLog>();
  uint64_t one = log->end();
  uint64_t other = log->end();
  PhAudioEvent event;
  event.type = Type::PitchBend;
  event.channel = 16;
  event.number = 127;
  event.note = 0xffffffffu;
  event.value = -0.25f;
  log->add(event, -7);
  for (uint64_t *place : {&one, &other}) {
    PhAudioEvent read;
    int64_t frame = 0;
    ASSERT_TRUE(log->read(*place, read, frame));
    EXPECT_EQ(frame, -7);
    EXPECT_EQ(read.type, event.type);
    EXPECT_EQ(read.channel, 16);
    EXPECT_EQ(read.number, 127);
    EXPECT_EQ(read.note, event.note);
    EXPECT_EQ(read.value, event.value);
    EXPECT_FALSE(log->read(*place, read, frame));
  }
  // Too far behind, it goes on with what is there.
  for (int i = 0; i < 2000; ++i)
    log->add(event, i);
  int64_t frame = 0;
  ASSERT_TRUE(log->read(one, event, frame));
  EXPECT_EQ(frame, 2000 - static_cast<int64_t>(PhAudioEventLog::kRoom));
}

// Every line of the grid once, on its sample, however the blocks fall.
TEST(PhAudioEventsTest, AGridIsWalkedOnceWhateverTheBlocksAre) {
  for (const int block : {1, 7, 64, 128, 1000}) {
    PhAudioGrid grid;
    PhAudioTransport now;
    now.playing = true;
    now.perFrame = 2.0 / kRate;
    std::vector<int64_t> frames;
    while (now.frame < kRate) {
      grid.walk(now, block, 1.0 / 3.0, 0.0, [&](int64_t line, int offset) {
        EXPECT_EQ(line, static_cast<int64_t>(frames.size()));
        frames.push_back(now.frame + offset);
      });
      now = now.after(block);
    }
    ASSERT_GE(frames.size(), 6u) << block;
    for (size_t i = 0; i < frames.size(); ++i)
      EXPECT_EQ(frames[i], static_cast<int64_t>(i) * 8000) << block;
  }
}

// --- The clock --------------------------------------------------------------

class PhMusicalClockTest : public ::testing::Test {
protected:
  PhAudioServer server;
  PhMusicalClock &clock = server.music();

  void render(int frames) {
    while (frames > 0) {
      const int n = std::min(frames, 512);
      std::vector<float> io(static_cast<size_t>(n) * 2);
      server.renderMix(io.data(), n, 2);
      frames -= n;
    }
  }
  double quarter() { return clock.transport(server.mixFrame()).quarter; }
};

TEST_F(PhMusicalClockTest, ItGoesWithTheSound) {
  const int rate = server.format().sampleRate;
  render(1000);
  EXPECT_FALSE(clock.isPlaying());
  EXPECT_DOUBLE_EQ(quarter(), 0.0);
  clock.setTempo(120.0);
  clock.play();
  render(rate);
  EXPECT_NEAR(quarter(), 2.0, 1e-9);
  // Faster from here on, and not from the beginning.
  clock.setTempo(240.0);
  EXPECT_NEAR(quarter(), 2.0, 1e-9);
  render(rate);
  EXPECT_NEAR(quarter(), 6.0, 1e-9);
  clock.stop();
  render(rate);
  EXPECT_NEAR(quarter(), 6.0, 1e-9);
  clock.play();
  render(rate);
  EXPECT_NEAR(quarter(), 10.0, 1e-9);
  const uint32_t jumps = clock.transport(0).jumps;
  clock.seek(1.0);
  EXPECT_NEAR(quarter(), 1.0, 1e-9);
  EXPECT_NE(clock.transport(0).jumps, jumps);
}

TEST_F(PhMusicalClockTest, ItSaysWhichKeyTheMusicIsIn) {
  EXPECT_EQ(clock.transport(0).keys, 0xfff);
  clock.setKey(2, PhMusicalScale::Major);
  // D E F# G A B C#
  EXPECT_EQ(clock.transport(0).keys, 0b101011010110);
  EXPECT_EQ(clock.root(), 2);
  EXPECT_EQ(clock.scale(), PhMusicalScale::Major);
  clock.setKey(5, PhMusicalScale::Music); // says nothing
  EXPECT_EQ(clock.root(), 2);
  clock.setKey(2, PhMusicalScale::Chromatic);
  EXPECT_EQ(clock.transport(0).keys, 0xfff);
}

TEST_F(PhMusicalClockTest, ItStartsAtTheMomentItIsTold) {
  const int rate = server.format().sampleRate;
  render(100);
  clock.setTempo(60.0);
  clock.play(1000.0 / rate);
  render(400);
  PhAudioTransport now = clock.transport(server.mixFrame());
  EXPECT_LT(now.quarter, now.start);
  render(1000);
  EXPECT_NEAR(quarter(), 500.0 / rate, 1e-9);
}

TEST_F(PhMusicalClockTest, BeatsAreOfTheTimeSignature) {
  clock.setTimeSignature(6, 8);
  const auto place = clock.place(3.0 + 1.25); // a bar, and two and a half
  EXPECT_EQ(place.bar, 2);
  EXPECT_EQ(place.beat, 3);
  EXPECT_NEAR(place.phase, 0.5, 1e-6);
  EXPECT_DOUBLE_EQ(clock.transport(0).bar, 3.0);
}

TEST_F(PhMusicalClockTest, ItKeepsUpWithAnother) {
  const int rate = server.format().sampleRate;
  // Another that runs at 130, told of now and then, a little off each time.
  render(rate / 10);
  const double began = static_cast<double>(server.mixFrame()) / rate;
  for (int i = 0; i < 400; ++i) {
    const double at = static_cast<double>(server.mixFrame()) / rate;
    const double jitter = (i % 3 - 1) * 0.001;
    clock.follow((at - began) * 130.0 / 60.0, at + jitter, 130.0);
    render(rate / 50);
  }
  const double at = static_cast<double>(server.mixFrame()) / rate;
  EXPECT_TRUE(clock.isPlaying());
  EXPECT_NEAR(quarter(), (at - began) * 130.0 / 60.0, 0.01);
  EXPECT_NEAR(clock.tempo(), 130.0, 2.0);
}

TEST_F(PhMusicalClockTest, ItGoesOnElsewhereWithoutAGap) {
  const int rate = server.format().sampleRate;
  clock.setTempo(60.0);
  clock.play();
  render(1000);
  const uint32_t jumps = clock.transport(server.mixFrame()).jumps;
  const double then = (static_cast<double>(server.mixFrame()) + 700) / rate;
  clock.playAt(8.0, then);
  // What it plays until then it goes on with.
  EXPECT_NEAR(quarter(), 1000.0 / rate, 1e-9);
  EXPECT_EQ(clock.transport(server.mixFrame(), 512).jumps, jumps);
  EXPECT_NEAR(clock.positionAt(then - 1.0 / rate), 1699.0 / rate, 1e-6);
  EXPECT_NEAR(clock.positionAt(then + 0.5), 8.5, 1e-6);
  render(512);
  // The block it falls in is quiet before it.
  const PhAudioTransport now = clock.transport(server.mixFrame(), 512);
  EXPECT_EQ(now.jumps, jumps + 1);
  EXPECT_DOUBLE_EQ(now.start, 8.0);
  EXPECT_NEAR(now.quarter, 8.0 - 188.0 / rate, 1e-9);
  render(1000);
  EXPECT_NEAR(quarter(), 8.0 + 812.0 / rate, 1e-9);
  EXPECT_EQ(clock.transport(server.mixFrame()).jumps, jumps + 1);
  clock.setTempo(120.0); // said again, it is no other jump
  EXPECT_EQ(clock.transport(server.mixFrame()).jumps, jumps + 1);

  // Told too late, it is where it would have been.
  clock.playAt(0.0, (static_cast<double>(server.mixFrame()) - 480) / rate);
  EXPECT_NEAR(quarter(), 960.0 / rate, 1e-9);
  // And one that is called off does not come.
  clock.playAt(4.0, (static_cast<double>(server.mixFrame()) + 600) / rate);
  clock.stop();
  render(2000);
  EXPECT_FALSE(clock.isPlaying());
  EXPECT_NEAR(quarter(), 960.0 / rate, 1e-9);
}

// A timeline plays the music from its beginning where a clip begins, and
// stops it where that ends.
TEST_F(PhMusicalClockTest, ItKnowsWhenItsLinesAre) {
  const int rate = server.format().sampleRate;
  const auto every = [](const char *text) {
    return *PhMusicalLength::parse(text);
  };
  EXPECT_FALSE(clock.nextLine(every("1 bar"), 0.0));
  EXPECT_FALSE(clock.momentOf(4.0));
  clock.setTimeSignature(3, 4);
  clock.setTempo(60.0);
  clock.play();
  render(rate);
  const double now = static_cast<double>(server.mixFrame()) / rate;
  EXPECT_DOUBLE_EQ(*clock.nextLine(every("1 bar"), now), 3.0);
  EXPECT_DOUBLE_EQ(*clock.nextLine(every("2 bars"), now), 6.0);
  EXPECT_DOUBLE_EQ(*clock.nextLine(every("1/4"), now), 1.0) << "it is on it";
  EXPECT_DOUBLE_EQ(*clock.nextLine(every("1/4"), now + 0.1), 2.0);
  EXPECT_NEAR(*clock.momentOf(3.0), now + 2.0, 1e-9);
  clock.setTempo(120.0);
  EXPECT_NEAR(*clock.momentOf(3.0), now + 1.0, 1e-9);
}

TEST_F(PhMusicalClockTest, ItStopsAtTheMomentItIsTold) {
  const int rate = server.format().sampleRate;
  clock.setTempo(60.0);
  clock.play();
  render(1000);
  clock.stopAt(1700.0 / rate);
  EXPECT_TRUE(clock.isPlaying());
  EXPECT_TRUE(clock.transport(server.mixFrame(), 512).playing);
  render(1024);
  EXPECT_FALSE(clock.isPlaying());
  EXPECT_FALSE(clock.transport(server.mixFrame(), 512).playing);
  EXPECT_NEAR(quarter(), 1700.0 / rate, 1e-9);
  // Played on before it comes, it goes on.
  clock.play();
  clock.stopAt(static_cast<double>(server.mixFrame() + 700) / rate);
  clock.play();
  render(2048);
  EXPECT_TRUE(clock.isPlaying());
}

TEST_F(PhMusicalClockTest, AWaitKeepsItsLine) {
  const int rate = server.format().sampleRate;
  const auto now = [&] {
    return static_cast<double>(server.mixFrame()) / rate;
  };
  PhBeatWait wait;
  EXPECT_FALSE(wait.due(clock, now(), 0.0, 0.0));
  wait.begin(*PhMusicalLength::parse("1 bar"));
  EXPECT_EQ(wait.due(clock, now(), 0.0, 0.0), now()) << "the music stands";
  EXPECT_FALSE(wait.isWaiting());

  clock.setTempo(60.0);
  clock.play();
  render(rate / 2);
  // Where the line is met, and where the music is by then.
  const auto met = [&] {
    for (int i = 0; i < 2000; ++i) {
      if (const auto line = wait.due(clock, now(), 0.0, 0.0))
        return *line;
      render(rate / 100);
    }
    return -1.0;
  };
  wait.begin(*PhMusicalLength::parse("1 bar"));
  ASSERT_FALSE(wait.due(clock, now(), 0.0, 0.0));
  // Another tempo: the same line, sooner.
  clock.setTempo(120.0);
  const double line = now() + 3.5 / 2.0;
  EXPECT_NEAR(met(), line, 1e-6);

  // Rewound on that very line, it still is the line.
  render(rate / 10);
  wait.begin(*PhMusicalLength::parse("1 bar"));
  ASSERT_FALSE(wait.due(clock, now(), 0.0, 0.0));
  const double next = *clock.momentOf(8.0);
  clock.playAt(0.0, next);
  EXPECT_NEAR(met(), next, 1e-6);

  // Gone on from elsewhere, the next one from there.
  render(rate / 10);
  wait.begin(*PhMusicalLength::parse("1 bar"));
  ASSERT_FALSE(wait.due(clock, now(), 0.0, 0.0));
  clock.seek(18.0);
  EXPECT_NEAR(met(), *clock.momentOf(20.0), 1e-6);
  render(rate / 10);
  wait.begin(*PhMusicalLength::parse("1 bar"));
  ASSERT_FALSE(wait.due(clock, now(), 0.0, 0.0));
  clock.seek(3.0);
  EXPECT_NEAR(met(), *clock.momentOf(4.0), 1e-6);
}

TEST_F(PhMusicalClockTest, ATimelineConductsIt) {
  const int rate = server.format().sampleRate;
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Music);
  PhTimelineClip clip;
  clip.start = 1.0;
  clip.duration = 1.0;
  track.clips.push_back(clip);
  timeline.setDuration(4.0);
  PhTimelinePlayer player;
  player.setTimeline(timeline);
  // On the frames that were rendered, for the test to know the moment.
  const auto now = [&] {
    return static_cast<double>(server.mixFrame()) / rate;
  };
  player.setClock(now);
  player.setMusic(std::make_shared<PhMusicalTransport>(clock));
  clock.setTempo(120.0);
  const double began = now();
  player.playAt(began, 0.0);
  const auto run = [&](double until) {
    while (now() < began + until) {
      player.evaluate(nullptr);
      render(rate / 100);
    }
  };
  run(0.8);
  EXPECT_FALSE(clock.isPlaying());
  run(1.5);
  EXPECT_TRUE(clock.isPlaying());
  EXPECT_NEAR(clock.positionAt(began + 1.25), 0.5, 1e-3);
  run(2.1);
  EXPECT_FALSE(clock.isPlaying());
}

// --- Files ------------------------------------------------------------------

TEST(PhMidiFileTest, WhatIsWrittenIsRead) {
  PhNoteClip clip;
  clip.beatsPerBar = 6;
  clip.beatUnit = 8;
  clip.trackNames = {"Bass", "Keys"};
  clip.tempos = {{0.0, 100.0}, {6.0, 90.0}};
  clip.notes = {{0.0, 1.0, 36, 1.0f, 1, 0},
                {0.5, 0.25, 64, 64.0f / 127.0f, 2, 1},
                {0.75, 200.0, 64, 1.0f / 127.0f, 2, 1}, // struck as it ends
                {4.0, 0.5, 127, 1.0f, 16, 1}};
  clip.changes = {{0.0, Type::Program, 12, 0.0f, 2, 1},
                  {1.0, Type::Control, 74, 1.0f, 1, 0},
                  {2.0, Type::PitchBend, 0, -1.0f, 1, 0},
                  {3.0, Type::PitchBend, 0, 1.0f, 1, 0}};
  clip.length = 210.0;
  const auto bytes = phWriteMidiFile(clip);
  std::string why;
  const auto read = phReadMidiFile(bytes, &why);
  ASSERT_TRUE(read) << why;
  EXPECT_EQ(read->beatsPerBar, 6);
  EXPECT_EQ(read->beatUnit, 8);
  EXPECT_EQ(read->trackNames, clip.trackNames);
  EXPECT_NEAR(read->length, 210.0, 1e-9);
  EXPECT_NEAR(read->tempoAt(5.9), 100.0, 1e-3);
  EXPECT_NEAR(read->tempoAt(6.0), 90.0, 1e-3);
  ASSERT_EQ(read->notes.size(), clip.notes.size());
  for (size_t i = 0; i < clip.notes.size(); ++i) {
    const auto &is = read->notes[i];
    const auto &was = clip.notes[i];
    EXPECT_NEAR(is.quarter, was.quarter, 1e-9) << i;
    EXPECT_NEAR(is.length, was.length, 1e-9) << i;
    EXPECT_EQ(is.number, was.number) << i;
    EXPECT_FLOAT_EQ(is.velocity, was.velocity) << i;
    EXPECT_EQ(is.channel, was.channel) << i;
    EXPECT_EQ(is.track, was.track) << i;
  }
  ASSERT_EQ(read->changes.size(), clip.changes.size());
  for (size_t i = 0; i < clip.changes.size(); ++i) {
    EXPECT_EQ(read->changes[i].type, clip.changes[i].type) << i;
    EXPECT_EQ(read->changes[i].number, clip.changes[i].number) << i;
    EXPECT_FLOAT_EQ(read->changes[i].value, clip.changes[i].value) << i;
  }
  EXPECT_EQ(phWriteMidiFile(*read), bytes);

  // Cut short anywhere it is read as far as it goes, or refused.
  for (size_t size = 0; size < bytes.size(); ++size)
    phReadMidiFile(
        {bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size)});
  // And with any one byte wrong.
  for (size_t at = 0; at < bytes.size(); ++at)
    for (const uint8_t wrong : {0x00, 0x7F, 0x80, 0xFF}) {
      auto torn = bytes;
      torn[at] = wrong;
      if (const auto some = phReadMidiFile(torn))
        for (const auto &note : some->notes)
          EXPECT_GE(note.length, 0.0);
    }
}

// The text an asset keeps its notes in has them exactly, and is as patient
// with what somebody changed in it by hand.
TEST(PhNoteTextTest, WhatIsWrittenIsRead) {
  PhNoteClip clip;
  clip.beatsPerBar = 6;
  clip.beatUnit = 8;
  clip.trackNames = {"Bass", "", "Two  words"};
  clip.tempos = {{0.0, 100.5}, {6.0, 90.0}};
  clip.notes = {{0.0, 1.0 / 3.0, 36, 0.1f, 1, 0},
                {0.1, 0.25, 127, 1.0f, 16, 2}};
  clip.changes = {{0.0, Type::Program, 12, 0.0f, 2, 1},
                  {1.0, Type::Control, 74, 0.3f, 1, 0},
                  {2.0, Type::PitchBend, 0, -0.7f, 1, 0},
                  {3.0, Type::Pressure, 0, 1.0f, 1, 0}};
  clip.length = 9.5;
  const std::string text = phWriteNoteText(clip);
  const PhNoteClip read = phReadNoteText(text);
  EXPECT_EQ(read.beatsPerBar, 6);
  EXPECT_EQ(read.beatUnit, 8);
  EXPECT_EQ(read.length, 9.5);
  EXPECT_EQ(read.trackNames, clip.trackNames);
  EXPECT_EQ(read.tempoAt(0.0), 100.5);
  ASSERT_EQ(read.notes.size(), 2u);
  EXPECT_EQ(read.notes[0].length, 1.0 / 3.0);
  EXPECT_EQ(read.notes[0].velocity, 0.1f);
  EXPECT_EQ(read.notes[1].channel, 16);
  EXPECT_EQ(read.notes[1].track, 2);
  ASSERT_EQ(read.changes.size(), 4u);
  EXPECT_EQ(read.changes[2].value, -0.7f);
  EXPECT_EQ(phWriteNoteText(read), text);

  const PhNoteClip torn = phReadNoteText(
      "time 0 7\r\nnote 1 1 60\nnote x 1 60 1 1 1\n\nwhat is this\n"
      "note 2 1 300 9 99 0\r\nnote -1 -1 60 0.5 1 1");
  EXPECT_EQ(torn.beatsPerBar, 1);
  EXPECT_EQ(torn.beatUnit, 4);
  ASSERT_EQ(torn.notes.size(), 2u);
  EXPECT_EQ(torn.notes[0].quarter, 0.0) << "in the order of time";
  EXPECT_EQ(torn.notes[1].number, 127);
  EXPECT_EQ(torn.notes[1].channel, 16);
  EXPECT_EQ(torn.notes[1].track, 0);
}

TEST(PhNoteTextTest, ANoteMayHaveAChanceAndARange) {
  PhNoteClip clip;
  clip.notes = {{0.0, 1.0, 60, 0.5f, 1, 0},
                {1.0, 1.0, 62, 0.5f, 1, 0, 0.25f, -0.5f}};
  const std::string text = phWriteNoteText(clip);
  EXPECT_NE(text.find("note 0 1 60 0.5 1 1\n"), std::string::npos) << text;
  const PhNoteClip read = phReadNoteText(text);
  ASSERT_EQ(read.notes.size(), 2u);
  EXPECT_EQ(read.notes[0].chance, 1.0f);
  EXPECT_EQ(read.notes[0].velocityRange, 0.0f);
  EXPECT_EQ(read.notes[1].chance, 0.25f);
  EXPECT_EQ(read.notes[1].velocityRange, -0.5f);
}

TEST(PhNoteTextTest, AnAssetsOwnNotesStandInForTheFile) {
  const auto folder = std::filesystem::temp_directory_path() / "PhNoteTextTest";
  std::filesystem::create_directories(folder);
  const auto path = folder / "one.mid";
  PhNoteClip one;
  one.notes = {{0.0, 1.0, 60, 1.0f, 1, 0}};
  one.length = 1.0;
  const auto bytes = phWriteMidiFile(one);
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));

  PhNoteClipResource resource;
  resource.setSourcePath(path.string());
  resource.load();
  ASSERT_EQ(resource.noteCount(), 1);
  one.notes.push_back({1.0, 1.0, 64, 1.0f, 1, 0});
  resource.setNotes(phWriteNoteText(one));
  EXPECT_EQ(resource.noteCount(), 2);
  // Let go of and loaded again, and read again.
  resource.unload();
  EXPECT_EQ(resource.noteCount(), 0);
  resource.load();
  EXPECT_EQ(resource.noteCount(), 2);
  resource.reload();
  EXPECT_EQ(resource.noteCount(), 2);
  resource.setNotes("");
  EXPECT_EQ(resource.noteCount(), 1);

  // With no file there is nothing left.
  PhNoteClipResource written;
  written.load();
  written.setNotes(phWriteNoteText(one));
  EXPECT_EQ(written.noteCount(), 2);
  written.setNotes("");
  EXPECT_EQ(written.noteCount(), 0);
  std::filesystem::remove_all(folder);
}

// As another program writes it: notes that end by a note-on of nothing, one
// status for several messages, and what is to be left out.
TEST(PhMidiFileTest, AFileOfAnotherProgram) {
  const std::vector<uint8_t> bytes = {
      'M',  'T',  'h',  'd',  0, 0,    0, 6,  0, 0, 0, 1, 0, 96, //
      'X',  'F',  'I',  'H',  0, 0,    0, 2,  1, 2,              // not a track
      'M',  'T',  'r',  'k',  0, 0,    0, 25,                    //
      0,    0xF0, 3,    0x7E, 1, 0xF7,                           // exclusive
      0,    0x90, 60,   127,                                     //
      0,    64,   127,                                           // running
      0x60, 60,   0,                                             // an end
      0x81, 0x40, 64,   0,                                       //
      0,    0xFF, 0x7F, 1,    0,                                 // its own
      0,    0xFF, 0x2F};                                         // cut short
  const auto clip = phReadMidiFile(bytes);
  ASSERT_TRUE(clip);
  ASSERT_EQ(clip->notes.size(), 2u);
  EXPECT_DOUBLE_EQ(clip->notes[0].length, 1.0);
  EXPECT_DOUBLE_EQ(clip->notes[1].length, 3.0);
  EXPECT_DOUBLE_EQ(clip->tempoAt(0.0), 120.0);
  std::string why;
  EXPECT_FALSE(phReadMidiFile({'R', 'I', 'F', 'F'}, &why));
  EXPECT_FALSE(why.empty());
}

namespace {

std::shared_ptr<PhNoteClipResource> clipOf(std::vector<PhNoteClip::Note> notes,
                                           double length) {
  auto clip = std::make_shared<PhNoteClip>();
  clip->notes = std::move(notes);
  clip->length = length;
  auto resource = std::make_shared<PhNoteClipResource>();
  resource->setClip(std::move(clip));
  return resource;
}

} // namespace

TEST(PhMusicNodesTest, AFileIsPlayedInTime) {
  for (const int block : {64, 333, 512}) {
    Patch patch;
    auto *player = patch.add<PhNoteClipPlayerNode>();
    auto *heard = patch.add<Listener>();
    patch.wire(player, "notes", heard, "notes");
    const auto clip =
        clipOf({{0.0, 0.25, 60, 1.0f, 1, 0}, {1.0, 2.0, 62, 1.0f, 2, 1}}, 2.5);
    player->setClip(PhRef<PhNoteClipResource>(clip));
    player->setStartsAt("1/4");
    patch.play(kRate * 4, block);
    const int64_t quarter = Patch::kSixteenth * 4;
    EXPECT_EQ(framesOf(*heard->take, Type::NoteOn),
              (std::vector<int64_t>{quarter, quarter * 2}));
    EXPECT_EQ(framesOf(*heard->take, Type::NoteOff),
              (std::vector<int64_t>{quarter + Patch::kSixteenth, quarter * 4}));
    EXPECT_EQ(leftOn(*heard->take), 0);
  }
}

TEST(PhMusicNodesTest, AFileGoesRoundInWholeBars) {
  Patch patch;
  auto *player = patch.add<PhNoteClipPlayerNode>();
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", heard, "notes");
  // The last goes on past the bar: it ends with it, and begins again.
  const auto clip =
      clipOf({{0.0, 0.5, 60, 1.0f, 1, 0}, {3.5, 5.0, 64, 1.0f, 1, 0}}, 3.9);
  player->setClip(PhRef<PhNoteClipResource>(clip));
  player->setLoop(true);
  const int64_t bar = Patch::kSixteenth * 16;
  patch.play(bar * 3, 480);
  EXPECT_EQ(numbersOf(*heard->take),
            (std::vector<int>{60, 64, 60, 64, 60, 64}));
  const auto on = framesOf(*heard->take, Type::NoteOn);
  EXPECT_EQ(on[2], bar);
  EXPECT_EQ(on[4], bar * 2);
  const auto off = framesOf(*heard->take, Type::NoteOff);
  ASSERT_GE(off.size(), 4u);
  EXPECT_EQ(off[1], bar);
  // Another track is asked for, and it is stopped: nothing is left on.
  patch.play(Patch::kSixteenth);
  EXPECT_EQ(leftOn(*heard->take), 1);
  player->setTrack(2);
  patch.compile();
  patch.play(512);
  EXPECT_EQ(leftOn(*heard->take), 0);
}

// Half the times round, louder by some or other amount; and each time the music
// comes by there, the same.
TEST(PhMusicNodesTest, ANoteMayBePlayedOrNot) {
  std::vector<int64_t> before;
  for (const int block : {480, 333}) {
    Patch patch;
    auto *player = patch.add<PhNoteClipPlayerNode>();
    auto *heard = patch.add<Listener>();
    patch.wire(player, "notes", heard, "notes");
    PhNoteClip::Note perhaps{1.0, 0.5, 60, 0.5f, 1, 0, 0.5f, 0.25f};
    PhNoteClip::Note never{2.0, 0.5, 62, 0.5f, 1, 0, 0.0f, 0.0f};
    PhNoteClip::Note always{3.0, 0.5, 64, 0.5f, 1, 0};
    player->setClip(
        PhRef<PhNoteClipResource>(clipOf({perhaps, never, always}, 4.0)));
    player->setLoop(true);
    patch.play(Patch::kSixteenth * 16 * 60, block);
    int played = 0;
    float softest = 1.0f, loudest = 0.0f;
    std::vector<int64_t> when;
    for (const Played &p : *heard->take) {
      if (p.event.type != Type::NoteOn)
        continue;
      EXPECT_NE(p.event.number, 62);
      if (p.event.number == 64) {
        EXPECT_EQ(p.event.value, 0.5f);
        continue;
      }
      ++played;
      when.push_back(p.frame);
      softest = std::min(softest, p.event.value);
      loudest = std::max(loudest, p.event.value);
    }
    EXPECT_GT(played, 15);
    EXPECT_LT(played, 45);
    EXPECT_GE(softest, 0.5f);
    EXPECT_LT(softest, 0.6f);
    EXPECT_LE(loudest, 0.75f);
    EXPECT_GT(loudest, 0.65f);
    EXPECT_EQ(leftOn(*heard->take), 0);
    if (!before.empty())
      EXPECT_EQ(when, before);
    before = when;
  }
}

TEST(PhMusicNodesTest, WhatIsPlayedIsRecorded) {
  const auto folder =
      std::filesystem::temp_directory_path() / "ph-note-recorder";
  std::filesystem::remove_all(folder);
  Patch patch;
  auto *source = patch.add<Player>();
  auto *recorder = patch.add<PhNoteRecorderNode>();
  patch.wire(source, "notes", recorder, "notes");
  recorder->setPath(PhFilePath::toUtf8(folder / "take-{}.mid"));
  const int64_t quarter = Patch::kSixteenth * 4;
  source->on(quarter * 5, 1, 60, 1.0f); // the second beat of the second bar
  source->add(quarter * 5, Type::Control, 0, 1, 1.0f);
  source->off(quarter * 6, 1, 60);
  source->on(quarter * 7, 2, 64, 1.0f); // still held at the end
  recorder->startNode();
  patch.play(quarter * 4 + 512);
  recorder->findInput("start")->setValue(PhVariant(1));
  recorder->process();
  EXPECT_TRUE(recorder->isRecording());
  patch.play(quarter * 4 - 512);
  recorder->findInput("stop")->setValue(PhVariant(1));
  recorder->process();
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(recorder->findOutput("failed")->revision(), 0u);
  PhFile file(recorder->findOutput("file")->value().toString());
  ASSERT_TRUE(file.open(PhFile::ReadOnly)) << file.path();
  const auto clip = phReadMidiFile(file.readAllBytes());
  ASSERT_TRUE(clip);
  ASSERT_EQ(clip->notes.size(), 2u);
  EXPECT_NEAR(clip->notes[0].quarter, 1.0, 2e-3);
  EXPECT_NEAR(clip->notes[0].length, 1.0, 2e-3);
  EXPECT_NEAR(clip->notes[1].quarter, 3.0, 2e-3);
  EXPECT_NEAR(clip->notes[1].length, 1.0, 2e-3);
  ASSERT_EQ(clip->changes.size(), 1u);
  EXPECT_NEAR(clip->length, 4.0, 2e-3);
  recorder->stopNode();

  // And it is what an asset reads.
  PhNoteClipResource resource;
  resource.setSourcePath(file.path());
  resource.load();
  EXPECT_EQ(resource.noteCount(), 2);
  EXPECT_EQ(resource.timeSignature(), "4/4");
  file.close();
  std::filesystem::remove_all(folder);
}

// Nobody started it, and it is there: from the beginning of the bar, back to
// where nothing was heard for long.
TEST(PhMusicNodesTest, WhatWasPlayedJustBeforeIsCaptured) {
  const auto folder =
      std::filesystem::temp_directory_path() / "ph-note-capture";
  std::filesystem::remove_all(folder);
  Patch patch;
  auto *source = patch.add<Player>();
  auto *recorder = patch.add<PhNoteRecorderNode>();
  patch.wire(source, "notes", recorder, "notes");
  recorder->setPath(PhFilePath::toUtf8(folder / "take-{}.mid"));
  const int64_t quarter = Patch::kSixteenth * 4;
  const int64_t bar = quarter * 4;
  // Long before; the pedal it leaves down holds on.
  source->on(quarter, 1, 48, 1.0f);
  source->add(quarter, Type::Control, 0, 64, 1.0f);
  source->off(quarter * 2, 1, 48);
  // The second beat of the bar 15, thirty seconds on (120 to the minute).
  const int64_t begins = bar * 15;
  source->on(begins + quarter, 2, 60, 1.0f);
  source->off(begins + quarter * 2, 2, 60);
  source->on(begins + quarter * 6, 3, 64, 1.0f); // held as it is captured

  recorder->startNode();
  const auto play = [&](int64_t frames) {
    for (; frames > 0; frames -= 4096) {
      patch.play(std::min<int64_t>(frames, 4096));
      recorder->process();
    }
  };
  int pulses = 0;
  const auto capture = [&] {
    recorder->findInput("capture")->setValue(PhVariant(++pulses));
    recorder->process();
    PhFile file(recorder->findOutput("file")->value().toString());
    return file.open(PhFile::ReadOnly) ? phReadMidiFile(file.readAllBytes())
                                       : std::nullopt;
  };
  recorder->process();
  capture();
  EXPECT_EQ(recorder->findOutput("failed")->revision(), 1u); // nothing yet

  play(begins + bar * 2);
  EXPECT_FALSE(recorder->isRecording());
  const auto clip = capture();
  ASSERT_TRUE(clip);
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(recorder->findOutput("done")->revision(), 1u);
  EXPECT_EQ(recorder->findOutput("count")->value().toReal(), 2.0);
  ASSERT_EQ(clip->notes.size(), 2u);
  EXPECT_EQ(clip->notes[0].number, 60);
  EXPECT_NEAR(clip->notes[0].quarter, 1.0, 2e-3);
  EXPECT_NEAR(clip->notes[0].length, 1.0, 2e-3);
  EXPECT_NEAR(clip->notes[1].quarter, 6.0, 2e-3);
  EXPECT_NEAR(clip->notes[1].length, 2.0, 2e-3);
  EXPECT_NEAR(clip->length, 8.0, 2e-3);
  ASSERT_EQ(clip->changes.size(), 1u);
  EXPECT_EQ(clip->changes[0].number, 64);
  EXPECT_NEAR(clip->changes[0].quarter, 0.0, 1e-9);

  // What is held is heard: no matter how long, it goes back over it.
  play(bar * 15);
  const auto held = capture();
  ASSERT_TRUE(held);
  ASSERT_EQ(held->notes.size(), 2u);
  EXPECT_NEAR(held->notes[1].length, 62.0, 2e-3);

  // A recording is none the wiser, and has its own.
  recorder->findInput("start")->setValue(PhVariant(1));
  recorder->process();
  play(quarter);
  recorder->setKeeps(0.0);
  capture();
  EXPECT_EQ(recorder->findOutput("failed")->revision(), 2u);
  EXPECT_TRUE(recorder->isRecording());
  recorder->stopNode();
  std::filesystem::remove_all(folder);
}

// --- Nodes that play --------------------------------------------------------

TEST(PhMusicNodesTest, AMetronomeIsOnTheSampleAndKnowsTheBar) {
  Patch patch;
  auto *metronome = patch.add<PhMetronomeNode>();
  auto *heard = patch.add<Listener>();
  patch.wire(metronome, "notes", heard, "notes");
  patch.play(kRate * 4, 333);
  const auto on = framesOf(*heard->take, Type::NoteOn);
  ASSERT_EQ(on.size(), 8u);
  for (size_t i = 0; i < on.size(); ++i)
    EXPECT_EQ(on[i], static_cast<int64_t>(i) * 24000);
  EXPECT_EQ(numbersOf(*heard->take),
            (std::vector<int>{84, 76, 76, 76, 84, 76, 76, 76}));
  const auto off = framesOf(*heard->take, Type::NoteOff);
  ASSERT_EQ(off.size(), 8u);
  EXPECT_EQ(off[0], 12000);
  EXPECT_EQ(leftOn(*heard->take), 0);
}

TEST(PhMusicNodesTest, ASequencerPlaysWhatIsWritten) {
  Patch patch;
  auto *sequencer = patch.add<PhStepSequencerNode>();
  sequencer->setSteps("C4 . E4:0.5 _ | G4+B4 .");
  sequencer->setTranspose(1);
  auto *heard = patch.add<Listener>();
  patch.wire(sequencer, "notes", heard, "notes");
  patch.play(Patch::kSixteenth * 12);
  EXPECT_EQ(numbersOf(*heard->take),
            (std::vector<int>{61, 65, 68, 72, 61, 65, 68, 72}));
  const auto on = framesOf(*heard->take, Type::NoteOn);
  EXPECT_EQ(on[1], 2 * Patch::kSixteenth);
  EXPECT_EQ(on[2], on[3]) << "a chord is together";
  const auto off = framesOf(*heard->take, Type::NoteOff);
  EXPECT_EQ(off[0], Patch::kSixteenth / 2);
  EXPECT_EQ(off[1], on[1] + Patch::kSixteenth * 3 / 2) << "held over a step";

  sequencer->setSteps("C4 H4");
  EXPECT_EQ(sequencer->status().severity, PhSeverity::Error);
  heard->take->clear();
  patch.compile();
  patch.play(Patch::kSixteenth);
  EXPECT_EQ(numbersOf(*heard->take), std::vector<int>{61})
      << "a half-typed one goes on with the last";
}

TEST(PhMusicNodesTest, SwingPutsEverySecondStepLate) {
  Patch patch;
  auto *sequencer = patch.add<PhStepSequencerNode>();
  sequencer->setSteps("C4");
  sequencer->setSwing(0.5f);
  auto *heard = patch.add<Listener>();
  patch.wire(sequencer, "notes", heard, "notes");
  patch.play(Patch::kSixteenth * 4, 100);
  EXPECT_EQ(framesOf(*heard->take, Type::NoteOn),
            (std::vector<int64_t>{0, 9000, 12000, 21000}));
}

TEST(PhMusicNodesTest, HitsAreSpreadEvenly) {
  const auto pattern = [](int hits, int steps, int rotation) {
    Patch patch;
    auto *rhythm = patch.add<PhEuclideanRhythmNode>();
    rhythm->setHits(hits);
    rhythm->setSteps(steps);
    rhythm->setRotation(rotation);
    auto *heard = patch.add<Listener>();
    patch.wire(rhythm, "notes", heard, "notes");
    patch.play(Patch::kSixteenth * steps);
    std::string text(static_cast<size_t>(steps), '.');
    for (const int64_t frame : framesOf(*heard->take, Type::NoteOn))
      text[static_cast<size_t>(frame / Patch::kSixteenth)] = 'x';
    return text;
  };
  EXPECT_EQ(pattern(3, 8, 0), "x..x..x.");
  EXPECT_EQ(pattern(4, 16, 0), "x...x...x...x...");
  EXPECT_EQ(pattern(3, 8, 1), ".x..x..x");
  EXPECT_EQ(pattern(0, 4, 0), "....");
  EXPECT_EQ(pattern(4, 4, -3), "xxxx");
  const std::string five = pattern(5, 8, 0);
  EXPECT_EQ(std::ranges::count(five, 'x'), 5);
  EXPECT_EQ(five.find(".."), std::string::npos);
}

TEST(PhMusicNodesTest, AnArpeggioGoesThroughWhatIsHeld) {
  const auto play = [](PhArpeggioOrder order, int octaves) {
    Patch patch;
    auto *player = patch.add<Player>();
    player->on(100, 1, 64);
    player->on(100, 2, 60);
    player->on(200, 3, 67);
    player->off(Patch::kSixteenth * 6 + 10, 1, 64);
    player->off(Patch::kSixteenth * 6 + 10, 2, 60);
    player->off(Patch::kSixteenth * 6 + 10, 3, 67);
    auto *arpeggiator = patch.add<PhArpeggiatorNode>();
    arpeggiator->setOrder(order);
    arpeggiator->setOctaves(octaves);
    auto *heard = patch.add<Listener>();
    patch.wire(player, "notes", arpeggiator, "notes");
    patch.wire(arpeggiator, "out", heard, "notes");
    patch.play(Patch::kSixteenth * 10);
    EXPECT_EQ(leftOn(*heard->take), 0);
    return numbersOf(*heard->take);
  };
  using V = std::vector<int>;
  EXPECT_EQ(play(PhArpeggioOrder::Up, 1), (V{60, 64, 67, 60, 64, 67}));
  EXPECT_EQ(play(PhArpeggioOrder::Down, 1), (V{67, 64, 60, 67, 64, 60}));
  EXPECT_EQ(play(PhArpeggioOrder::UpDown, 1), (V{60, 64, 67, 64, 60, 64}));
  EXPECT_EQ(play(PhArpeggioOrder::AsPlayed, 1), (V{64, 60, 67, 64, 60, 67}));
  EXPECT_EQ(play(PhArpeggioOrder::Up, 2), (V{60, 64, 67, 72, 76, 79}));
  EXPECT_EQ(play(PhArpeggioOrder::Chord, 1).size(), 18u);
  for (const int number : play(PhArpeggioOrder::Random, 1))
    EXPECT_TRUE(number == 60 || number == 64 || number == 67);
}

TEST(PhMusicNodesTest, NotesWaitForTheNextStep) {
  Patch patch;
  auto *player = patch.add<Player>();
  player->on(5000, 1, 60); // early: waits, and its end as long
  player->off(8000, 1, 60);
  player->on(12500, 2, 62); // a little late
  player->off(13000, 2, 62);
  auto *quantize = patch.add<PhQuantizeNode>();
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", quantize, "notes");
  patch.wire(quantize, "out", heard, "notes");
  patch.play(20000);
  EXPECT_EQ(framesOf(*heard->take, Type::NoteOn),
            (std::vector<int64_t>{6000, 12500}));
  EXPECT_EQ(framesOf(*heard->take, Type::NoteOff),
            (std::vector<int64_t>{9000, 13000}));
}

// The second of every two sixteenths is late in the file, and soft.
TEST(PhMusicNodesTest, NotesSwingAsAFileDoes) {
  Patch patch;
  auto *player = patch.add<Player>();
  player->on(0, 1, 60, 0.5f);
  player->off(3000, 1, 60);
  player->on(6000, 2, 60, 0.5f);
  player->off(9000, 2, 60);
  player->on(Patch::kSixteenth * 17, 3, 60, 0.5f); // the next time round
  auto *groove = patch.add<PhGrooveNode>();
  std::vector<PhNoteClip::Note> swung;
  for (int i = 0; i < 16; ++i)
    swung.push_back(
        {i * 0.25 + (i % 2 ? 0.05 : 0.0), 0.1, 36, i % 2 ? 0.4f : 0.8f, 1, 0});
  groove->setGroove(PhRef<PhNoteClipResource>(clipOf(swung, 4.0)));
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", groove, "notes");
  patch.wire(groove, "out", heard, "notes");
  patch.play(Patch::kSixteenth * 17 + 12000);
  const auto near = [](int64_t is, int64_t at) {
    return std::abs(is - at) <= 1;
  };
  const auto on = framesOf(*heard->take, Type::NoteOn);
  ASSERT_EQ(on.size(), 3u);
  EXPECT_EQ(on[0], 0);
  EXPECT_TRUE(near(on[1], 7200)) << on[1];
  EXPECT_TRUE(near(on[2], Patch::kSixteenth * 17 + 1200)) << on[2];
  const auto off = framesOf(*heard->take, Type::NoteOff);
  ASSERT_EQ(off.size(), 2u);
  EXPECT_EQ(off[0], 3000);
  EXPECT_TRUE(near(off[1], 10200)) << off[1] << ": as long as it was";
  EXPECT_NEAR((*heard->take)[0].event.value, 0.5 * 0.8 / 0.6, 1e-3);
  // None of it, and it is as it was played.
  groove->setTiming(0.0f);
  groove->setVelocity(0.0f);
  heard->take->clear();
  player->score->clear();
  const int64_t next = patch.now.frame / 24000 * 24000 + 30000;
  player->on(next, 9, 60, 0.5f);
  player->off(next + 10, 9, 60);
  patch.play(30000);
  EXPECT_EQ(framesOf(*heard->take, Type::NoteOn), std::vector<int64_t>{next});
  EXPECT_EQ((*heard->take)[0].event.value, 0.5f);
}

TEST(PhMusicNodesTest, NotesAreAllAsLong) {
  Patch patch;
  auto *player = patch.add<Player>();
  player->on(0, 1, 60);
  player->off(10, 1, 60);
  player->on(20000, 2, 62);
  player->off(60000, 2, 62);
  auto *length = patch.add<PhNoteLengthNode>();
  length->setLength("100 ms");
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", length, "notes");
  patch.wire(length, "out", heard, "notes");
  patch.play(70000);
  EXPECT_EQ(framesOf(*heard->take, Type::NoteOff),
            (std::vector<int64_t>{4800, 24800}));
  EXPECT_EQ(leftOn(*heard->take), 0);
}

// Whatever the music is in, which is every note until somebody says.
TEST(PhMusicNodesTest, NotesFollowTheKeyOfTheMusic) {
  Patch patch;
  auto *player = patch.add<Player>();
  player->on(0, 1, 61);
  player->on(600, 2, 61);
  auto *transpose = patch.add<PhTransposeNode>();
  transpose->setScale(PhMusicalScale::Music);
  transpose->setRoot(7); // is not asked
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", transpose, "notes");
  patch.wire(transpose, "out", heard, "notes");
  patch.play(512);
  patch.now.keys = phMusicalKeys(PhMusicalScale::Major, 0, 0xfff);
  patch.play(512);
  EXPECT_EQ(numbersOf(*heard->take), (std::vector<int>{61, 60}));
}

TEST(PhMusicNodesTest, NotesAreMovedOntoAScale) {
  Patch patch;
  auto *player = patch.add<Player>();
  for (int i = 0; i < 12; ++i)
    player->on(i * 10, static_cast<uint32_t>(i + 1), 60 + i);
  auto *transpose = patch.add<PhTransposeNode>();
  transpose->setScale(PhMusicalScale::Major);
  transpose->setRoot(2); // D
  auto *heard = patch.add<Listener>();
  patch.wire(player, "notes", transpose, "notes");
  patch.wire(transpose, "out", heard, "notes");
  patch.play(200);
  EXPECT_EQ(numbersOf(*heard->take),
            (std::vector<int>{59, 61, 62, 62, 64, 64, 66, 67, 67, 69, 69, 71}));
  // The setting has moved by the time they are let go: the ends are of the
  // notes that were begun.
  transpose->setSemitones(5);
  player->score->clear();
  for (int i = 0; i < 12; ++i)
    player->off(300 + i, static_cast<uint32_t>(i + 1), 60 + i);
  patch.play(400);
  EXPECT_EQ(leftOn(*heard->take), 0);
  std::map<uint32_t, int> numbers;
  for (const Played &played : *heard->take) {
    if (played.event.type == Type::NoteOn)
      numbers[played.event.note] = played.event.number;
    else
      EXPECT_EQ(numbers[played.event.note], played.event.number);
  }
}

namespace {

// What an instrument hears of a channel: its notes, and how it is bent and
// pressed as each begins.
struct Expressive : Patch {
  Player *source = add<Player>();
  PhExpressiveNotesNode *node = add<PhExpressiveNotesNode>();
  Listener *heard = add<Listener>();

  Expressive() {
    wire(source, "notes", node, "notes");
    wire(node, "out", heard, "notes");
  }
  void on(int64_t frame, uint32_t note, int number, int channel) {
    source->on(frame, note, number);
    source->score->back().event.channel = static_cast<int16_t>(channel);
  }
  void turn(int64_t frame, Type type, int number, float value, int channel) {
    source->add(frame, type, 0, number, value);
    source->score->back().event.channel = static_cast<int16_t>(channel);
  }
  // Those of a kind, without what says how the channels are used.
  std::vector<PhAudioEvent> of(Type type) const {
    std::vector<PhAudioEvent> events;
    for (const Played &played : *heard->take)
      if (played.event.type == type &&
          (type != Type::Control ||
           (played.event.number != 6 && played.event.number < 98)))
        events.push_back(played.event);
    return events;
  }
};

} // namespace

TEST(PhMusicNodesTest, AnExpressiveInstrumentIsToldOfItsChannels) {
  Expressive patch;
  patch.node->setVoices(5);
  patch.play(512);
  std::vector<std::vector<int>> bytes;
  for (const Played &played : *patch.heard->take) {
    uint8_t said[3];
    ASSERT_EQ(phMidiOfEvent(played.event, said), 3);
    bytes.push_back({said[0], said[1], said[2]});
  }
  EXPECT_EQ(bytes, (std::vector<std::vector<int>>{{0xB0, 101, 0},
                                                  {0xB0, 100, 6},
                                                  {0xB0, 6, 5},
                                                  {0xB0, 101, 127},
                                                  {0xB0, 100, 127}}));
  // Again after a long rest, before the note that ends it, and not else.
  patch.source->on(kRate, 1, 60);
  patch.source->off(kRate + 100, 1, 60);
  patch.source->on(kRate * 2, 2, 60);
  patch.source->off(kRate * 2 + 100, 2, 60);
  patch.play(kRate * 3);
  EXPECT_EQ(std::ranges::count(*patch.heard->take, 6,
                               [](const Played &p) { return p.event.number; }),
            1);
  patch.source->on(kRate * 20, 3, 60);
  patch.play(kRate * 18);
  EXPECT_EQ(std::ranges::count(*patch.heard->take, 6,
                               [](const Played &p) { return p.event.number; }),
            2);
  EXPECT_EQ(leftOn(*patch.heard->take), 1);
}

TEST(PhMusicNodesTest, EachNoteHasAChannelOfItsOwn) {
  Expressive patch;
  patch.node->setVoices(3);
  for (uint32_t i = 0; i < 4; ++i)
    patch.source->on(i * 100, i + 1, 60 + static_cast<int>(i));
  patch.source->off(1000, 2, 61);
  patch.source->off(1100, 3, 62);
  patch.source->on(1200, 5, 70);
  patch.play(2048);
  std::vector<int> channels;
  for (const PhAudioEvent &event : patch.of(Type::NoteOn))
    channels.push_back(event.channel);
  EXPECT_EQ(channels, (std::vector<int>{2, 3, 4, 2, 3}))
      << "one too many shares, and the one that rests longest is next";
  const auto ends = patch.of(Type::NoteOff);
  ASSERT_EQ(ends.size(), 2u);
  EXPECT_EQ(ends[0].channel, 3);
  EXPECT_EQ(ends[1].channel, 4);
  EXPECT_EQ(leftOn(*patch.heard->take), 3);
}

TEST(PhMusicNodesTest, NotesAreBentApart) {
  Expressive patch;
  patch.on(0, 1, 60, 1);
  patch.on(0, 2, 64, 2);
  patch.turn(1000, Type::PitchBend, 0, 1.0f, 2); // two semitones
  patch.source->add(2000, Type::Pressure, 1, 60, 0.5f);
  patch.turn(3000, Type::Control, 74, 0.25f, 1);
  patch.turn(3000, Type::Control, 7, 0.5f, 2);
  patch.play(4096);
  auto bends = patch.of(Type::PitchBend);
  ASSERT_EQ(bends.size(), 3u) << "each as it begins, and then the one";
  EXPECT_EQ(bends[0].value, 0.0f);
  EXPECT_EQ(bends[2].channel, 3);
  EXPECT_FLOAT_EQ(bends[2].value, 2.0f / 48.0f);
  const auto pressures = patch.of(Type::Pressure);
  ASSERT_EQ(pressures.size(), 3u);
  EXPECT_EQ(pressures[2].channel, 2);
  EXPECT_EQ(pressures[2].note, 0u) << "of the channel, which is the note's";
  EXPECT_FLOAT_EQ(pressures[2].value, 0.5f);
  const auto controls = patch.of(Type::Control);
  ASSERT_EQ(controls.size(), 2u);
  EXPECT_EQ(controls[0].number, 74);
  EXPECT_EQ(controls[0].channel, 2);
  EXPECT_EQ(controls[1].number, 7);
  EXPECT_EQ(controls[1].channel, 1) << "of the whole instrument";

  // A note that comes on a bent channel begins bent.
  patch.source->off(patch.now.frame, 1, 60);
  patch.on(patch.now.frame + 10, 3, 67, 2);
  patch.play(512);
  bends = patch.of(Type::PitchBend);
  ASSERT_EQ(bends.size(), 4u);
  EXPECT_EQ(bends[3].channel, patch.of(Type::NoteOn).back().channel);
  EXPECT_FLOAT_EQ(bends[3].value, 2.0f / 48.0f);
}

TEST(PhMusicNodesTest, NotesPlayedTogetherAreAChord) {
  Patch patch;
  auto *source = patch.add<Player>();
  auto *chord = patch.add<PhNotesToChordNode>();
  patch.wire(source, "notes", chord, "notes");
  // Three within the window, one alone, and two that are far apart.
  source->on(1000, 1, 67, 0.5f);
  source->on(1500, 2, 60, 1.0f);
  source->on(3000, 3, 64, 0.25f);
  source->on(20000, 4, 70);
  source->on(30000, 5, 71);
  source->on(40000, 6, 72);
  source->on(40000, 7, 76);
  chord->startNode();
  patch.play(3200);
  chord->process();
  EXPECT_EQ(chord->findOutput("played")->revision(), 0u) << "not yet whole";
  patch.play(3000);
  chord->process();
  EXPECT_EQ(chord->findOutput("played")->revision(), 1u);
  EXPECT_EQ(chord->findOutput("count")->value().toReal(), 3.0);
  const auto valuesOf = [&](const char *output) {
    const auto channels =
        chord->findOutput(output)->value().getAs<PhChannels>();
    return channels ? channels->values() : std::vector<double>();
  };
  EXPECT_EQ(valuesOf("numbers"), (std::vector<double>{60, 64, 67}));
  EXPECT_EQ(valuesOf("velocities"), (std::vector<double>{1.0, 0.25, 0.5}));
  patch.play(kRate);
  chord->process();
  chord->process();
  EXPECT_EQ(chord->findOutput("played")->revision(), 2u);
  EXPECT_EQ(valuesOf("numbers"), (std::vector<double>{72, 76}));
}

TEST(PhMusicNodesTest, ANumberOfTheGraphIsAKnob) {
  Patch patch;
  auto *knob = patch.add<PhControlToNotesNode>();
  auto *heard = patch.add<Listener>();
  patch.wire(knob, "notes", heard, "notes");
  knob->setChannel(3);
  knob->setNumber(74);
  knob->startNode();
  patch.play(1024);
  EXPECT_TRUE(heard->take->empty()) << "nothing was said yet";
  knob->findInput("value")->setValue(0.25);
  knob->process();
  patch.play(2048);
  ASSERT_EQ(heard->take->size(), 1u) << "once";
  EXPECT_EQ((*heard->take)[0].event.type, Type::Control);
  EXPECT_EQ((*heard->take)[0].event.number, 74);
  EXPECT_EQ((*heard->take)[0].event.channel, 3);
  EXPECT_FLOAT_EQ((*heard->take)[0].event.value, 0.25f);
  knob->setControl(PhPlayedControl::PitchBend);
  knob->findInput("value")->setValue(-2.0);
  knob->process();
  patch.play(1024);
  ASSERT_EQ(heard->take->size(), 2u);
  EXPECT_EQ((*heard->take)[1].event.type, Type::PitchBend);
  EXPECT_FLOAT_EQ((*heard->take)[1].event.value, -1.0f);
}

// --- Following somebody who plays --------------------------------------------

namespace {

// A note a quarter, from middle C up a scale and down again.
const std::vector<int> kTune = {60, 62, 64, 65, 67, 69, 71, 72,
                                71, 69, 67, 65, 64, 62, 60};
std::vector<PhNoteClip::Note> tune() {
  std::vector<PhNoteClip::Note> notes;
  for (size_t i = 0; i < kTune.size(); ++i)
    notes.push_back({static_cast<double>(i), 0.9, kTune[i], 0.8f, 1, 0});
  return notes;
}

} // namespace

TEST(PhMusicNodesTest, AFollowerSaysWhereAndWhenItIsOver) {
  Patch patch;
  auto *source = patch.add<Player>();
  auto *follower = patch.add<PhScoreFollowerNode>();
  patch.wire(source, "notes", follower, "notes");
  follower->setClip(PhRef<PhNoteClipResource>(clipOf(tune(), 15.0)));
  follower->startNode();
  for (size_t i = 0; i < kTune.size(); ++i)
    source->on(static_cast<int64_t>(i) * 1000, static_cast<uint32_t>(i + 1),
               kTune[i]);
  patch.play(13500);
  follower->process();
  EXPECT_EQ(follower->findOutput("matched")->revision(), 14u);
  EXPECT_EQ(follower->findOutput("done")->revision(), 0u);
  EXPECT_EQ(follower->findOutput("position")->value().toReal(), 13.0);
  EXPECT_EQ(follower->findOutput("bar")->value().toReal(), 4.0);
  patch.play(1000);
  follower->process();
  EXPECT_EQ(follower->findOutput("done")->revision(), 1u);
  follower->findInput("restart")->setValue(PhVariant(1));
  follower->process();
  EXPECT_EQ(follower->findOutput("position")->value().toReal(), 0.0);
  EXPECT_EQ(follower->findOutput("done")->revision(), 1u);
}

TEST(PhScoreFollowerTest, KnowsWhereAndHowFast) {
  PhScoreFollower follower;
  EXPECT_FALSE(follower.hear(60, 0.0)) << "nothing to follow";
  follower.setNotes(tune(), 120.0);
  for (size_t i = 0; i < kTune.size(); ++i) {
    EXPECT_FALSE(follower.isAtEnd());
    const auto at = follower.hear(kTune[i], 1.0 + 0.6 * i); // at 100
    ASSERT_TRUE(at) << i;
    EXPECT_EQ(*at, static_cast<double>(i));
  }
  EXPECT_TRUE(follower.isAtEnd());
  EXPECT_FALSE(follower.next());
  EXPECT_NEAR(follower.tempo(), 100.0, 0.1);
  EXPECT_NEAR(follower.quarterAt(1.0 + 0.6 * 14.5), 14.5, 1e-3);
  follower.restart();
  EXPECT_FALSE(follower.hasBegun());
  EXPECT_EQ(*follower.next(), 0.0);
}

TEST(PhScoreFollowerTest, ForgivesWhatIsNotWritten) {
  PhScoreFollower follower;
  follower.setNotes(tune(), 120.0);
  auto hear = [&, seconds = 0.0](int number) mutable {
    return follower.hear(number, seconds += 0.5);
  };
  EXPECT_EQ(hear(60), 0.0);
  EXPECT_FALSE(hear(61)) << "wrong";
  EXPECT_EQ(hear(62), 1.0);
  EXPECT_FALSE(hear(62)) << "twice";
  EXPECT_EQ(hear(65), 3.0) << "one left out";
  EXPECT_EQ(hear(67), 4.0);
  // The same key is in the score twice: it is the nearer one.
  EXPECT_EQ(hear(69), 5.0);
}

TEST(PhScoreFollowerTest, FindsWhoBeginsElsewhere) {
  PhScoreFollower follower;
  std::vector<PhNoteClip::Note> notes = tune();
  const std::vector<int> other = {48, 55, 51, 58, 53, 50, 57, 49};
  for (size_t i = 0; i < other.size(); ++i)
    notes.push_back({40.0 + i, 0.9, other[i], 0.8f, 1, 0});
  follower.setNotes(notes, 120.0);
  double seconds = 0.0;
  for (const int number : {60, 62, 64})
    follower.hear(number, seconds += 0.5);
  for (const int number : other)
    follower.hear(number, seconds += 0.5);
  EXPECT_EQ(follower.quarter(), 47.0);
  for (const int number : kTune)
    follower.hear(number, seconds += 0.5);
  EXPECT_EQ(follower.quarter(), 14.0) << "and back";
}

TEST(PhScoreFollowerTest, AChordIsOnePlace) {
  PhScoreFollower follower;
  follower.setNotes({{0.0, 1.0, 60, 0.8f, 1, 0},
                     {0.0, 1.0, 64, 0.8f, 1, 0},
                     {0.01, 1.0, 67, 0.8f, 1, 0},
                     {1.0, 1.0, 60, 0.8f, 1, 0},
                     {1.0, 1.0, 64, 0.8f, 1, 0},
                     {2.0, 1.0, 64, 0.8f, 1, 0}},
                    120.0);
  EXPECT_EQ(follower.hear(67, 0.0), 0.0) << "in any order";
  EXPECT_FALSE(follower.hear(60, 0.01));
  EXPECT_FALSE(follower.hear(64, 0.02));
  EXPECT_EQ(follower.hear(64, 0.5), 1.0);
  EXPECT_FALSE(follower.hear(60, 0.51));
  EXPECT_EQ(follower.hear(64, 1.0), 2.0);
  // Only the tune of it.
  follower.restart();
  EXPECT_EQ(follower.hear(67, 5.0), 0.0);
  EXPECT_EQ(follower.hear(60, 5.5), 1.0);
  EXPECT_EQ(follower.hear(64, 6.0), 1.0 + 1.0);
}

TEST(PhScoreFollowerTest, AWaitIsNoTempo) {
  PhScoreFollower follower;
  follower.setNotes(tune(), 120.0);
  double seconds = 0.0;
  for (size_t i = 0; i < 5; ++i)
    follower.hear(kTune[i], seconds += 0.5);
  follower.hear(kTune[5], seconds += 5.0);
  EXPECT_NEAR(follower.tempo(), 120.0, 0.1);
  follower.hear(kTune[6], seconds += 0.6);
  follower.hear(kTune[7], seconds += 0.6);
  EXPECT_NEAR(follower.tempo(), 100.0, 0.1);
}

TEST(PhMusicNodesTest, NotesAreSignalsToTheSample) {
  Patch patch;
  auto *player = patch.add<Player>();
  player->on(100, 1, 69, 0.5f);
  player->on(200, 2, 81, 0.9f);
  player->off(300, 2, 81);
  player->off(400, 1, 69);
  auto *voice = patch.add<PhNotesToSignalNode>();
  auto *out = patch.add<PhSignalOutputNode>();
  patch.wire(player, "notes", voice, "notes");
  patch.wire(voice, "gate", out, "in");
  const auto gate = patch.play(500);
  EXPECT_FLOAT_EQ(gate[99], 0.0f);
  EXPECT_FLOAT_EQ(gate[100], 1.0f);
  EXPECT_FLOAT_EQ(gate[199], 1.0f);
  EXPECT_FLOAT_EQ(gate[200], 0.0f) << "a breath between two notes";
  EXPECT_FLOAT_EQ(gate[201], 1.0f);
  EXPECT_FLOAT_EQ(gate[399], 1.0f);
  EXPECT_FLOAT_EQ(gate[400], 0.0f);

  Patch pitch;
  auto *again = pitch.add<Player>();
  *again->score = *player->score;
  auto *other = pitch.add<PhNotesToSignalNode>();
  auto *small = pitch.add<PhSignalMultiplyNode>();
  auto *scale = pitch.add<PhSignalConstantNode>();
  scale->setValue(0.001f);
  pitch.wire(again, "notes", other, "notes");
  pitch.wire(other, "frequency", small, "a");
  pitch.wire(scale, "out", small, "b");
  pitch.wire(small, "out", pitch.add<PhSignalOutputNode>(), "in");
  const auto hertz = pitch.play(500);
  EXPECT_NEAR(hertz[150], 0.44f, 1e-5f);
  EXPECT_NEAR(hertz[250], 0.88f, 1e-5f);
  EXPECT_NEAR(hertz[350], 0.44f, 1e-5f) << "back to the one still held";
  EXPECT_NEAR(hertz[450], 0.44f, 1e-5f) << "and there while it dies away";
}

// --- Edits and stops --------------------------------------------------------

TEST(PhMusicNodesTest, AnEditNeitherRepeatsNorLosesANote) {
  Patch patch;
  auto *sequencer = patch.add<PhStepSequencerNode>();
  sequencer->setSteps("C4");
  auto *heard = patch.add<Listener>();
  patch.wire(sequencer, "notes", heard, "notes");
  for (int i = 0; i < 100; ++i) {
    patch.play(700);
    patch.add<PhMetronomeNode>();
    patch.compile();
  }
  const auto on = framesOf(*heard->take, Type::NoteOn);
  ASSERT_EQ(on.size(), 12u);
  for (size_t i = 0; i < on.size(); ++i)
    EXPECT_EQ(on[i], static_cast<int64_t>(i) * Patch::kSixteenth);
  EXPECT_LE(leftOn(*heard->take), 1);
}

TEST(PhMusicNodesTest, WhatPlayedANoteMayGoWithoutLeavingItOn) {
  Patch patch;
  auto *sequencer = patch.add<PhStepSequencerNode>();
  sequencer->setSteps("C4 _ _ _");
  auto *heard = patch.add<Listener>();
  patch.wire(sequencer, "notes", heard, "notes");
  patch.play(1000);
  EXPECT_EQ(leftOn(*heard->take), 1);
  patch.container.removeConnectionsForNode(sequencer);
  const auto gone = patch.container.detachNode(sequencer);
  patch.compile();
  patch.play(1000);
  EXPECT_EQ(leftOn(*heard->take), 0);
}

TEST(PhMusicNodesTest, NotesEndWhenTheMusicDoes) {
  Patch patch;
  auto *sequencer = patch.add<PhStepSequencerNode>();
  sequencer->setSteps("C4 _ _ _");
  auto *heard = patch.add<Listener>();
  patch.wire(sequencer, "notes", heard, "notes");
  patch.play(1000);
  patch.now.playing = false;
  patch.play(1000);
  EXPECT_EQ(leftOn(*heard->take), 0);
  heard->take->clear();
  patch.play(Patch::kSixteenth * 8);
  EXPECT_TRUE(heard->take->empty()) << "nothing while it stands";
  // From the beginning again.
  patch.now.playing = true;
  patch.now.quarter = 0.0;
  ++patch.now.jumps;
  patch.play(10);
  EXPECT_EQ(numbersOf(*heard->take), std::vector<int>{60});
}

// --- In a graph that plays --------------------------------------------------

class PhMusicPlayingTest : public ::testing::Test {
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
    rate = device->format().sampleRate;
    server->music().stop();
    server->music().seek(0.0);
  }
  void TearDown() override {
    scene.stop();
    scene.unload();
    device->pump(4096);
    EXPECT_FALSE(server->music().isPlaying());
  }

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    scene.graph().addNode(std::move(node));
    return raw;
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_TRUE(
        scene.graph().connect(from->findOutput(output), to->findInput(input)));
  }
  void run() {
    scene.load();
    scene.start();
    scene.update(0.01);
  }
  std::vector<float> step(int frames) {
    scene.update(0.01);
    std::vector<float> heard;
    const auto channels = static_cast<size_t>(device->format().channels);
    while (frames > 0) {
      const int n = std::min(frames, 256);
      device->pump(n);
      for (int f = 0; f < n; ++f)
        heard.push_back(device->buffer()[static_cast<size_t>(f) * channels]);
      frames -= n;
    }
    return heard;
  }
  void pulse(PhGraphNode *node, const char *pin) {
    PhGraphPort *port = node->findInput(pin);
    port->setValue(port->revision() + 1);
    scene.graph().processNode(node);
  }

  PhGraphScene scene;
  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
  int rate = 48000;
};

TEST_F(PhMusicPlayingTest, ADrumIsOnTheBeat) {
  // One loud sample.
  auto samples = std::make_shared<std::vector<float>>(16, 0.0f);
  (*samples)[0] = 1.0f;
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(std::move(samples), 1, rate));

  add<PhClockControlNode>()->setTempo(150.0);
  auto *sequencer = add<PhStepSequencerNode>();
  sequencer->setSteps("C4:0.5 . C4:0.25 .");
  auto *drum = add<PhSignalClipPlayerNode>();
  drum->setClip(PhRef<PhAudioClipResource>(clip));
  wire(sequencer, "notes", drum, "notes");
  wire(drum, "out", add<PhSignalOutputNode>(), "in");
  run();
  const auto heard = step(rate);
  std::vector<int> hits;
  for (int f = 0; f < rate; ++f)
    if (std::abs(heard[f]) > 0.1f)
      hits.push_back(f);
  // Two sixteenths at 150 are a fifth of a second.
  ASSERT_GE(hits.size(), 4u);
  for (size_t i = 1; i < hits.size(); ++i)
    EXPECT_EQ(hits[i] - hits[i - 1], rate / 5) << i;
  EXPECT_NEAR(heard[hits[0]] + heard[hits[1]], 0.75f, 0.01f)
      << "as hard as the notes are";
}

TEST_F(PhMusicPlayingTest, AChordIsPlayedByAGraph) {
  auto *voices = add<PhVoicesNode>();
  const auto inside = [&](std::shared_ptr<PhGraphNode> node) {
    return voices->addNode(std::move(node));
  };
  PhGraphNode *in = nullptr;
  PhGraphNode *out = nullptr;
  for (PhGraphNode *node : voices->container().nodes())
    (dynamic_cast<PhGraphInputNode *>(node) ? in : out) = node;
  auto *gate = inside(std::make_shared<PhNotesToSignalNode>());
  auto *envelope = static_cast<PhSignalEnvelopeNode *>(
      inside(std::make_shared<PhSignalEnvelopeNode>()));
  envelope->setDecay(0.01f);
  envelope->setSustain(0.1f);
  envelope->setRelease(0.01f);
  auto &contents = voices->container();
  ASSERT_TRUE(
      contents.connect(in->findOutput("notes"), gate->findInput("notes")));
  ASSERT_TRUE(
      contents.connect(gate->findOutput("gate"), envelope->findInput("gate")));
  ASSERT_TRUE(
      contents.connect(envelope->findOutput("out"), out->findInput("out")));
  wire(voices, "out", add<PhSignalOutputNode>(), "in");
  std::vector<PhPlayNoteNode *> plays;
  for (const int note : {60, 64, 67}) {
    plays.push_back(add<PhPlayNoteNode>());
    plays.back()->setNote(note);
    plays.back()->setLength("");
    wire(plays.back(), "notes", voices, "notes");
  }
  run();
  step(256);
  EXPECT_EQ(voices->playing(), 0);
  for (PhPlayNoteNode *play : plays)
    pulse(play, "play");
  EXPECT_NEAR(step(rate / 10).back(), 0.3f, 1e-3f) << "an envelope for each";
  EXPECT_EQ(voices->playing(), 3);
  pulse(plays[0], "release");
  EXPECT_NEAR(step(rate / 2).back(), 0.2f, 1e-3f);
  EXPECT_EQ(voices->playing(), 2);
  pulse(plays[1], "release");
  pulse(plays[2], "release");
  EXPECT_NEAR(step(rate / 2).back(), 0.0f, 1e-3f);
  EXPECT_EQ(voices->playing(), 0);
}

TEST_F(PhMusicPlayingTest, TheGraphPlaysNotesAndHearsThem) {
  auto *play = add<PhPlayNoteNode>();
  play->setNote(65);
  play->setLength("");
  auto *hear = add<PhNotesToTriggerNode>();
  wire(play, "notes", hear, "notes");
  run();
  step(256);
  pulse(play, "play");
  step(256);
  scene.update(0.01);
  EXPECT_TRUE(hear->findOutput("on")->value().toBool());
  EXPECT_EQ(hear->findOutput("number")->value().toReal(), 65.0);
  EXPECT_EQ(hear->findOutput("pressed")->revision(), 1u);
  EXPECT_EQ(hear->findOutput("released")->revision(), 0u);
  pulse(play, "release");
  step(256);
  scene.update(0.01);
  EXPECT_FALSE(hear->findOutput("on")->value().toBool());
  EXPECT_EQ(hear->findOutput("released")->revision(), 1u);

  // With a length it ends by itself, the clock standing still.
  play->setLength("10 ms");
  pulse(play, "play");
  step(rate / 20);
  scene.update(0.01);
  scene.update(0.01);
  EXPECT_EQ(hear->findOutput("pressed")->revision(), 2u);
  EXPECT_EQ(hear->findOutput("released")->revision(), 2u);
}

TEST_F(PhMusicPlayingTest, TheMusicGoesWithWhoeverPlays) {
  auto *player = add<Player>();
  auto *follower = add<PhScoreFollowerNode>();
  std::vector<PhNoteClip::Note> notes = tune();
  notes.push_back({0.0, 1.0, 40, 0.8f, 1, 1}); // the accompaniment
  follower->setClip(PhRef<PhNoteClipResource>(clipOf(notes, 15.0)));
  follower->setTrack(1);
  follower->setLeads(true);
  wire(player, "notes", follower, "notes");
  const int64_t begin = server->mixFrame() + rate / 10;
  const auto quarter = static_cast<int64_t>(rate * 0.6); // at 100
  for (size_t i = 0; i < 8; ++i)
    player->on(begin + quarter * static_cast<int64_t>(i),
               static_cast<uint32_t>(i + 1), kTune[i]);
  run();
  auto &music = server->music();
  const auto until = [&](int64_t frame) {
    while (server->mixFrame() < frame)
      step(rate / 100);
  };
  until(begin - rate / 50);
  EXPECT_FALSE(music.isPlaying()) << "nobody plays yet";
  until(begin + quarter * 7 + quarter / 4);
  EXPECT_TRUE(music.isPlaying());
  EXPECT_NEAR(music.position(), 7.25, 0.1);
  EXPECT_NEAR(music.tempo(), 100.0, 5.0);
  EXPECT_EQ(follower->findOutput("matched")->revision(), 8u);
  EXPECT_EQ(follower->findOutput("bar")->value().toReal(), 2.0);
  EXPECT_NEAR(follower->findOutput("tempo")->value().toReal(), 100.0, 1.0);

  // The next does not come: the music waits for it, and goes on with it.
  until(begin + quarter * 10);
  EXPECT_FALSE(music.isPlaying());
  EXPECT_EQ(follower->findOutput("position")->value().toReal(), 8.0);
  const int64_t late = server->mixFrame() + rate / 10;
  player->on(late, 20, kTune[8]);
  until(late + quarter / 2);
  EXPECT_TRUE(music.isPlaying());
  EXPECT_NEAR(music.position(), 8.5, 0.1);

  // Stopped by hand, it stays so until the next note.
  music.stop();
  step(rate / 100);
  step(rate / 100);
  EXPECT_FALSE(music.isPlaying());
}

TEST_F(PhMusicPlayingTest, AGraphSeesTheBeat) {
  auto *control = add<PhClockControlNode>();
  control->setTempo(120.0);
  control->setBeatsPerBar(3);
  auto *clock = add<PhClockNode>();
  clock->setEvery("1/8");
  auto *duration = add<PhNoteDurationNode>();
  duration->setLength("1/4.");
  run();
  for (int i = 0; i < 100; ++i)
    step(rate / 50); // two seconds in all: four beats
  EXPECT_TRUE(clock->findOutput("playing")->value().toBool());
  EXPECT_EQ(clock->findOutput("tempo")->value().toReal(), 120.0);
  EXPECT_EQ(clock->findOutput("bar")->value().toReal(), 2.0);
  const uint64_t ticks = clock->findOutput("ticked")->revision();
  EXPECT_GE(ticks, 7u);
  EXPECT_LE(ticks, 9u);
  EXPECT_EQ(clock->findOutput("barBegan")->revision(), 2u);
  EXPECT_DOUBLE_EQ(duration->findOutput("seconds")->value().toReal(), 0.75);

  pulse(control, "stop");
  EXPECT_FALSE(server->music().isPlaying());
  pulse(control, "rewind");
  EXPECT_NEAR(server->music().position(), 0.0, 1e-9);
}

TEST_F(PhMusicPlayingTest, APulseWaitsForTheBeat) {
  add<PhClockControlNode>()->setTempo(120.0);
  auto *wait = add<PhOnTheBeatNode>();
  wait->setEvery("1/4");
  const auto fired = [&] { return wait->findOutput("out")->revision(); };
  run();
  PhMusicalClock &music = server->music();
  while (music.position() < 0.3)
    step(rate / 100);
  pulse(wait, "in");
  pulse(wait, "in");
  EXPECT_TRUE(wait->findOutput("waiting")->value().toBool());
  while (music.position() < 0.95)
    step(rate / 100);
  EXPECT_EQ(fired(), 0u);
  while (music.position() < 1.1)
    step(rate / 100);
  EXPECT_EQ(fired(), 1u) << "two for one line are one";
  EXPECT_FALSE(wait->findOutput("waiting")->value().toBool());

  pulse(wait, "in");
  pulse(wait, "cancel");
  while (music.position() < 2.3)
    step(rate / 100);
  EXPECT_EQ(fired(), 1u);
  music.stop();
  pulse(wait, "in");
  EXPECT_EQ(fired(), 2u) << "at once while the music stands";
}

TEST_F(PhMusicPlayingTest, TheMusicIsRewoundAndStoppedOnABar) {
  auto *control = add<PhClockControlNode>();
  control->setTempo(240.0);
  control->setQuantize("1 bar");
  run();
  PhMusicalClock &music = server->music();
  while (music.position() < 1.0)
    step(rate / 100);
  pulse(control, "rewind");
  const double line = *music.momentOf(4.0);
  while (server->mixTime() < line + 0.1)
    step(rate / 100);
  EXPECT_NEAR(*music.momentOf(0.0), line, 1.0 / rate);
  pulse(control, "stop");
  EXPECT_TRUE(music.isPlaying());
  while (server->mixTime() < line + 1.2)
    step(rate / 100);
  EXPECT_FALSE(music.isPlaying());
  EXPECT_NEAR(music.position(), 4.0, 0.001);
}

TEST_F(PhMusicPlayingTest, AClipStartsAgainOnTheBeatWithoutAGap) {
  auto samples = std::make_shared<std::vector<float>>(rate);
  for (int i = 0; i < rate; ++i)
    (*samples)[i] = static_cast<float>(i + 1) / static_cast<float>(rate);
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(std::move(samples), 1, rate));
  add<PhClockControlNode>()->setTempo(120.0);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(PhRef<PhAudioClipResource>(clip));
  player->setQuantize("1/4");
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  PhMusicalClock &music = server->music();
  std::vector<float> heard;
  const int64_t begins = server->mixFrame();
  const auto goTo = [&](double quarter) {
    while (music.position() < quarter) {
      const auto more = step(rate / 100);
      heard.insert(heard.end(), more.begin(), more.end());
    }
  };
  const auto lineAt = [&](double quarter) {
    return std::llround(*music.momentOf(quarter) * rate) - begins;
  };
  goTo(0.3);
  pulse(player, "restart");
  goTo(1.3);
  pulse(player, "restart");
  goTo(2.3);
  pulse(player, "pause");
  goTo(3.3);
  const int64_t first = lineAt(1.0);
  const int64_t second = lineAt(2.0);
  const int64_t third = lineAt(3.0);
  const int64_t settles = rate / 100;
  // To within a sample: the line may be between two.
  const float near = 1.5f / static_cast<float>(rate);
  for (int64_t f = 0; f < static_cast<int64_t>(heard.size()); ++f) {
    if (f < first - 1 || f >= third + settles)
      ASSERT_EQ(heard[f], 0.0f) << f - first;
    else if (f >= first + settles && f < second - 1)
      ASSERT_NEAR(heard[f], static_cast<float>(f - first + 1) / rate, near);
    else if (f >= second + settles && f < third - 1)
      ASSERT_NEAR(heard[f], static_cast<float>(f - second + 1) / rate, near);
  }
  EXPECT_EQ(player->transport()->playbackState(), PhPlaybackState::Paused);
  EXPECT_NEAR(player->transport()->position(), 0.5, 2.0 / rate);
}

// Music somebody else plays, that a microphone hears.
TEST_F(PhMusicPlayingTest, TheClockGoesAlongWithWhatIsHeard) {
  PhMusicalClock &music = server->music();
  auto *control = add<PhClockControlNode>();
  control->setPlayOnStart(false);
  control->setTempo(90.0);
  auto *tracker = add<PhBeatTrackerNode>();
  tracker->setLeads(true);
  run();
  EXPECT_FALSE(music.isPlaying());

  const int block = rate / 100;
  const double period = 60.0 / 125.0;
  int64_t heard = 0;
  double beganAt = 0.0;
  const auto play = [&](double seconds) {
    for (int i = 0; i < std::lround(seconds * 100.0); ++i) {
      std::vector<float> sound(static_cast<size_t>(block));
      for (float &sample : sound) {
        const double since =
            std::fmod(static_cast<double>(heard++) / rate, period);
        sample = static_cast<float>(0.8 * std::exp(-since * 30.0) *
                                    std::sin(400.0 * since));
      }
      tracker->findInput("audio")->setValue(PhVariant(
          std::make_shared<PhAudioBuffer>(std::move(sound), 1, rate)));
      beganAt = server->mixTime() - static_cast<double>(heard) / rate;
      step(block);
    }
  };
  // How far the clock is from the beat that is heard.
  const auto off = [&] {
    const double now = server->mixTime();
    const double beat = music.positionAt(now) - (now - beganAt) / period;
    return beat - std::round(beat);
  };
  play(12.0);
  ASSERT_TRUE(tracker->findOutput("found")->value().toBool());
  EXPECT_TRUE(music.isPlaying());
  EXPECT_NEAR(music.tempo(), 125.0, 1.0);
  EXPECT_NEAR(off(), 0.0, 0.06);

  // The first beat of a bar, by hand: it is at the nearest beat after that.
  play(0.1);
  pulse(control, "rewind");
  play(4.0);
  EXPECT_NEAR(off(), 0.0, 0.06);
  EXPECT_NEAR(music.position(), 4.0 / period, 0.7);

  // Stopped by hand, it stays so.
  pulse(control, "stop");
  play(1.0);
  EXPECT_FALSE(music.isPlaying());
}

// Of the mix itself it is known when it is heard: the clock is on the beat to a
// few milliseconds.
TEST_F(PhMusicPlayingTest, TheClockGoesAlongWithWhatIsPlayed) {
  const double period = 0.6;
  auto samples = std::make_shared<std::vector<float>>(
      static_cast<size_t>(13.0 * rate), 0.0f);
  for (size_t f = 0; f < samples->size(); ++f) {
    const double since = std::fmod(static_cast<double>(f) / rate, period);
    (*samples)[f] = static_cast<float>(0.8 * std::exp(-since * 30.0) *
                                       std::cos(400.0 * since));
  }
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(std::move(samples), 1, rate));
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(PhRef<PhAudioClipResource>(clip));
  player->setPlayOnStart(true);
  auto *tracker = add<PhBeatTrackerNode>();
  tracker->setLeads(true);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  wire(player, "out", tracker, "signal");
  run();

  double beganAt = -1.0;
  for (int i = 0; i < 1200; ++i) {
    const int64_t from = server->mixFrame();
    const std::vector<float> heard = step(rate / 100);
    if (beganAt >= 0.0)
      continue;
    for (size_t f = 0; f < heard.size() && beganAt < 0.0; ++f)
      if (std::abs(heard[f]) > 0.1f)
        beganAt = static_cast<double>(from + static_cast<int64_t>(f)) / rate;
  }
  ASSERT_GE(beganAt, 0.0);
  ASSERT_TRUE(tracker->findOutput("found")->value().toBool());
  PhMusicalClock &music = server->music();
  EXPECT_NEAR(music.tempo(), 100.0, 0.5);
  const double now = server->mixTime();
  const double off = music.positionAt(now) - (now - beganAt) / period;
  EXPECT_NEAR((off - std::round(off)) * period, 0.0, 0.006);
}

TEST_F(PhMusicPlayingTest, TapsSetTheTempo) {
  auto *control = add<PhClockControlNode>();
  control->setTempo(200.0);
  run();
  step(rate / 10);
  const auto tapEvery = [&](double seconds, int taps) {
    for (int i = 0; i < taps; ++i) {
      pulse(control, "tap");
      step(static_cast<int>(std::lround(rate * seconds)));
    }
  };
  tapEvery(0.5, 1);
  EXPECT_DOUBLE_EQ(server->music().tempo(), 200.0) << "one says nothing";
  tapEvery(0.5, 5);
  EXPECT_NEAR(server->music().tempo(), 120.0, 1.0);
  EXPECT_DOUBLE_EQ(control->tempo(), server->music().tempo());

  // In 6/8 it is the eighths that are tapped.
  control->setBeatUnit(8);
  tapEvery(0.25, 6);
  EXPECT_NEAR(server->music().tempo(), 120.0, 2.0);
}

TEST(PhTapTempoTest, IsTheTempoOfTheLastFewTogether) {
  PhTapTempo taps;
  EXPECT_FALSE(taps.tap(100.0));
  EXPECT_NEAR(*taps.tap(100.5), 120.0, 1e-9);
  // Each seen up to half a frame early or late.
  const double off[] = {0.008, -0.008, 0.005, -0.006, 0.008, -0.003, 0.002};
  double tempo = 0.0;
  for (int i = 0; i < 7; ++i)
    tempo = *taps.tap(101.0 + 0.5 * i + off[i]);
  EXPECT_NEAR(tempo, 120.0, 1.0);
}

TEST(PhTapTempoTest, BeginsAnewAfterAPauseAndAtAnotherSpeed) {
  PhTapTempo taps;
  for (int i = 0; i < 8; ++i)
    taps.tap(0.5 * i);
  EXPECT_NEAR(*taps.tap(3.5 + 0.3), 200.0, 1e-6) << "at once, not little by "
                                                    "little";
  EXPECT_NEAR(*taps.tap(3.5 + 0.6), 200.0, 1e-6);
  EXPECT_FALSE(taps.tap(10.0)) << "after a pause";
  EXPECT_NEAR(*taps.tap(11.0), 60.0, 1e-6);
  EXPECT_NEAR(*taps.tap(11.01), 60.0, 1e-6) << "a switch that bounced";
  EXPECT_NEAR(*taps.tap(12.0), 60.0, 1e-6);
  EXPECT_FALSE(taps.tap(1.0)) << "of another clock";
}

// Nothing is heard, and nothing was opened for it: what a graph for lamps is.
class PhSilentMusicTest : public ::testing::Test {
protected:
  void SetUp() override { ASSERT_TRUE(PhEngine::instance().initialize()); }
  void TearDown() override { PhEngine::instance().finalize(); }
};

TEST_F(PhSilentMusicTest, TheBeatGoesOnWhereNothingIsHeard) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_FALSE(server->isOpened());
  PhGraphScene scene;
  scene.graph().addNode(std::make_shared<PhClockControlNode>());
  auto *clock = scene.graph().addNode(std::make_shared<PhClockNode>());
  scene.load();
  scene.start();
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  double position = 0.0;
  while (position < 0.2 && std::chrono::steady_clock::now() < end) {
    scene.update(0.01);
    position = clock->findOutput("position")->value().toReal();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_GE(position, 0.2);
  scene.stop();
  scene.unload();
}

// A timeline is timed by the mix, which nothing had started.
TEST_F(PhSilentMusicTest, ATimelineGoesOnWhereNothingIsHeard) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_FALSE(server->isOpened());
  PhScene3d scene;
  auto *component = static_cast<PhTimelineComponent3d *>(
      scene.createNode("Show")->createComponent("TimelineComponent3d"));
  component->setAutoPlay(false);
  PhTimeline timeline;
  timeline.setDuration(60.0);
  component->setTimeline(timeline);
  scene.load();
  scene.start();
  scene.update(0.01);
  EXPECT_FALSE(server->isOpened()) << "for one that does not play";

  component->play();
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (component->player().position() < 0.2 &&
         std::chrono::steady_clock::now() < end) {
    scene.update(0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_GE(component->player().position(), 0.2);
  scene.stop();
  scene.unload();
}
