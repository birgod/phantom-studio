// SoundFonts, made here: what is read of one, that a damaged one does no harm,
// and what its notes sound like.

#include <PhEngine.hpp>
#include <audio/dsp/PhAudioMath.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include "PhSoundFont.hpp"
#include "PhSoundFontPlayerNode.hpp"
#include "PhSoundFontResource.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
constexpr int kBlock = 128;
constexpr int kPeriod = 100; // frames of the recorded tone: 480 Hz

using Bytes = std::vector<uint8_t>;

void half(Bytes &to, int value) {
  to.push_back(static_cast<uint8_t>(value));
  to.push_back(static_cast<uint8_t>(value >> 8));
}
void word(Bytes &to, uint32_t value) {
  half(to, static_cast<int>(value & 0xffff));
  half(to, static_cast<int>(value >> 16));
}
void name(Bytes &to, const std::string &text) {
  for (size_t i = 0; i < 20; ++i)
    to.push_back(i < text.size() ? static_cast<uint8_t>(text[i]) : 0);
}
Bytes chunk(const std::string &id, const Bytes &inside,
            const std::string &list = "") {
  Bytes bytes(id.begin(), id.end());
  word(bytes, static_cast<uint32_t>(inside.size() + list.size()));
  bytes.insert(bytes.end(), list.begin(), list.end());
  bytes.insert(bytes.end(), inside.begin(), inside.end());
  return bytes;
}
Bytes together(std::initializer_list<Bytes> parts) {
  Bytes bytes;
  for (const Bytes &part : parts)
    bytes.insert(bytes.end(), part.begin(), part.end());
  return bytes;
}

// Three sounds of one looped tone, recorded at key 69: "Tone" as it is, "Low"
// an octave down, and "Kit" of the drum bank, two octaves up.
Bytes soundFont(int sampleType = 1) {
  constexpr int kFrames = 1000;
  Bytes samples;
  for (int f = 0; f < kFrames + 46; ++f)
    half(samples,
         f < kFrames ? static_cast<int>(
                           16000 * std::sin(2 * std::numbers::pi * f / kPeriod))
                     : 0);

  Bytes phdr, pbag, pgen, inst, ibag, igen, shdr;
  const auto preset = [&](const std::string &called, int program, int bank,
                          int zone) {
    name(phdr, called);
    half(phdr, program);
    half(phdr, bank);
    half(phdr, zone);
    word(phdr, 0);
    word(phdr, 0);
    word(phdr, 0);
  };
  preset("Tone", 0, 0, 0);
  preset("Low", 5, 0, 1);
  preset("Kit", 0, 128, 2);
  preset("EOP", 0, 0, 3);
  const auto says = [](Bytes &to, int what, int amount) {
    half(to, what);
    half(to, amount);
  };
  for (int i = 0; i < 4; ++i) {
    half(pbag, i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 3 : 5);
    half(pbag, 0);
  }
  says(pgen, 41, 0);
  says(pgen, 51, -12); // semitones
  says(pgen, 41, 0);
  says(pgen, 51, 24);
  says(pgen, 41, 0);
  says(pgen, 0, 0);
  name(inst, "Tone");
  half(inst, 0);
  name(inst, "EOI");
  half(inst, 1);
  half(ibag, 0);
  half(ibag, 0);
  half(ibag, 3);
  half(ibag, 0);
  says(igen, 38, -12000); // released at once
  says(igen, 54, 1);      // looped
  says(igen, 53, 0);
  says(igen, 0, 0);
  const auto sample = [&](const std::string &called, uint32_t frames) {
    name(shdr, called);
    word(shdr, 0);
    word(shdr, frames);
    word(shdr, frames ? 100 : 0);
    word(shdr, frames ? 900 : 0);
    word(shdr, frames ? kRate : 0);
    shdr.push_back(69);
    shdr.push_back(0);
    half(shdr, 0);
    half(shdr, frames ? sampleType : 0);
  };
  sample("Tone", kFrames);
  sample("EOS", 0);

  const Bytes nothing(10);
  const Bytes tables = together(
      {chunk("phdr", phdr), chunk("pbag", pbag), chunk("pmod", nothing),
       chunk("pgen", pgen), chunk("inst", inst), chunk("ibag", ibag),
       chunk("imod", nothing), chunk("igen", igen), chunk("shdr", shdr)});
  return chunk("RIFF",
               together({chunk("LIST", chunk("smpl", samples), "sdta"),
                         chunk("LIST", tables, "pdta")}),
               "sfbk");
}

float toneIn(const std::vector<float> &sound, double hz) {
  double re = 0.0, im = 0.0;
  for (size_t f = 0; f < sound.size(); ++f) {
    const double w = 1.0 - std::cos(2.0 * std::numbers::pi * f / sound.size());
    re += sound[f] * w * std::cos(2.0 * std::numbers::pi * hz * f / kRate);
    im += sound[f] * w * std::sin(2.0 * std::numbers::pi * hz * f / kRate);
  }
  return static_cast<float>(2.0 * std::hypot(re, im) / sound.size());
}

class PhantomSoundFontTest : public ::testing::Test {
protected:
  std::filesystem::path folder;
  std::shared_ptr<PhSoundFontResource> resource =
      std::make_shared<PhSoundFontResource>();
  PhSoundFontPlayerNode node;
  std::unique_ptr<PhAudioProcessor> processor;
  PhAudioEventList events;

  void SetUp() override {
    folder = std::filesystem::temp_directory_path() / "PhantomSoundFontTest";
    std::filesystem::create_directories(folder);
    load(soundFont());
    node.setSoundFont(resource);
  }
  void TearDown() override { std::filesystem::remove_all(folder); }

  void load(const Bytes &bytes) {
    const auto path = folder / "font.sf2";
    {
      std::ofstream file(path, std::ios::binary);
      file.write(reinterpret_cast<const char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    }
    resource->setSourcePath(path.string());
    resource->load();
  }

  void make() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    setup.blockSize = kBlock;
    setup.outputChannels = 2;
    auto next = node.createProcessor(setup);
    ASSERT_NE(next, nullptr);
    next->prepare(setup);
    if (processor)
      next->takeOver(*processor);
    processor = std::move(next);
  }

  void say(PhAudioEventType type, int number, float value, int offset = 0,
           int channel = 1) {
    PhAudioEvent event;
    event.type = type;
    event.number = static_cast<int16_t>(number);
    event.value = value;
    event.offset = offset;
    event.channel = static_cast<int16_t>(channel);
    event.note = static_cast<uint32_t>(number + channel * 128);
    events.add(event);
  }
  void on(int key, int offset = 0, int channel = 1) {
    say(PhAudioEventType::NoteOn, key, 1.0f, offset, channel);
  }
  void off(int key, int channel = 1) {
    say(PhAudioEventType::NoteOff, key, 0.0f, 0, channel);
  }

  // The left channel.
  std::vector<float> play(int blocks) {
    if (!processor)
      make();
    std::vector<float> heard, l(kBlock), r(kBlock);
    for (int b = 0; b < blocks; ++b) {
      float *out[2] = {l.data(), r.data()};
      const PhAudioEventList *in[1] = {&events};
      float params[PhAudioParameters::kMaxCount];
      const auto numbers = node.parameters();
      numbers->read(params, numbers->count());
      PhAudioProcessBlock block;
      block.output = out;
      block.outputChannels = 2;
      block.frames = kBlock;
      block.params = params;
      block.paramCount = static_cast<int>(numbers->count());
      block.eventInputs = in;
      block.eventInputCount = 1;
      processor->process(block);
      heard.insert(heard.end(), l.begin(), l.end());
      events.clear();
    }
    return heard;
  }
};

float loudest(const std::vector<float> &sound) {
  float most = 0.0f;
  for (const float x : sound)
    most = std::max(most, std::abs(x));
  return most;
}

TEST_F(PhantomSoundFontTest, SaysWhatIsInAFile) {
  EXPECT_EQ(resource->soundCount(), 3);
  EXPECT_EQ(resource->sounds(), "0:0 Tone\n0:5 Low\n128:0 Kit");
  EXPECT_EQ(resource->status().severity, PhSeverity::Ok);
  EXPECT_EQ(node.soundOptions(),
            "0:0\tTone (0:0)\n0:5\tLow (0:5)\n128:0\tKit (128:0)");
}

TEST_F(PhantomSoundFontTest, ANoteIsHeardAtItsPitchFromItsSample) {
  on(69, 40);
  const auto begins = play(1);
  EXPECT_FLOAT_EQ(begins[40], 0.0f);
  EXPECT_EQ(loudest({begins.begin(), begins.begin() + 40}), 0.0f);
  EXPECT_GT(std::abs(begins[60]), 0.05f);
  EXPECT_GT(toneIn(play(80), 480.0), 0.2f);
  off(69);
  play(20);
  on(81);
  play(4);
  const auto higher = play(80);
  EXPECT_GT(toneIn(higher, 960.0), 0.2f);
  EXPECT_LT(toneIn(higher, 480.0), 0.01f);
  off(81);
  play(20);
  EXPECT_EQ(loudest(play(4)), 0.0f);
}

TEST_F(PhantomSoundFontTest, ASoundIsChosen) {
  node.setSound("0:5");
  EXPECT_EQ(node.program(), 5);
  on(69);
  play(4);
  EXPECT_GT(toneIn(play(80), 240.0), 0.2f);
  EXPECT_EQ(node.status().severity, PhSeverity::Ok);
  node.setSound("nothing");
  EXPECT_EQ(node.sound(), "0:5");
  node.setBank(3);
  EXPECT_EQ(node.status().severity, PhSeverity::Warning);
  EXPECT_NE(node.status().message.find("Low"), std::string::npos);
}

TEST_F(PhantomSoundFontTest, EachChannelOfAFileHasItsSound) {
  node.setByChannel(true);
  say(PhAudioEventType::Program, 5, 0.0f, 0, 2);
  on(69, 0, 2);
  play(4);
  EXPECT_GT(toneIn(play(80), 240.0), 0.2f);
  off(69, 2);
  play(20);
  on(69, 0, 10);
  play(4);
  EXPECT_GT(toneIn(play(80), 1920.0), 0.15f) << "drums, on channel 10";
  off(69, 10);
  play(20);

  node.setByChannel(false);
  say(PhAudioEventType::Program, 5, 0.0f, 0, 2);
  on(69, 0, 2);
  play(4);
  EXPECT_GT(toneIn(play(80), 480.0), 0.2f) << "the one that was chosen";
}

TEST_F(PhantomSoundFontTest, ThePedalHoldsAndTheWheelBends) {
  say(PhAudioEventType::Control, 64, 1.0f);
  on(69);
  play(4);
  off(69);
  EXPECT_GT(loudest(play(40)), 0.2f);
  node.setBendRange(12.0f);
  say(PhAudioEventType::PitchBend, 0, 1.0f);
  play(4);
  EXPECT_GT(toneIn(play(80), 960.0), 0.15f);
  say(PhAudioEventType::PitchBend, 0, 0.0f);
  play(4);
  EXPECT_GT(toneIn(play(80), 480.0), 0.2f);
  say(PhAudioEventType::Control, 64, 0.0f);
  play(20);
  EXPECT_EQ(loudest(play(4)), 0.0f);
}

TEST_F(PhantomSoundFontTest, AnEditLeavesTheNotesOn) {
  on(69);
  const auto before = play(10);
  make();
  const auto after = play(80);
  EXPECT_GT(toneIn(after, 480.0), 0.2f);
  EXPECT_LT(std::abs(after.front() - before.back()), 0.1f);
}

TEST_F(PhantomSoundFontTest, WithNoFontItIsSilentAndSaysSo) {
  node.setSoundFont({});
  on(69);
  EXPECT_EQ(loudest(play(4)), 0.0f);
  EXPECT_EQ(node.status().severity, PhSeverity::Info);
}

TEST_F(PhantomSoundFontTest, WhatCannotBeReadIsSaid) {
  std::string why;
  EXPECT_EQ(PhSoundFont::read(Bytes(100), &why), nullptr);
  EXPECT_EQ(why, "it is no SoundFont");
  EXPECT_EQ(PhSoundFont::read(soundFont(0x11), &why), nullptr);
  EXPECT_NE(why.find("SF3"), std::string::npos);
  Bytes half = soundFont();
  half.resize(half.size() / 2);
  EXPECT_EQ(PhSoundFont::read(half, &why), nullptr);
  EXPECT_EQ(why, "it is cut short");
  load(Bytes(100));
  resource->reload();
  EXPECT_EQ(resource->status().severity, PhSeverity::Error);
}

// Whatever a file says, it is either refused or played within its bounds.
TEST_F(PhantomSoundFontTest, ADamagedFileDoesNoHarm) {
  const Bytes whole = soundFont();
  std::mt19937 random(7);
  int played = 0;
  for (int i = 0; i < 6000; ++i) {
    Bytes bytes = whole;
    // Mostly in the tables, which are what leads astray.
    const size_t from = i % 4 == 0 ? 0 : 2120;
    for (int n = 1 + static_cast<int>(random() % 4); n > 0; --n)
      bytes[from + random() % (bytes.size() - from)] =
          static_cast<uint8_t>(random() % 3 == 0 ? 255 : random());
    const auto font = PhSoundFont::read(bytes);
    if (!font)
      continue;
    ++played;
    PhSoundFontVoices voices(font, kRate);
    std::vector<float> stereo(1024);
    for (int preset = 0; preset < 3; ++preset) {
      voices.setPreset(preset, preset);
      voices.noteOn(preset, 40 + 30 * preset, 0.7f);
      voices.render(stereo.data(), 512);
    }
    voices.allOff();
    voices.render(stereo.data(), 512);
  }
  EXPECT_GT(played, 1000);
}

} // namespace
