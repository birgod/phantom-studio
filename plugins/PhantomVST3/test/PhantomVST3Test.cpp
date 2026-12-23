// Runs the plugins of TestVst3.cpp, which count what a host must not do.

#include <PhEngine.hpp>
#include <audio/plugin/PhAudioPluginInstance.hpp>
#include <audio/plugin/PhAudioPluginModule.hpp>
#include "PhVst3Format.hpp"
#include "PhVst3Host.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

struct Host : PhAudioPluginHost {
  std::map<uint32_t, double> moved;
  int states = 0;
  int lists = 0;
  int restarts = 0;
  PhAudioPluginSize size;

  void parameterMoved(uint32_t id, double value) override { moved[id] = value; }
  void stateChanged() override { ++states; }
  void parametersChanged() override { ++lists; }
  void restartNeeded() override { ++restarts; }
  void editorResized(PhAudioPluginSize to) override { size = to; }
};

struct Reports : PhAudioPluginReports {
  std::map<uint32_t, double> moved_;
  void moved(uint32_t id, double value) override { moved_[id] = value; }
};

const std::string kGain = "0102030405060708090A0B0C0D0E0F10";
const std::string kSynth = "00000021000000220000002300000024";

class PhantomVST3Test : public ::testing::Test {
protected:
  static constexpr int kFrames = 64;
  PhVst3Format format{std::vector<std::string>{PH_TEST_VST3_DIR}};
  std::shared_ptr<PhAudioPluginModule> module;
  std::string path;
  Host host;
  Reports reports;
  std::unique_ptr<PhAudioPlugin> plugin;
  std::vector<std::vector<float>> output;
  PhAudioEventList played;
  bool hearsAll = false; // the further outputs too
  float extra = 0.0f;    // what goes in at the further input; none at 0

  void SetUp() override {
    const auto found = format.candidates();
    ASSERT_EQ(found.size(), 1u);
    path = found[0].path;
    std::string why;
    module = PhAudioPluginModule::load(path, why); // for its counts
    ASSERT_NE(module, nullptr) << why;
  }
  void TearDown() override {
    plugin.reset();
    if (!module)
      return;
    EXPECT_EQ(count("phTestFaults"), 0);
    EXPECT_EQ(count("phTestFiles"), 0);
  }
  int count(const char *name) const {
    return reinterpret_cast<int (*)()>(module->symbol(name))();
  }
  void open(const std::string &id, bool starts = true) {
    PhAudioPluginInfo info;
    info.format = "VST3";
    info.path = path;
    info.id = id;
    std::string why;
    plugin = format.open(info, host, why);
    ASSERT_NE(plugin, nullptr) << why;
    if (starts)
      ASSERT_TRUE(plugin->start({48000, kFrames}));
  }
  // The last frame of the first channel.
  float play(const PhAudioEventList &notes = {},
             std::vector<PhAudioPluginChange> changes = {}, float in = 0.25f,
             float side = 0.0f, PhAudioTransport transport = {}) {
    const PhAudioPluginShape shape = plugin->shape();
    const std::vector<float> input(kFrames, in), key(kFrames, side);
    const std::vector<const float *> from(shape.inputs, input.data());
    const std::vector<const float *> keys(shape.sidechain, key.data());
    output.assign(shape.made(), std::vector<float>(kFrames, 0.0f));
    const std::vector<float> beyond(kFrames, extra);
    const std::vector<const float *> more(shape.taken(), beyond.data());
    std::vector<float *> to;
    for (auto &channel : output)
      to.push_back(channel.data());
    if (!hearsAll)
      std::fill(to.begin() + shape.outputs, to.end(), nullptr);
    played.clear();
    PhAudioPluginBlock block;
    block.input = from.data();
    block.sidechain = keys.data();
    if (extra != 0.0f)
      block.furtherInput = more.data();
    block.output = to.data();
    block.frames = kFrames;
    block.notes = &notes;
    block.played = &played;
    block.changes = changes;
    block.transport = transport;
    block.reports = &reports;
    plugin->process(block);
    return output[0].back();
  }
  static PhAudioEventList one(PhAudioEventType type, int offset, int number,
                              float value, uint32_t note, int channel = 1) {
    PhAudioEvent event;
    event.type = type;
    event.offset = offset;
    event.number = static_cast<int16_t>(number);
    event.value = value;
    event.note = note;
    event.channel = static_cast<int16_t>(channel);
    PhAudioEventList list;
    list.add(event);
    return list;
  }
};

TEST_F(PhantomVST3Test, AFileIsLookedInto) {
  const auto found = format.look(path);
  ASSERT_EQ(found.size(), 2u) << "without the half that has the knobs";
  EXPECT_EQ(found[0].id, kGain);
  EXPECT_EQ(found[0].name, "Gain");
  EXPECT_EQ(found[0].vendor, "Somebody");
  EXPECT_EQ(found[0].version, "1.2");
  EXPECT_FALSE(found[0].instrument);
  EXPECT_EQ(found[1].id, kSynth);
  EXPECT_EQ(found[1].vendor, "Test") << "the file's";
  EXPECT_TRUE(found[1].instrument);
  EXPECT_TRUE(format.look(path + "-not").empty());
  std::string why;
  PhAudioPluginInfo info;
  info.path = path;
  for (const std::string id : {"none", "0102030405060708090A0B0C0D0E0F11"}) {
    info.id = id;
    EXPECT_EQ(format.open(info, host, why), nullptr);
    EXPECT_FALSE(why.empty());
  }
}

TEST_F(PhantomVST3Test, AnEffectWorksOnTheSound) {
  open(kGain);
  EXPECT_EQ(plugin->shape(),
            (PhAudioPluginShape{2, 1, 2, {{"Direct", 2}}, {{"Extra", 2}}}));
  EXPECT_EQ(plugin->latency(), 64);
  EXPECT_FLOAT_EQ(play(), 0.25f);
  EXPECT_FLOAT_EQ(play({}, {{7, 1.0}}), 0.5f);
  EXPECT_FLOAT_EQ(play({}, {}, 0.25f, 0.1f), 0.6f);
  EXPECT_FLOAT_EQ(output[1].front(), 0.6f);
  EXPECT_EQ(plugin->value(7), 1.0) << "the other half has heard";
  EXPECT_EQ(plugin->value(13), 1.0) << "and of the meter";
  EXPECT_EQ(reports.moved_.at(13), 1.0);
  EXPECT_FLOAT_EQ(play({}, {{9, 1.0 / 3.0}}), 0.125f) << "turned by itself";
  EXPECT_EQ(reports.moved_.at(7), 0.25);
  plugin->silence();
  EXPECT_FLOAT_EQ(play(), 0.125f);
  EXPECT_TRUE(plugin->start({44100, kFrames}));
  EXPECT_FLOAT_EQ(play(), 0.125f);
}

TEST_F(PhantomVST3Test, FurtherInputsAreHeard) {
  open(kGain);
  EXPECT_FLOAT_EQ(play(), 0.25f);
  extra = 0.01f;
  EXPECT_FLOAT_EQ(play(), 0.35f);
  EXPECT_FLOAT_EQ(output[1].front(), 0.35f);
  extra = 0.0f;
  EXPECT_FLOAT_EQ(play(), 0.25f);
}

TEST_F(PhantomVST3Test, FurtherOutputsAreHeardByThemselves) {
  open(kGain);
  hearsAll = true;
  EXPECT_FLOAT_EQ(play(), 0.25f);
  ASSERT_EQ(output.size(), 4u);
  EXPECT_FLOAT_EQ(output[1].back(), 0.25f);
  EXPECT_FLOAT_EQ(output[2].front(), 100.0f);
  EXPECT_FLOAT_EQ(output[3].back(), 100.0f);
  hearsAll = false;
  EXPECT_FLOAT_EQ(play(), 0.25f);
}

TEST_F(PhantomVST3Test, ItsKnobsAreListed) {
  open(kGain, false);
  const auto knobs = plugin->parameters();
  ASSERT_EQ(knobs.size(), 3u) << "without the hidden one and MIDI's";
  EXPECT_EQ(knobs[0].id, 7u);
  EXPECT_EQ(knobs[0].name, "Gain");
  EXPECT_EQ(knobs[0].group, "Main/Amp");
  EXPECT_EQ(knobs[0].initial, 0.5);
  EXPECT_EQ(knobs[1].steps, 3);
  EXPECT_TRUE(knobs[2].readOnly);
  EXPECT_EQ(plugin->text(7, 0.5), "100 %");
  EXPECT_EQ(plugin->text(9, 1.0), "");
  // Turned while nothing plays: both halves have it.
  plugin->apply(std::vector<PhAudioPluginChange>{{7, 0.75}});
  EXPECT_EQ(plugin->value(7), 0.75);
  EXPECT_EQ(host.moved.at(13), 0.75);
  ASSERT_TRUE(plugin->start({48000, kFrames}));
  EXPECT_FLOAT_EQ(play(), 0.375f);
}

TEST_F(PhantomVST3Test, TheHalvesTalk) {
  open(kGain); // it says as it starts that its latency is another
  EXPECT_EQ(host.lists, 0);
  plugin->idle();
  EXPECT_EQ(host.lists, 1) << "from one through the other to us";
  EXPECT_EQ(host.restarts, 0) << "but it is not";
}

TEST_F(PhantomVST3Test, NotesReachItAtTheirSample) {
  open(kSynth);
  EXPECT_EQ(plugin->shape(), (PhAudioPluginShape{0, 0, 2}));
  using enum PhAudioEventType;
  EXPECT_EQ(play(one(NoteOn, 10, 60, 1.0f, 5)), 1.0f);
  EXPECT_EQ(output[0][9], 0.0f);
  EXPECT_EQ(output[0][10], 1.0f);
  ASSERT_EQ(played.size(), 1u) << "what it plays itself";
  EXPECT_EQ(played[0].offset, 10);
  EXPECT_EQ(played[0].number, 60);
  EXPECT_EQ(played[0].channel, 1);
  EXPECT_EQ(play(one(NoteOn, 0, 60, 1.0f, 6)), 2.0f);
  EXPECT_EQ(play(one(NoteOff, 0, 60, 0.0f, 5)), 1.0f);
  EXPECT_EQ(play(one(NoteOff, 0, 60, 0.0f, 99)), 1.0f) << "none of its";
  EXPECT_FLOAT_EQ(play(one(Pressure, 0, 60, 0.25f, 6)), 1.25f);
  // MIDI's controllers are knobs of it.
  EXPECT_NEAR(play(one(PitchBend, 0, 0, 0.5f, 0)), 1.75f, 1e-6f);
  play(one(PitchBend, 0, 0, 0.0f, 0));
  EXPECT_FLOAT_EQ(play(one(Control, 0, 64, 1.0f, 0)), 1.25f) << "not this one";
  EXPECT_FLOAT_EQ(play(one(Program, 0, 40, 0.0f, 0)), 41.25f);
  play(one(Program, 0, 0, 0.0f, 0));
  EXPECT_FLOAT_EQ(play(one(Silence, 0, 0, 0.0f, 0)), 0.25f);
  play(one(NoteOn, 0, 60, 1.0f, 7));
  plugin->silence();
  EXPECT_FLOAT_EQ(play(), 0.25f);
}

TEST_F(PhantomVST3Test, WhatItSavesItReads) {
  open(kGain);
  play({}, {{7, 0.75}});
  const auto saved = plugin->state();
  EXPECT_EQ(saved.size(), 4 + 2 * sizeof(double));
  open(kGain);
  EXPECT_TRUE(plugin->setState(saved));
  EXPECT_EQ(plugin->value(7), 0.75) << "both halves have it";
  EXPECT_FLOAT_EQ(play(), 0.375f);
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(3)));
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(100, 0xff)));
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(10, 0)));

  open(kSynth);
  play(one(PhAudioEventType::Program, 0, 40, 0.0f, 0));
  const auto one = plugin->state();
  open(kSynth);
  EXPECT_TRUE(plugin->setState(one));
  EXPECT_FLOAT_EQ(play(), 40.0f);
}

TEST_F(PhantomVST3Test, WhatIsTurnedInItsWindowIsHeard) {
  open(kGain);
  ASSERT_TRUE(plugin->hasEditor());
  EXPECT_FALSE(plugin->openEditor(nullptr));
  int parent = 0;
  ASSERT_TRUE(plugin->openEditor(&parent));
  EXPECT_EQ(host.size.width, 400) << "it grew as it opened";
  EXPECT_EQ(plugin->editorSize().height, 300);
  EXPECT_EQ(host.moved.at(7), 0.75);
  EXPECT_TRUE(plugin->wantsApply());
  EXPECT_FLOAT_EQ(play(), 0.375f);
  EXPECT_FALSE(plugin->wantsApply());
  EXPECT_TRUE(plugin->isEditorResizable());
  EXPECT_EQ(plugin->resizeEditor({100, 500}).height, 200);
  EXPECT_EQ(plugin->editorSize().height, 200);
  plugin->closeEditor();
  // One that is still open goes with its plugin.
  ASSERT_TRUE(plugin->openEditor(&parent));
  open(kSynth);
  EXPECT_FALSE(plugin->hasEditor());
}

// Run as a project runs it, with its knobs turned from outside.
TEST_F(PhantomVST3Test, ItRunsInTheEngine) {
  PhAudioPluginInfo info = format.look(path).at(0);
  info.path = path; // the library's to fill in
  PhAudioPluginInstance instance(info);
  std::string why;
  ASSERT_TRUE(instance.open(format, why)) << why;
  instance.setValue(*instance.find("Mode"), 1.0 / 3.0, true);
  for (int i = 0; i < 4; ++i)
    instance.update();
  EXPECT_EQ(instance.value(*instance.find("Gain")), 0.25)
      << "it moved that itself, with nothing playing";
  EXPECT_EQ(instance.value(*instance.find("Level")), 0.25);
  const auto saved = instance.state();
  instance.setValue(*instance.find("Gain"), 1.0, true);
  ASSERT_TRUE(instance.setState(saved));
  EXPECT_EQ(instance.value(*instance.find("Gain")), 0.25);
  instance.close();
}

TEST(PhVst3HostTest, TextsAndIdsAreRead) {
  EXPECT_EQ(vst3::phTextOf(u"\u00e4\u3042\U0001f3b9", 128),
            "\u00e4\u3042\U0001f3b9");
  EXPECT_EQ(vst3::phTextOf(u"abc", 2), "ab");
  EXPECT_EQ(vst3::phTextOf(u"\xd83c", 1), "\ufffd") << "half of one";
  Steinberg::TUID id;
  ASSERT_TRUE(vst3::phIdOf(kGain, id));
  EXPECT_EQ(vst3::phDigitsOf(id), kGain);
  EXPECT_FALSE(vst3::phIdOf("0102", id));
  EXPECT_FALSE(vst3::phIdOf("0102030405060708090A0B0C0D0E0FG0", id));
}

} // namespace
