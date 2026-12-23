// Runs the plugins of TestClap.cpp, which count what a host must not do.

#include <PhEngine.hpp>
#include <audio/plugin/PhAudioPluginInstance.hpp>
#include <audio/plugin/PhAudioPluginModule.hpp>
#include "PhClapFormat.hpp"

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

class PhantomCLAPTest : public ::testing::Test {
protected:
  static constexpr int kFrames = 64;
  PhClapFormat format{std::vector<std::string>{PH_TEST_CLAP_DIR}};
  std::shared_ptr<PhAudioPluginModule> module;
  std::string path;
  Host host;
  Reports reports;
  std::unique_ptr<PhAudioPlugin> plugin;
  std::vector<std::vector<float>> output;
  PhAudioEventList played;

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
    info.format = "CLAP";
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
    output.assign(shape.outputs, std::vector<float>(kFrames, 0.0f));
    std::vector<float *> to;
    for (auto &channel : output)
      to.push_back(channel.data());
    played.clear();
    PhAudioPluginBlock block;
    block.input = from.data();
    block.sidechain = keys.data();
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

TEST_F(PhantomCLAPTest, AFileIsLookedInto) {
  const auto found = format.look(path);
  ASSERT_EQ(found.size(), 3u);
  EXPECT_EQ(found[0].id, "test.gain");
  EXPECT_EQ(found[0].name, "Gain");
  EXPECT_EQ(found[0].vendor, "Test");
  EXPECT_EQ(found[0].version, "1.2");
  EXPECT_FALSE(found[0].instrument);
  EXPECT_TRUE(found[1].instrument);
  EXPECT_EQ(found[2].vendor, "") << "it names none";
  EXPECT_TRUE(format.look(path + "-not").empty());
  std::string why;
  PhAudioPluginInfo info;
  info.path = path;
  info.id = "test.none";
  EXPECT_EQ(format.open(info, host, why), nullptr);
  EXPECT_FALSE(why.empty());
}

TEST_F(PhantomCLAPTest, AnEffectWorksOnTheSound) {
  open("test.gain");
  EXPECT_EQ(plugin->shape(), (PhAudioPluginShape{2, 1, 2}));
  EXPECT_EQ(plugin->latency(), 64);
  EXPECT_FLOAT_EQ(play(), 0.25f);
  EXPECT_FLOAT_EQ(play({}, {{7, 2.0}}), 0.5f);
  EXPECT_FLOAT_EQ(play({}, {}, 0.25f, 0.1f), 0.6f);
  EXPECT_FLOAT_EQ(output[1].front(), 0.6f);
  EXPECT_EQ(plugin->value(7), 2.0);
  // A block that went wrong is silent.
  EXPECT_EQ(play({}, {{9, 3.0}}), 0.0f);
  // Started for another rate and played on.
  EXPECT_FLOAT_EQ(play({}, {{9, 0.0}}), 0.5f);
  EXPECT_TRUE(plugin->start({44100, kFrames}));
  EXPECT_FLOAT_EQ(play(), 0.5f);
}

TEST_F(PhantomCLAPTest, ItsKnobsAreListed) {
  open("test.gain", false);
  const auto knobs = plugin->parameters();
  ASSERT_EQ(knobs.size(), 3u) << "without the hidden one";
  EXPECT_EQ(knobs[0].id, 7u);
  EXPECT_EQ(knobs[0].group, "Main");
  EXPECT_EQ(knobs[0].most, 2.0);
  EXPECT_EQ(knobs[0].initial, 1.0);
  EXPECT_EQ(knobs[0].steps, 0);
  EXPECT_EQ(knobs[1].steps, 3);
  EXPECT_TRUE(knobs[2].readOnly);
  EXPECT_EQ(plugin->text(7, 0.5), "50 %");
  EXPECT_EQ(plugin->text(9, 1.0), "");
  // Turned while nothing plays, whether it is started or not.
  plugin->apply(std::vector<PhAudioPluginChange>{{7, 0.75}});
  EXPECT_EQ(plugin->value(7), 0.75);
  ASSERT_TRUE(plugin->start({48000, kFrames}));
  plugin->apply(std::vector<PhAudioPluginChange>{{7, 0.5}});
  EXPECT_EQ(plugin->value(7), 0.5);
}

TEST_F(PhantomCLAPTest, WhatItAsksForItGets) {
  open("test.gain", false);
  // It is called back, says that something is to be saved, and has news for
  // the next apply().
  plugin->apply(std::vector<PhAudioPluginChange>{{9, 1.0}});
  EXPECT_FALSE(plugin->wantsApply());
  plugin->idle();
  EXPECT_EQ(host.states, 1);
  EXPECT_TRUE(plugin->wantsApply());
  plugin->apply({});
  EXPECT_FALSE(plugin->wantsApply());
  EXPECT_EQ(host.moved.at(7), 0.5);
  // The same out of a block.
  ASSERT_TRUE(plugin->start({48000, kFrames}));
  play({}, {{9, 0.0}});
  play({}, {{9, 1.0}});
  plugin->idle();
  EXPECT_FLOAT_EQ(play(), 0.125f);
  EXPECT_EQ(reports.moved_.at(7), 0.5);
  EXPECT_FALSE(plugin->wantsApply());
  play({}, {{9, 2.0}});
  EXPECT_EQ(host.restarts, 0) << "the audio thread tells nobody";
  plugin->idle();
  EXPECT_EQ(host.restarts, 1);
}

TEST_F(PhantomCLAPTest, NotesReachItAtTheirSample) {
  open("test.synth");
  EXPECT_EQ(plugin->shape(), (PhAudioPluginShape{0, 0, 2}));
  using enum PhAudioEventType;
  EXPECT_EQ(play(one(NoteOn, 10, 60, 1.0f, 5)), 1.0f);
  EXPECT_EQ(output[0][9], 0.0f);
  EXPECT_EQ(output[0][10], 1.0f);
  ASSERT_EQ(played.size(), 1u) << "what it plays itself";
  EXPECT_EQ(played[0].offset, 10);
  EXPECT_EQ(played[0].number, 60);
  EXPECT_EQ(played[0].channel, 1);
  const uint32_t first = played[0].note;
  EXPECT_NE(first, 0u);
  // The same key again is another note.
  EXPECT_EQ(play(one(NoteOn, 0, 60, 1.0f, 6)), 2.0f);
  EXPECT_EQ(play(one(NoteOff, 0, 60, 0.0f, 5)), 1.0f);
  ASSERT_EQ(played.size(), 1u);
  EXPECT_EQ(played[0].type, NoteOff);
  EXPECT_NE(played[0].note, first) << "that ended when the key came again";
  EXPECT_FLOAT_EQ(play(one(Pressure, 0, 60, 0.25f, 6)), 1.25f);
  EXPECT_NEAR(play(one(PitchBend, 0, 0, 0.5f, 0)), 1.75f, 1e-3f);
  play(one(PitchBend, 0, 0, 0.0f, 0));
  EXPECT_FLOAT_EQ(play(one(Silence, 0, 0, 0.0f, 0)), 0.25f);
  play(one(NoteOn, 0, 60, 1.0f, 7));
  plugin->silence();
  EXPECT_FLOAT_EQ(play(), 0.25f);
}

TEST_F(PhantomCLAPTest, OneThatHearsMidiOnlyIsGivenMidi) {
  open("test.midi");
  using enum PhAudioEventType;
  EXPECT_EQ(play(one(NoteOn, 10, 60, 0.001f, 5)), 1.0f);
  ASSERT_EQ(played.size(), 1u);
  EXPECT_EQ(played[0].number, 60);
  EXPECT_EQ(play(one(NoteOn, 0, 64, 1.0f, 6, 16)), 2.0f);
  EXPECT_EQ(played[0].channel, 16);
  EXPECT_EQ(play(one(NoteOff, 0, 60, 0.0f, 5)), 1.0f);
  EXPECT_EQ(played[0].type, NoteOff);
  EXPECT_FLOAT_EQ(play(one(PitchBend, 0, 0, -1.0f, 0)), 0.0f);
  play(one(PitchBend, 0, 0, 0.0f, 0));
  EXPECT_EQ(play(one(Silence, 0, 0, 0.0f, 0)), 0.0f);
}

TEST_F(PhantomCLAPTest, WhatItSavesItReads) {
  open("test.gain");
  play({}, {{7, 1.75}});
  const auto saved = plugin->state();
  EXPECT_EQ(saved.size(), sizeof(double));
  open("test.gain");
  EXPECT_TRUE(plugin->setState(saved));
  EXPECT_EQ(plugin->value(7), 1.75);
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(3)));
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(100)));
}

TEST_F(PhantomCLAPTest, ItsWindowIsAsLargeAsItLikes) {
  open("test.gain");
  ASSERT_TRUE(plugin->hasEditor());
  EXPECT_FALSE(plugin->openEditor(nullptr));
  int parent = 0;
  ASSERT_TRUE(plugin->openEditor(&parent));
  EXPECT_EQ(plugin->editorSize().width, 300);
  EXPECT_TRUE(plugin->isEditorResizable());
  plugin->idle();
  EXPECT_EQ(host.size.width, 400);
  EXPECT_EQ(host.size.height, 300);
  EXPECT_EQ(plugin->resizeEditor({100, 500}).height, 200);
  EXPECT_EQ(plugin->editorSize().height, 200);
  plugin->closeEditor();
  open("test.synth");
  EXPECT_FALSE(plugin->hasEditor());
}

// Run as a project runs it, with its knobs turned from outside.
TEST_F(PhantomCLAPTest, ItRunsInTheEngine) {
  PhAudioPluginInfo info = format.look(path).at(0);
  info.path = path; // the library's to fill in
  PhAudioPluginInstance instance(info);
  std::string why;
  ASSERT_TRUE(instance.open(format, why)) << why;
  instance.setValue(*instance.find("Mode"), 1.0, true);
  for (int i = 0; i < 4; ++i)
    instance.update();
  EXPECT_EQ(instance.value(*instance.find("Gain")), 0.5)
      << "it moved that itself, with nothing playing";
  instance.close();
}

} // namespace
