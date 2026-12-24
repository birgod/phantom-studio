// Recordings played by notes: which one a note is for, how it sounds and ends,
// what an .sfz file says, and the node that has them all.

#include <PhEngine.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/PhSfz.hpp>
#include <audio/dsp/PhAudioSampler.hpp>
#include <codec/PhCodecs.hpp>
#include <codec/audio/PhWavFile.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalSamplerNode.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/audio/PhSampleZoneResource.hpp>
#include <resource/audio/PhSampledInstrumentResource.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
using Sound = std::vector<float>;
using Type = PhAudioEventType;

std::shared_ptr<const PhAudioClip> flat(float level, int frames = kRate,
                                        int rate = kRate) {
  return std::make_shared<PhAudioClip>(
      std::make_shared<Sound>(static_cast<size_t>(frames), level), 1, rate);
}
std::shared_ptr<const PhAudioClip> tone(double hertz, int frames = kRate,
                                        int rate = kRate) {
  auto samples = std::make_shared<Sound>(static_cast<size_t>(frames));
  for (int i = 0; i < frames; ++i)
    (*samples)[static_cast<size_t>(i)] = static_cast<float>(
        0.5 * std::sin(2.0 * std::numbers::pi * hertz * i / rate));
  return std::make_shared<PhAudioClip>(samples, 1, rate);
}

PhSampleZone zoneOf(std::shared_ptr<const PhAudioClip> clip, int key) {
  PhSampleZone zone;
  zone.clip = std::move(clip);
  zone.lowKey = zone.highKey = zone.rootKey = key;
  return zone;
}

double pitchOf(const Sound &sound, size_t from = 0) {
  int crossings = 0;
  size_t first = 0;
  size_t last = 0;
  for (size_t i = from + 1; i < sound.size(); ++i)
    if (sound[i - 1] < 0.0f && sound[i] >= 0.0f) {
      if (crossings++ == 0)
        first = i;
      last = i;
    }
  return crossings > 1 ? static_cast<double>(crossings - 1) * kRate /
                             static_cast<double>(last - first)
                       : 0.0;
}
float loudest(const Sound &sound, size_t from = 0) {
  float most = 0.0f;
  for (size_t i = from; i < sound.size(); ++i)
    most = std::max(most, std::abs(sound[i]));
  return most;
}
// The most it goes in one frame.
float steepest(const Sound &sound) {
  float most = 0.0f;
  for (size_t i = 1; i < sound.size(); ++i)
    most = std::max(most, std::abs(sound[i] - sound[i - 1]));
  return most;
}

struct Rig {
  std::shared_ptr<PhSampleMap> map = std::make_shared<PhSampleMap>();
  PhAudioSampler sampler;
  PhAudioSampler::Settings settings;
  Sound right;

  void prepare() { sampler.prepare(map, kRate); }
  void send(Type type, int number, float value, uint32_t note = 0,
            int channel = 1) {
    PhAudioEvent event;
    event.type = type;
    event.number = static_cast<int16_t>(number);
    event.value = value;
    event.note = note ? note : static_cast<uint32_t>(number);
    event.channel = static_cast<int16_t>(channel);
    sampler.play(event, settings);
  }
  void on(int key, float velocity = 1.0f) { send(Type::NoteOn, key, velocity); }
  void off(int key) { send(Type::NoteOff, key, 0.0f); }
  Sound render(int frames) {
    Sound left(static_cast<size_t>(frames));
    right.assign(static_cast<size_t>(frames), 0.0f);
    for (int at = 0; at < frames; at += 256)
      sampler.render(left.data() + at, right.data() + at,
                     std::min(256, frames - at), settings);
    return left;
  }
};

} // namespace

TEST(PhAudioSamplerTest, EachKeyHasItsOwnRecording) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.25f), 36), zoneOf(flat(0.5f), 37)};
  rig.prepare();
  rig.on(35);
  EXPECT_EQ(loudest(rig.render(64)), 0.0f);
  rig.on(36);
  EXPECT_FLOAT_EQ(rig.render(64)[0], 0.25f); // at once, and as it was recorded
  rig.on(37);
  EXPECT_FLOAT_EQ(rig.render(64)[10], 0.75f);
  EXPECT_FLOAT_EQ(rig.right[10], 0.75f);
}

TEST(PhAudioSamplerTest, AKeyFartherUpIsHigher) {
  Rig rig;
  PhSampleZone zone = zoneOf(tone(440.0, kRate * 2), 69);
  zone.lowKey = 0;
  zone.highKey = 127;
  rig.map->zones = {zone};
  for (const auto &[key, hertz] :
       {std::pair{69, 440.0}, {81, 880.0}, {57, 220.0}, {70, 466.16}}) {
    rig.prepare();
    rig.on(key);
    EXPECT_NEAR(pitchOf(rig.render(kRate / 2)), hertz, 1.0) << key;
  }
  rig.prepare();
  rig.on(69);
  rig.send(Type::PitchBend, 0, 1.0f);
  EXPECT_NEAR(pitchOf(rig.render(kRate / 2)), 493.88, 1.0); // two semitones
  rig.map->zones[0].keyTrack = 0.0f;
  rig.prepare();
  rig.on(81);
  EXPECT_NEAR(pitchOf(rig.render(kRate / 2)), 440.0, 1.0);
}

TEST(PhAudioSamplerTest, OneRecordedAtAnotherRateIsAsHighAsItWas) {
  Rig rig;
  rig.map->zones = {zoneOf(tone(440.0, 44100, 44100), 60)};
  rig.prepare();
  rig.on(60);
  const Sound heard = rig.render(kRate + 4800);
  EXPECT_NEAR(pitchOf(heard), 440.0, 1.0);
  EXPECT_GT(loudest(heard, kRate - 480), 0.3f); // for a second
  EXPECT_EQ(loudest(heard, kRate + 480), 0.0f);
  EXPECT_EQ(rig.sampler.playing(), 0);
}

TEST(PhAudioSamplerTest, ADrumGoesOnAndAHeldNoteDiesAway) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f), 36), zoneOf(flat(0.5f), 60)};
  rig.map->zones[1].play = PhSamplePlay::WhileHeld;
  rig.settings.release = 0.1f;
  rig.prepare();
  rig.on(36);
  rig.off(36);
  EXPECT_FLOAT_EQ(rig.render(9600)[9599], 0.5f);

  rig.prepare();
  rig.on(60);
  rig.render(100);
  rig.off(60);
  const Sound dying = rig.render(9600);
  EXPECT_LT(dying[0], 0.5f);
  EXPECT_GT(dying[0], 0.49f);
  EXPECT_LT(dying[4700], 1e-3f); // within its release
  EXPECT_EQ(dying[9599], 0.0f);
  EXPECT_EQ(rig.sampler.playing(), 0);
}

TEST(PhAudioSamplerTest, ThePedalHoldsWhatIsLetGoOf) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f, kRate * 4), 60)};
  rig.map->zones[0].play = PhSamplePlay::WhileHeld;
  rig.prepare();
  rig.on(60);
  rig.send(Type::Control, 64, 1.0f);
  rig.off(60);
  EXPECT_FLOAT_EQ(rig.render(kRate)[kRate - 1], 0.5f);
  rig.send(Type::Control, 64, 0.0f);
  EXPECT_LT(rig.render(kRate)[kRate - 1], 1e-3f);
}

TEST(PhAudioSamplerTest, ALoopGoesRoundUntilItIsLetGoOf) {
  // A second up to where it loops, then a part of it that has another level.
  auto samples = std::make_shared<Sound>(3000, 0.1f);
  std::fill(samples->begin() + 1000, samples->begin() + 2000, 0.4f);
  Rig rig;
  PhSampleZone zone =
      zoneOf(std::make_shared<PhAudioClip>(std::move(samples), 1, kRate), 60);
  zone.loopStart = 1000;
  zone.loopEnd = 2000;
  zone.play = PhSamplePlay::Loop;
  rig.map->zones = {zone};
  rig.prepare();
  rig.on(60);
  const Sound held = rig.render(20000);
  EXPECT_FLOAT_EQ(held[500], 0.1f);
  EXPECT_FLOAT_EQ(held[10500], 0.4f);
  EXPECT_FLOAT_EQ(held[19999], 0.4f);

  // And one that goes on to its end.
  rig.map->zones[0].play = PhSamplePlay::LoopWhileHeld;
  rig.settings.release = 10.0f;
  rig.prepare();
  rig.on(60);
  rig.render(20500); // in the middle of the loop
  rig.off(60);
  const Sound after = rig.render(2000);
  EXPECT_GT(after[400], 0.35f);
  EXPECT_NEAR(after[1000], 0.1f, 0.01f);
  EXPECT_NEAR(after[1999], 0.0f, 1e-6f);
}

TEST(PhAudioSamplerTest, HowHardItIsPlayedChoosesAndMakesLoud) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.1f), 60), zoneOf(flat(0.8f), 60)};
  rig.map->zones[0].highVelocity = 63;
  rig.map->zones[1].lowVelocity = 64;
  rig.settings.velocity = 0.0f;
  rig.prepare();
  rig.on(60, 0.3f);
  EXPECT_FLOAT_EQ(rig.render(1)[0], 0.1f);
  rig.prepare();
  rig.on(60, 0.9f);
  EXPECT_FLOAT_EQ(rig.render(1)[0], 0.8f);
  rig.settings.velocity = 1.0f;
  rig.prepare();
  rig.on(60, 0.9f);
  EXPECT_NEAR(rig.render(1)[0], 0.8f * 0.81f, 1e-5f);
}

TEST(PhAudioSamplerTest, OneGoesOverIntoAnotherAsItIsPlayedHarder) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f), 60), zoneOf(flat(0.5f), 60)};
  rig.map->zones[0].fadeOutFrom = rig.map->zones[1].fadeInFrom = 40;
  rig.map->zones[0].fadeOutTo = rig.map->zones[1].fadeInTo = 80;
  rig.settings.velocity = 0.0f;
  for (const auto &[velocity, level, voices] :
       {std::tuple{20, 0.5f, 1}, {60, 0.7071f, 2}, {100, 0.5f, 1}}) {
    rig.prepare();
    rig.on(60, static_cast<float>(velocity) / 127.0f);
    EXPECT_NEAR(rig.render(1)[0], level, 1e-3f) << velocity;
    EXPECT_EQ(rig.sampler.playing(), voices);
  }
}

TEST(PhAudioSamplerTest, AKnobMixesWhatSounds) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f), 60)};
  rig.map->zones[0].levels = {{70, 1.0f}};
  rig.map->controls[70] = 127;
  rig.prepare();
  rig.on(60);
  EXPECT_FLOAT_EQ(rig.render(100)[99], 0.5f);
  rig.send(Type::Control, 70, 0.0f);
  const Sound down = rig.render(4800);
  EXPECT_NEAR(down[4799], 0.0f, 1e-4f);
  EXPECT_LT(steepest(down), 0.01f);
}

TEST(PhAudioSamplerTest, ANoteHoldsAndThenDecays) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f), 60)};
  rig.map->zones[0].hold = 0.1f;
  rig.settings.decay = 0.1f;
  rig.settings.sustain = 0.5f;
  rig.prepare();
  rig.on(60);
  const Sound heard = rig.render(14400);
  EXPECT_FLOAT_EQ(heard[4700], 0.5f);
  EXPECT_NEAR(heard[14399], 0.25f, 1e-3f);
}

TEST(PhAudioSamplerTest, AClosedHiHatEndsAnOpenOne) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f), 46), zoneOf(flat(0.25f), 42)};
  rig.map->zones[0].group = rig.map->zones[1].group = 1;
  rig.map->zones[0].offBy = 1;
  rig.prepare();
  rig.on(46);
  rig.render(1000);
  rig.on(42);
  const Sound both = rig.render(1000);
  EXPECT_FLOAT_EQ(both[999], 0.25f);
  EXPECT_LT(steepest(both), 0.05f); // cut short, and not with a click
  EXPECT_EQ(rig.sampler.playing(), 1);
}

TEST(PhAudioSamplerTest, SeveralTakeTurns) {
  Rig rig;
  for (int i = 0; i < 3; ++i) {
    PhSampleZone zone = zoneOf(flat(0.1f * static_cast<float>(i + 1), 10), 60);
    zone.turns = 3;
    zone.turn = i + 1;
    rig.map->zones.push_back(zone);
  }
  rig.prepare();
  for (const float level : {0.1f, 0.2f, 0.3f, 0.1f}) {
    rig.on(60);
    EXPECT_FLOAT_EQ(rig.render(5)[0], level);
    rig.render(2000);
  }
}

TEST(PhAudioSamplerTest, AKeyChoosesTheKindAndAThrowOneOfTwo) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.1f, 10), 60), zoneOf(flat(0.2f, 10), 60)};
  rig.map->zones[0].switchKey = 24;
  rig.map->zones[1].switchKey = 25;
  rig.prepare();
  rig.on(60);
  EXPECT_FLOAT_EQ(rig.render(1)[0], 0.1f);
  rig.render(1000);
  rig.on(25);
  rig.on(60);
  EXPECT_FLOAT_EQ(rig.render(1)[0], 0.2f);

  rig.map->zones[0].switchKey = rig.map->zones[1].switchKey = -1;
  rig.map->zones[0].highChance = rig.map->zones[1].lowChance = 0.25f;
  rig.prepare();
  int first = 0;
  for (int i = 0; i < 1000; ++i) {
    rig.on(60);
    const float level = rig.render(1000)[0];
    ASSERT_TRUE(level == 0.1f || level == 0.2f) << level; // one, never both
    first += level == 0.1f;
  }
  EXPECT_NEAR(first, 250, 60);
}

TEST(PhAudioSamplerTest, TheOldestGivesWayWithoutAClick) {
  Rig rig;
  for (int key = 0; key < 8; ++key)
    rig.map->zones.push_back(zoneOf(flat(0.1f), key));
  rig.settings.voices = 3;
  rig.settings.attack = 0.01f;
  rig.prepare();
  Sound heard;
  for (int key = 0; key < 8; ++key) {
    rig.on(key);
    const Sound part = rig.render(1000);
    heard.insert(heard.end(), part.begin(), part.end());
    EXPECT_LE(rig.sampler.playing(), 3);
  }
  EXPECT_NEAR(heard.back(), 0.3f, 1e-4f);
  EXPECT_LT(steepest(heard), 0.01f);
}

TEST(PhAudioSamplerTest, WhatSoundsGoesOnThroughAnEdit) {
  Rig rig;
  rig.map->zones = {zoneOf(flat(0.5f, kRate * 10), 60)};
  rig.prepare();
  rig.on(60);
  rig.render(100);
  // One edit after another, as somebody drags a knob, each another map.
  std::vector<std::unique_ptr<PhAudioSampler>> all;
  PhAudioSampler *now = &rig.sampler;
  Sound heard(64 * 10);
  Sound right(64);
  std::vector<std::weak_ptr<PhSampleMap>> maps;
  for (int i = 0; i < 10; ++i) {
    auto map = std::make_shared<PhSampleMap>();
    map->zones = {zoneOf(flat(0.25f), 60)};
    maps.push_back(map);
    auto next = std::make_unique<PhAudioSampler>();
    next->prepare(map, kRate);
    next->takeOver(*now);
    next->render(heard.data() + i * 64, right.data(), 64, rig.settings);
    now = next.get();
    all.push_back(std::move(next));
    if (i == 3) {
      EXPECT_EQ(now->playing(), 1); // as it was begun
      EXPECT_FLOAT_EQ(heard[static_cast<size_t>(i) * 64 + 63], 0.5f);
    }
  }
  // It is not kept without end, and does not break off either.
  EXPECT_EQ(now->playing(), 0);
  EXPECT_LT(steepest(heard), 0.05f);
  // Nor are the maps that nothing of sounds any more.
  std::unique_ptr<PhAudioSampler> last = std::move(all.back());
  all.clear();
  rig.sampler = {};
  EXPECT_TRUE(maps[5].expired());
  EXPECT_FALSE(maps[9].expired());
}

TEST(PhAudioSamplerTest, NothingOutOfPlaceIsReadWhateverItIsTold) {
  Rig rig;
  uint32_t dice = 1;
  const auto roll = [&](int most) {
    dice = dice * 1664525u + 1013904223u;
    return static_cast<int>((dice >> 8) % static_cast<uint32_t>(most));
  };
  for (int i = 0; i < 40; ++i) {
    PhSampleZone zone = zoneOf(
        i % 7 == 0 ? nullptr : flat(0.1f, 1 + roll(500), 8000 + roll(90000)),
        roll(128));
    zone.lowKey = roll(64);
    zone.highKey = 64 + roll(64);
    zone.play = static_cast<PhSamplePlay>(roll(4));
    zone.start = roll(1000) - 200;
    zone.end = roll(1000) - 200;
    zone.loopStart = roll(1000) - 200;
    zone.loopEnd = roll(1000) - 200;
    zone.group = roll(3);
    zone.offBy = roll(3);
    zone.turns = 1 + roll(3);
    zone.turn = 1 + roll(3);
    rig.map->zones.push_back(zone);
  }
  rig.prepare();
  for (int i = 0; i < 4000; ++i) {
    rig.settings.voices = roll(300) - 20;
    rig.settings.pitch = static_cast<float>(roll(200) - 100);
    rig.send(static_cast<Type>(roll(7)), roll(140) - 6,
             static_cast<float>(roll(100)) / 99.0f, 1 + roll(20), roll(20) - 1);
    for (const float sample : rig.render(roll(300)))
      ASSERT_TRUE(std::isfinite(sample) && std::abs(sample) < 50.0f);
  }
}

// ── .sfz ────────────────────────────────────────────────────────────────────

TEST(PhSfzTest, ReadsWhatAPartIsOfAndWhatItsGroupSays) {
  const PhSfz sfz = PhSfz::read(R"(
// A kit
<control> default_path=drums\ note_offset=0
<global> ampeg_release=0.5 volume=-3
<group> group=1 off_by=1 loop_mode=one_shot
<region> sample=open hat 1.wav key=46 pan=-50 // the open one
<region> sample=closed.wav key=f#2 volume=2 tune=-50 transpose=1
/* <region> sample=not.wav key=1 */
<group> <region>sample=piano c4.wav lokey=c3 hikey=b4 pitch_keycenter=c4
lovel=10 hivel=90 offset=100 end=999 loop_mode=loop_sustain loop_start=200 loop_end=799
seq_length=2 seq_position=2 lorand=0.25 hirand=0.75 locc64=64 amp_veltrack=50
)");
  EXPECT_EQ(sfz.why, "");
  ASSERT_EQ(sfz.regions.size(), 3u);
  const PhSfzRegion &open = sfz.regions[0];
  EXPECT_EQ(open.sample, "drums/open hat 1.wav");
  EXPECT_EQ(open.zone.lowKey, 46);
  EXPECT_EQ(open.zone.highKey, 46);
  EXPECT_EQ(open.zone.rootKey, 46);
  EXPECT_FLOAT_EQ(open.zone.pan, -0.5f);
  EXPECT_FLOAT_EQ(open.zone.volume, -3.0f);
  EXPECT_FLOAT_EQ(open.zone.release, 0.5f);
  EXPECT_LT(open.zone.attack, 0.0f);
  EXPECT_LT(open.zone.sustain, 0.0f);
  EXPECT_EQ(open.zone.play, PhSamplePlay::ToTheEnd);
  EXPECT_EQ(open.zone.group, 1);
  EXPECT_EQ(open.zone.offBy, 1);
  const PhSfzRegion &closed = sfz.regions[1];
  EXPECT_EQ(closed.zone.lowKey, 42);
  EXPECT_FLOAT_EQ(closed.zone.volume, 2.0f);
  EXPECT_FLOAT_EQ(closed.zone.tune, 0.5f);
  const PhSampleZone &piano = sfz.regions[2].zone;
  EXPECT_EQ(sfz.regions[2].sample, "drums/piano c4.wav");
  EXPECT_EQ(piano.group, 0);
  EXPECT_EQ(piano.lowKey, 48);
  EXPECT_EQ(piano.highKey, 71);
  EXPECT_EQ(piano.rootKey, 60);
  EXPECT_EQ(piano.lowVelocity, 10);
  EXPECT_EQ(piano.highVelocity, 90);
  EXPECT_EQ(piano.start, 100);
  EXPECT_EQ(piano.end, 1000); // the file names the last one
  EXPECT_EQ(piano.loopStart, 200);
  EXPECT_EQ(piano.loopEnd, 800);
  EXPECT_EQ(piano.play, PhSamplePlay::LoopWhileHeld);
  EXPECT_EQ(piano.turns, 2);
  EXPECT_EQ(piano.turn, 2);
  EXPECT_FLOAT_EQ(piano.lowChance, 0.25f);
  EXPECT_FLOAT_EQ(piano.velocityTrack, 0.5f);
  ASSERT_EQ(piano.conditions.size(), 1u);
  EXPECT_EQ(piano.conditions[0].control, 64);
  EXPECT_EQ(piano.conditions[0].low, 64);
}

TEST(PhSfzTest, NamesOtherFilesAndWords) {
  std::vector<std::string> asked;
  const PhSfz sfz =
      PhSfz::read("#define $KEY 40\n"
                  "#define $KEYS 50\n"
                  "#include \"parts\\one.sfz\"\n"
                  "<region> sample=b.wav key=$KEYS\n",
                  [&](const std::string &path) -> std::optional<std::string> {
                    asked.push_back(path);
                    return "<region> sample=a$KEY.wav key=$KEY\n";
                  });
  EXPECT_EQ(asked, std::vector<std::string>{"parts/one.sfz"});
  ASSERT_EQ(sfz.regions.size(), 2u);
  EXPECT_EQ(sfz.regions[0].sample, "a40.wav");
  EXPECT_EQ(sfz.regions[0].zone.lowKey, 40);
  EXPECT_EQ(sfz.regions[1].zone.lowKey, 50);

  // One that names itself twice ends all the same.
  const std::string self = "#include \"x\"\n#include \"x\"\n";
  EXPECT_NE(PhSfz::read(self, [&](const std::string &) { return self; }).why,
            "");
  EXPECT_NE(PhSfz::read("#include \"gone.sfz\"").why.find("gone.sfz"),
            std::string::npos);
}

TEST(PhSfzTest, ReadsWhatIsInOneLineAndWhatKnobsMix) {
  const PhSfz sfz = PhSfz::read(
      "<control> set_hdcc20=0.5 set_cc21=100\n"
      "#define $A 1 #define $B 2\n"
      "<group> #include \"loud.txt\" lovel=5 #include \"region.txt\"\n",
      [](const std::string &path) -> std::optional<std::string> {
        return path == "loud.txt" ? "volume=$A amplitude_oncc20=200\n"
                                  : "<region> sample=027-D#$B.wav key=$B$A\n"
                                    "xfin_lovel=10 xfin_hivel=20 "
                                    "ampeg_hold=0.5";
      });
  EXPECT_EQ(sfz.why, "");
  ASSERT_EQ(sfz.regions.size(), 1u);
  const PhSampleZone &zone = sfz.regions[0].zone;
  EXPECT_EQ(sfz.regions[0].sample, "027-D#2.wav");
  EXPECT_EQ(zone.lowKey, 21);
  EXPECT_EQ(zone.lowVelocity, 5);
  EXPECT_FLOAT_EQ(zone.volume, 1.0f);
  EXPECT_EQ(zone.fadeInTo, 20);
  EXPECT_FLOAT_EQ(zone.hold, 0.5f);
  ASSERT_EQ(zone.levels.size(), 1u);
  EXPECT_FLOAT_EQ(zone.levels[0].depth, 2.0f);
  EXPECT_EQ(sfz.controls[20], 64);
  EXPECT_EQ(sfz.controls[21], 100);
}

TEST(PhSfzTest, LeavesOutWhatIsNotForAKeyAndBearsNonsense) {
  const PhSfz sfz = PhSfz::read("<region> sample=a.wav trigger=release\n"
                                "<region> sample=*sine\n"
                                "<region> sample=b.wav on_locc4=100\n"
                                "<region> sample=c.wav lokey=-1 hikey=-1\n"
                                "<region> sample=*silence key=40 group=2\n"
                                "<region> key=41\n");
  EXPECT_EQ(sfz.leftOut, 4);
  ASSERT_EQ(sfz.regions.size(), 1u);
  EXPECT_EQ(sfz.regions[0].sample, "");
  EXPECT_EQ(sfz.regions[0].zone.group, 2);

  for (const char *text :
       {"", "<", "<region", "=", "<region>=", "<region> sample=", "a=b=c<d>",
        "<region> sample=a.wav key= lokey=zzz hivel=1e999 end=-1e300", "/*",
        "#include", "#include \"", "#define", "#define $", "\xEF\xBB\xBF",
        "<region> sample=a.wav seq_length=nan offset=-5 tune=1e40 locc999=1"})
    PhSfz::read(text);
}

// ── The node ────────────────────────────────────────────────────────────────

namespace {

// Plays what it is told to, once.
class Player : public PhSignalGraphNode {
public:
  std::shared_ptr<std::vector<PhAudioEvent>> next =
      std::make_shared<std::vector<PhAudioEvent>>();

  Player() { addEventOutput("notes"); }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<std::vector<PhAudioEvent>> next;
      void process(const PhAudioProcessBlock &block) override {
        for (const PhAudioEvent &event : *next)
          block.eventsOut()->add(event);
        next->clear();
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->next = next;
    return processor;
  }
  void add(Type type, int key, int offset = 0) {
    PhAudioEvent event;
    event.type = type;
    event.offset = offset;
    event.number = static_cast<int16_t>(key);
    event.note = static_cast<uint32_t>(key + 1);
    event.value = type == Type::NoteOn ? 1.0f : 0.0f;
    next->push_back(event);
  }
};

class PhSamplerNodeTest : public ::testing::Test {
protected:
  PhGraphContainer container;
  Player *player = add<Player>();
  PhSignalSamplerNode *sampler = add<PhSignalSamplerNode>();
  PhSignalOutputNode *out = add<PhSignalOutputNode>();
  std::unique_ptr<PhAudioChain> chain;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }

  void SetUp() override {
    ASSERT_TRUE(container.connect(player->findOutput("notes"),
                                  sampler->findInput("notes")));
    ASSERT_TRUE(
        container.connect(sampler->findOutput("out"), out->findInput("in")));
  }

  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    ASSERT_EQ(build.error, "");
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // The left side.
  Sound play(int frames) {
    Sound stereo(static_cast<size_t>(frames) * 2);
    chain->processInterleaved(stereo.data(), 2, frames);
    Sound left(static_cast<size_t>(frames));
    for (size_t i = 0; i < left.size(); ++i)
      left[i] = stereo[i * 2];
    return left;
  }

  static std::shared_ptr<PhAudioClipResource>
  clip(std::shared_ptr<const PhAudioClip> sound) {
    auto resource = std::make_shared<PhAudioClipResource>();
    resource->setClip(std::move(sound));
    return resource;
  }
};

void writeWav(const std::filesystem::path &path, const Sound &samples, int rate,
              int loopStart = 0, int loopEnd = 0, int root = 0) {
  std::string data;
  const auto four = [&](uint32_t value) {
    for (int i = 0; i < 4; ++i)
      data += static_cast<char>(value >> (8 * i));
  };
  const auto two = [&](uint32_t value) {
    data += static_cast<char>(value);
    data += static_cast<char>(value >> 8);
  };
  data += "fmt ";
  four(16);
  two(1);
  two(1);
  four(static_cast<uint32_t>(rate));
  four(static_cast<uint32_t>(rate) * 2);
  two(2);
  two(16);
  data += "data";
  four(static_cast<uint32_t>(samples.size() * 2));
  for (const float sample : samples)
    two(static_cast<uint16_t>(
        static_cast<int16_t>(std::lround(sample * 32767.0f))));
  if (loopEnd > 0) {
    data += "smpl";
    four(60);
    for (const uint32_t value :
         {0u, 0u, 0u, static_cast<uint32_t>(root), 0u, 0u, 0u, 1u, 0u, 0u, 0u,
          static_cast<uint32_t>(loopStart), static_cast<uint32_t>(loopEnd - 1),
          0u, 0u})
      four(value);
  }
  std::string whole = "RIFF";
  std::swap(whole, data);
  const std::string parts = std::move(whole);
  four(static_cast<uint32_t>(parts.size() + 4));
  data += "WAVE";
  data += parts;
  std::ofstream(path, std::ios::binary) << data;
}

} // namespace

TEST_F(PhSamplerNodeTest, ClipsAreOnKeysFromTheFirstUp) {
  sampler->setClips({clip(flat(0.1f)), nullptr, clip(flat(0.3f))});
  sampler->setFirstKey(60);
  compile();
  player->add(Type::NoteOn, 60, 100); // on its sample
  const Sound first = play(512);
  EXPECT_EQ(first[99], 0.0f);
  EXPECT_NEAR(first[100], 0.1f, 1e-5f);
  player->add(Type::NoteOn, 61);
  EXPECT_NEAR(play(512)[511], 0.1f, 1e-5f);
  player->add(Type::NoteOn, 62);
  EXPECT_NEAR(play(512)[511], 0.4f, 1e-5f);
}

TEST_F(PhSamplerNodeTest, KeysBetweenHaveTheNearest) {
  sampler->setClips({clip(tone(261.63)), clip(tone(523.25))});
  sampler->setFirstKey(60);
  sampler->setKeyStep(12);
  sampler->setFillKeys(true);
  const auto map = sampler->map();
  ASSERT_EQ(map->zones.size(), 2u);
  EXPECT_EQ(map->zones[0].lowKey, 0);
  EXPECT_EQ(map->zones[0].highKey + 1, map->zones[1].lowKey);
  EXPECT_EQ(map->zones[1].highKey, 127);
  compile();
  player->add(Type::NoteOn, 69);
  EXPECT_NEAR(pitchOf(play(24000)), 440.0, 1.0);
}

TEST_F(PhSamplerNodeTest, AZoneSaysMoreAndIsHeardAsItIsChanged) {
  auto zone = std::make_shared<PhSampleZoneResource>();
  zone->setClip(clip(flat(0.5f, kRate * 5)));
  zone->setLowKey(50); // and the highest is 60: whichever way round
  zone->setStart(4.0f);
  sampler->setZones({zone});
  EXPECT_EQ(sampler->map()->zones[0].start, 4 * kRate);
  const uint64_t before = sampler->processorSignature();
  EXPECT_EQ(sampler->map(), sampler->map()); // no edit, no other map
  compile();
  player->add(Type::NoteOn, 55);
  EXPECT_NEAR(play(512)[511], 0.5f, 1e-5f);

  zone->setVolume(-6.0206f);
  EXPECT_NE(sampler->processorSignature(), before);
  compile();
  EXPECT_NEAR(play(512)[511], 0.5f, 1e-5f); // what sounds is let be
  player->add(Type::NoteOn, 55);
  EXPECT_NEAR(play(512)[511], 0.75f, 1e-3f);
}

TEST_F(PhSamplerNodeTest, PlaysAnSfzFile) {
  const auto folder =
      std::filesystem::path(::testing::TempDir()) / "PhSamplerNodeTest";
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder / "audio");
  writeWav(folder / "audio" / "low hit.wav", Sound(44100, 0.25f), 44100);
  Sound loops(400, 0.1f);
  std::fill(loops.begin() + 100, loops.begin() + 300, 0.5f);
  writeWav(folder / "audio" / "held.wav", loops, 44100, 100, 300, 67);
  std::ofstream(folder / "kit.sfz")
      << "<control> default_path=audio/\n"
         "<region> sample=low hit.wav key=36\n"
         "<region> sample=held.wav lokey=60 hikey=72\n";
  std::ofstream(folder / "broken.sfz") << "<region> sample=gone.wav key=36\n";

  auto instrument = std::make_shared<PhSampledInstrumentResource>();
  instrument->setSourcePath((folder / "kit.sfz").string());
  instrument->load();
  EXPECT_EQ(instrument->status().severity, PhSeverity::Ok)
      << instrument->status().message;
  ASSERT_EQ(instrument->zoneCount(), 2);
  const PhSampleZone &held = instrument->map()->zones[1];
  EXPECT_EQ(held.clip->sampleRate(), 44100); // as it was recorded
  EXPECT_EQ(held.rootKey, 67);               // as the recording says
  EXPECT_EQ(held.play, PhSamplePlay::Loop);
  EXPECT_EQ(held.loopStart, 100);
  EXPECT_EQ(held.loopEnd, 300);

  sampler->setInstrument(instrument);
  compile();
  player->add(Type::NoteOn, 36);
  EXPECT_NEAR(play(512)[511], 0.25f, 1e-3f);
  player->add(Type::NoteOn, 67);
  EXPECT_NEAR(play(24000)[23999], 0.75f, 1e-3f);

  instrument->setSourcePath((folder / "broken.sfz").string());
  EXPECT_EQ(sampler->status().severity, PhSeverity::Warning);
  EXPECT_NE(sampler->status().message.find("gone.wav"), std::string::npos);
  instrument->setSourcePath((folder / "none.sfz").string());
  EXPECT_EQ(sampler->status().severity, PhSeverity::Error);
  std::filesystem::remove_all(folder);
}
