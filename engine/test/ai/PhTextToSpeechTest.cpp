#include "PhEngine.hpp"
#include "ai/PhSpeechText.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/PhAudioQueueSource.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/ai/PhTextToSpeechNode.hpp"
#include "graph/nodes/ai/PhVoiceNode.hpp"
#include "graph/nodes/audio/PhAudioOutNode.hpp"
#include "graph/nodes/audio/PhEnergyDetectorNode.hpp"
#include "graph/nodes/audio/PhVoiceActivityNode.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// ── Sentences ───────────────────────────────────────────────────────────────

TEST(PhSpeechText, SplitsJapaneseAtItsSentenceEnds) {
  EXPECT_EQ(
      phSplitSpeech("こんにちは。今日はいい天気ですね！散歩しましょうか？"),
      (std::vector<std::string>{"こんにちは。", "今日はいい天気ですね！",
                                "散歩しましょうか？"}));
}

// A line of dialogue is said in one breath, and what ends a sentence takes
// the brackets and marks that follow it.
TEST(PhSpeechText, KeepsDialogueAndClosingMarksTogether) {
  EXPECT_EQ(phSplitSpeech("「はい。そうです。」と彼は言った。本当に！？"),
            (std::vector<std::string>{"「はい。そうです。」と彼は言った。",
                                      "本当に！？"}));
}

TEST(PhSpeechText, AFullStopEndsASentenceOnlyBeforeASpace) {
  EXPECT_EQ(
      phSplitSpeech("Hello there. Pi is 3.14 today! OK"),
      (std::vector<std::string>{"Hello there.", "Pi is 3.14 today!", "OK"}));
}

TEST(PhSpeechText, ALineBreakEndsOneAndBlankLinesSayNothing) {
  EXPECT_EQ(phSplitSpeech("一行目\n\n  二行目「閉じない\n三行目"),
            (std::vector<std::string>{"一行目", "二行目「閉じない", "三行目"}));
  EXPECT_TRUE(phSplitSpeech(" \n\t ").empty());
}

// Too long for a service at once: cut at a comma when there is one, and
// never inside a character.
TEST(PhSpeechText, CutsWhatIsTooLongAtACommaAndNeverInsideACharacter) {
  const auto pieces = phSplitSpeech("あいうえお、かきくけこさしすせそ", 30);
  ASSERT_EQ(pieces.size(), 2u);
  EXPECT_EQ(pieces[0], "あいうえお、");
  EXPECT_EQ(pieces[1], "かきくけこさしすせそ");

  std::string long_;
  for (int i = 0; i < 300; ++i)
    long_ += "あ";
  for (const auto &piece : phSplitSpeech(long_, 100)) {
    EXPECT_LE(piece.size(), 100u);
    EXPECT_EQ(piece.size() % 3, 0u) << "cut inside a character";
  }
}

// ── The queue the mix reads ─────────────────────────────────────────────────

TEST(PhAudioQueueSource, PlaysInOrderAtTheMixesWidth) {
  PhAudioQueueSource queue(1, 8);
  const float a[] = {1, 2, 3};
  const float b[] = {4, 5};
  EXPECT_EQ(queue.write(a, 3), 3u);
  EXPECT_EQ(queue.write(b, 2), 2u);
  EXPECT_EQ(queue.queuedFrames(), 5u);

  float out[8] = {};
  ASSERT_EQ(queue.read(out, 4, 2), 4); // mono spreads to both
  EXPECT_EQ(out[0], 1);
  EXPECT_EQ(out[1], 1);
  EXPECT_EQ(out[6], 4);
  EXPECT_EQ(out[7], 4);
  EXPECT_EQ(queue.read(out, 4, 2), 1);
  EXPECT_EQ(out[0], 5);
  EXPECT_EQ(queue.queuedFrames(), 0u);
}

// What does not fit waits with the writer; the ring goes round.
TEST(PhAudioQueueSource, TakesOnlyWhatFitsAndGoesRound) {
  PhAudioQueueSource queue(1, 4);
  const float a[] = {1, 2, 3, 4, 5, 6};
  EXPECT_EQ(queue.write(a, 6), 4u);
  float out[4] = {};
  ASSERT_EQ(queue.read(out, 3, 1), 3);
  EXPECT_EQ(queue.write(a + 4, 2), 2u);
  ASSERT_EQ(queue.read(out, 4, 1), 3);
  EXPECT_EQ(out[0], 4);
  EXPECT_EQ(out[1], 5);
  EXPECT_EQ(out[2], 6);
}

// clear() needs no answer from the mix: the next read skips to where
// hearing resumes.
TEST(PhAudioQueueSource, ClearDropsWhatWasWritten) {
  PhAudioQueueSource queue(1, 8);
  const float a[] = {1, 2, 3};
  queue.write(a, 3);
  queue.clear();
  EXPECT_EQ(queue.queuedFrames(), 0u);
  const float b[] = {9};
  queue.write(b, 1);
  float out[4] = {};
  ASSERT_EQ(queue.read(out, 4, 1), 1);
  EXPECT_EQ(out[0], 9);
}

// ── Graph ───────────────────────────────────────────────────────────────────

namespace {
// What a voice was asked to say, and in what voice and speed.
struct Said {
  std::string text;
  std::string voice;
  float speed = 1.0f;
};

// Says each sentence as two pieces of 10 ms at 24 kHz, the first at 0.5 and
// the second at 0.25; when held, keeps making sound until told to stop.
class Speaker {
public:
  std::mutex mutex;
  std::vector<Said> said;
  std::vector<std::string> prepared;
  std::atomic<bool> hold{false};
  std::atomic<bool> fail{false};

  PhAiResponse say(const Said &what,
                   const PhSpeechSynthesizer::AudioCallback &onAudio) {
    {
      std::lock_guard lock(mutex);
      said.push_back(what);
    }
    PhAiResponse response;
    if (fail) {
      response.errorMessage = "the engine is not running";
      return response;
    }
    response.ok = true;
    std::vector<float> first(240, 0.5f);
    if (!onAudio(first, 24000))
      return response;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (hold && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      if (!onAudio(first, 24000))
        return response;
    }
    std::vector<float> second(240, 0.25f);
    onAudio(second, 24000);
    return response;
  }
  std::vector<Said> requests() {
    std::lock_guard lock(mutex);
    return said;
  }
};

// A voice node of the test's own: its settings are a voice and a speed.
class TestVoiceNode : public PhVoiceNode {
public:
  std::shared_ptr<Speaker> speaker;
  std::string voice;
  float speed = 1.0f;

  std::shared_ptr<PhSpeechSynthesizer> synthesizer() const override {
    class Voice : public PhSpeechSynthesizer {
    public:
      std::shared_ptr<Speaker> speaker;
      Said settings;
      PhAiResponse synthesize(const std::string &text,
                              const AudioCallback &onAudio) override {
        Said what = settings;
        what.text = text;
        return speaker->say(what, onAudio);
      }
      void prepare() override {
        std::lock_guard lock(speaker->mutex);
        speaker->prepared.push_back(settings.voice);
      }
    };
    auto made = std::make_shared<Voice>();
    made->speaker = speaker;
    made->settings = {{}, voice, speed};
    return made;
  }
};

class SpeechGraph : public ::testing::Test {
protected:
  std::shared_ptr<Speaker> speaker = std::make_shared<Speaker>();
  PhGraphScene scene;
  TestVoiceNode *voice = nullptr;
  PhTextToSpeechNode *tts = nullptr;
  std::vector<float> heard; // everything put out on `audio`

  void SetUp() override {
    auto &engine = PhEngine::getInstance();
    if (!engine.findSubsystem<PhAudioServer>())
      engine.registerSubsystem(std::make_unique<PhAudioServer>());
    voice = add<TestVoiceNode>();
    voice->speaker = speaker;
    tts = add<PhTextToSpeechNode>();
    ASSERT_TRUE(scene.graph().connectByPortNames(voice, "voice", tts, "voice"));
  }

  void TearDown() override { scene.stop(); }

  std::vector<PhGraphNode *> nodes;
  std::map<const PhGraphPort *, uint64_t> baseline;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    scene.graph().addNode(std::move(node));
    nodes.push_back(raw);
    return raw;
  }

  // Starts the graph; pulses are counted from here.
  void start() {
    scene.start();
    for (auto *node : nodes)
      for (const auto *port : node->getOutputs())
        baseline[port] = port->revision();
  }

  PhVariant output(PhGraphNode *node, const std::string &name) {
    return node->findOutput(name)->value();
  }
  // How many times an exec output fired. Not its value: a node numbers its
  // pulses with one counter for all of its outputs.
  int64_t pulses(PhGraphNode *node, const std::string &name) {
    const PhGraphPort *port = node->findOutput(name);
    return int64_t(port->revision() - baseline[port]);
  }
  void pulse(PhGraphNode *node, const std::string &input) {
    auto *port = node->findInput(input);
    port->receivePulse();
  }
  void say(const std::string &text) {
    tts->findInput("text")->setValue(PhVariant(text));
  }

  // One graph step, keeping what came out on `audio`.
  void step() {
    const uint64_t before = tts->findOutput("audio")->revision();
    scene.graph().process();
    if (tts->findOutput("audio")->revision() != before)
      if (auto buffer = output(tts, "audio").getAs<PhAudioBuffer>())
        heard.insert(heard.end(), buffer->samples().begin(),
                     buffer->samples().end());
  }

  bool runUntil(const std::function<bool()> &done) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      step();
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }
};
} // namespace

// Each sentence is asked for on its own, in order, and the sound of all of
// them comes out on `audio`.
TEST_F(SpeechGraph, SaysEachSentenceInTurn) {
  voice->voice = "8";
  voice->speed = 1.5f;
  start();
  say("こんにちは。さようなら。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 1; }));
  for (int i = 0; i < 3; ++i)
    step();

  const auto requests = speaker->requests();
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[0].text, "こんにちは。");
  EXPECT_EQ(requests[1].text, "さようなら。");
  EXPECT_EQ(requests[0].voice, "8");
  EXPECT_FLOAT_EQ(requests[0].speed, 1.5f);
  EXPECT_EQ(pulses(tts, "started"), 1);
  EXPECT_EQ(heard.size(), 4u * 240u);
  EXPECT_FLOAT_EQ(heard.front(), 0.5f);
  EXPECT_FLOAT_EQ(heard.back(), 0.25f);
  EXPECT_EQ(output(tts, "audio").getAs<PhAudioBuffer>()->sampleRate(), 24000);
  EXPECT_FALSE(output(tts, "busy").toBool());
}

// What the pin held when the graph started is not something to say.
TEST_F(SpeechGraph, SaysNothingOfWhatWasThereBeforeTheStart) {
  say("前からあった");
  start();
  for (int i = 0; i < 20; ++i)
    step();
  EXPECT_TRUE(speaker->requests().empty());
}

// Once `speak` is used, only a pulse speaks: a reply wired to both `text`
// and `speak` is said once, and the same reply again is said again.
TEST_F(SpeechGraph, OncePulsedOnlyAPulseSpeaks) {
  start();
  say("一回目。");
  pulse(tts, "speak");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 1; }));
  say("二回目。"); // no pulse: not said
  for (int i = 0; i < 20; ++i)
    step();
  EXPECT_EQ(speaker->requests().size(), 1u);
  pulse(tts, "speak");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 2; }));
  const auto requests = speaker->requests();
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[1].text, "二回目。");
}

// `stop` cuts what is being made: no `done`, nothing more on `audio`.
TEST_F(SpeechGraph, StopCutsWhatIsBeingSaid) {
  speaker->hold = true;
  start();
  say("長い話。続き。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "started") == 1; }));
  pulse(tts, "stop");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "stopped") == 1; }));
  ASSERT_TRUE(runUntil([&] { return !output(tts, "busy").toBool(); }));
  const size_t after = heard.size();
  for (int i = 0; i < 20; ++i)
    step();
  EXPECT_EQ(heard.size(), after);
  EXPECT_EQ(pulses(tts, "done"), 0);
  EXPECT_EQ(speaker->requests().size(), 1u); // the second sentence never
}

// Interrupt: something new to say cuts what is being said.
TEST_F(SpeechGraph, InterruptSaysTheNewThingInstead) {
  tts->setWhenBusy(PhSpeechWhenBusy::Interrupt);
  speaker->hold = true;
  start();
  say("古い話。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "started") == 1; }));
  speaker->hold = false;
  say("新しい話。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 1; }));
  EXPECT_EQ(pulses(tts, "stopped"), 1);
  const auto requests = speaker->requests();
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[1].text, "新しい話。");
}

TEST_F(SpeechGraph, AFailureFiresFailedAndSaysWhy) {
  speaker->fail = true;
  start();
  say("話す。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "failed") == 1; }));
  EXPECT_EQ(output(tts, "error").toString(), "the engine is not running");
  EXPECT_EQ(pulses(tts, "done"), 0);
}

// The voice is got ready when the graph starts, not when the first thing is
// said.
TEST_F(SpeechGraph, GetsTheVoiceReadyOnStart) {
  voice->voice = "3";
  start();
  scene.stop(); // waits for it
  std::lock_guard lock(speaker->mutex);
  ASSERT_EQ(speaker->prepared.size(), 1u);
  EXPECT_EQ(speaker->prepared[0], "3");
}

// The voice is taken as it is when something arrives to be said: a change
// to the voice node is heard from the next text.
TEST_F(SpeechGraph, AChangeToTheVoiceIsHeardFromTheNextText) {
  voice->voice = "3";
  start();
  say("一つ目。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 1; }));
  voice->voice = "8";
  say("二つ目。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 2; }));
  const auto requests = speaker->requests();
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[0].voice, "3");
  EXPECT_EQ(requests[1].voice, "8");
}

// With no voice wired in, it says so and fails rather than say nothing.
TEST_F(SpeechGraph, WithoutAVoiceItSaysSo) {
  for (auto *connection : scene.graph().connectionsForNode(tts))
    scene.graph().removeConnection(connection);
  start();
  say("話す。");
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "failed") == 1; }));
  EXPECT_NE(output(tts, "error").toString().find("no voice"), std::string::npos)
      << output(tts, "error").toString();
  EXPECT_TRUE(speaker->requests().empty());
}

// Audio Out plays what arrives, in turn, at the mix's rate, and says when it
// starts and when there is nothing left.
TEST_F(SpeechGraph, AudioOutPlaysWhatArrivesAndSaysWhenItIsDone) {
  auto *mixer = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  auto *out = add<PhAudioOutNode>();
  ASSERT_TRUE(scene.graph().connectByPortNames(tts, "audio", out, "audio"));
  start();
  say("話す。");
  ASSERT_TRUE(runUntil([&] { return pulses(out, "started") == 1; }));
  EXPECT_TRUE(output(out, "playing").toBool());
  ASSERT_TRUE(runUntil([&] { return pulses(tts, "done") == 1; }));
  for (int i = 0; i < 3; ++i)
    step();

  // 20 ms at 24 kHz is 40 ms at 48 kHz, short of the filter's tail.
  std::vector<float> mixed;
  std::vector<float> block(2 * 256);
  for (int i = 0; i < 16; ++i) {
    std::fill(block.begin(), block.end(), 0.0f);
    mixer->renderMix(block.data(), 256, 2);
    mixed.insert(mixed.end(), block.begin(), block.end());
  }
  size_t loud = 0;
  for (size_t f = 0; f < mixed.size() / 2; ++f)
    if (std::abs(mixed[f * 2]) > 0.1f)
      ++loud;
  EXPECT_NEAR(double(loud), 2 * 480.0, 40.0);
  EXPECT_NEAR(mixed[2 * 200], 0.5f, 0.02f);  // the first piece
  EXPECT_NEAR(mixed[2 * 700], 0.25f, 0.02f); // the second
  ASSERT_TRUE(runUntil([&] { return pulses(out, "ended") == 1; }));
  EXPECT_FALSE(output(out, "playing").toBool());
}

TEST_F(SpeechGraph, AudioOutStopDropsWhatWaits) {
  auto *mixer = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  auto *out = add<PhAudioOutNode>();
  start();
  out->findInput("audio")->setValue(PhVariant(std::make_shared<PhAudioBuffer>(
      std::vector<float>(48000, 0.5f), 1, 48000)));
  step();
  EXPECT_TRUE(output(out, "playing").toBool());
  pulse(out, "stop");
  step();
  EXPECT_FALSE(output(out, "playing").toBool());
  EXPECT_EQ(pulses(out, "ended"), 1);
  std::vector<float> block(2 * 256, 0.0f);
  mixer->renderMix(block.data(), 256, 2);
  EXPECT_FLOAT_EQ(*std::max_element(block.begin(), block.end()), 0.0f);
}

// A Voice Activity node told not to listen -- while its own voice plays --
// cuts nothing out of what it hears.
TEST_F(SpeechGraph, VoiceActivityDoesNotListenWhileTold) {
  auto *detector = add<PhEnergyDetectorNode>();
  auto *vad = add<PhVoiceActivityNode>();
  ASSERT_TRUE(
      scene.graph().connectByPortNames(detector, "detector", vad, "detector"));
  start();
  size_t t = 0;
  auto feed = [&](float level, int blocks) {
    for (int i = 0; i < blocks; ++i) {
      std::vector<float> samples(480);
      for (auto &s : samples)
        s = level * float(std::sin(2 * std::numbers::pi * 300 * t++ / 48000.0));
      vad->findInput("audio")->setValue(PhVariant(
          std::make_shared<PhAudioBuffer>(std::move(samples), 1, 48000)));
      scene.graph().process();
    }
  };
  vad->findInput("listen")->setValue(PhVariant(false));
  feed(0.0f, 30);
  feed(0.5f, 40);
  EXPECT_EQ(pulses(vad, "started"), 0);
  EXPECT_FALSE(output(vad, "speaking").toBool());
  vad->findInput("listen")->setValue(PhVariant(true));
  feed(0.0f, 30);
  feed(0.5f, 40);
  EXPECT_EQ(pulses(vad, "started"), 1);
}

// Push to talk beside hands-free: while `talk` is true a Voice Activity node in
// Voice records whatever it hears, the detector not asked, and puts it out as
// `talk` goes false.
TEST_F(SpeechGraph, VoiceActivityRecordsWhileTalkIsHeld) {
  auto *detector = add<PhEnergyDetectorNode>();
  auto *vad = add<PhVoiceActivityNode>();
  ASSERT_TRUE(
      scene.graph().connectByPortNames(detector, "detector", vad, "detector"));
  start();
  auto feed = [&](float level, int blocks) {
    for (int i = 0; i < blocks; ++i) {
      vad->findInput("audio")->setValue(
          PhVariant(std::make_shared<PhAudioBuffer>(
              std::vector<float>(480, level), 1, 48000)));
      scene.graph().process();
    }
  };
  feed(0.0f, 10);
  vad->findInput("talk")->setValue(PhVariant(true));
  feed(0.0f, 25); // quiet: the detector would hear nothing
  EXPECT_TRUE(output(vad, "speaking").toBool());
  EXPECT_EQ(pulses(vad, "ended"), 0);
  vad->findInput("talk")->setValue(PhVariant(false));
  feed(0.0f, 2);
  EXPECT_EQ(pulses(vad, "ended"), 1);
  const auto said = output(vad, "utterance").getAs<PhAudioBuffer>();
  ASSERT_TRUE(said);
  EXPECT_EQ(said->samples().size(), 25u * 480u);
  EXPECT_FALSE(output(vad, "speaking").toBool());
}
