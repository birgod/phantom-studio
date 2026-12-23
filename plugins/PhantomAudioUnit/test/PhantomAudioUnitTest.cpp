// Runs the units every Mac has: Apple's effects and its small synthesizer.

#include <PhEngine.hpp>
#include "PhAudioUnitFormat.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#import <AppKit/AppKit.h>
#include <AudioToolbox/AudioToolbox.h>
#import <CoreAudioKit/CoreAudioKit.h>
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

const std::string kLowpass = "aufx:lpas:appl";
const std::string kDelay = "aufx:dely:appl";
const std::string kPitch = "aufx:nutp:appl";
const std::string kSynth = "aumu:dls :appl";

class PhantomAudioUnitTest : public ::testing::Test {
protected:
  static constexpr int kFrames = 256;
  static constexpr double kPi = 3.14159265358979323846;
  PhAudioUnitFormat format;
  Host host;
  std::unique_ptr<PhAudioPlugin> plugin;
  int64_t frame = 0;

  void open(const std::string &id, bool starts = true) {
    PhAudioPluginInfo info;
    info.format = format.name();
    info.id = info.path = id;
    std::string why;
    plugin = format.open(info, host, why);
    ASSERT_NE(plugin, nullptr) << why;
    if (starts)
      ASSERT_TRUE(plugin->start({48000, kFrames}));
  }
  uint32_t knob(const std::string &part) const {
    for (const auto &each : plugin->parameters())
      if (each.name.find(part) != std::string::npos)
        return each.id;
    ADD_FAILURE() << "no knob named " << part;
    return 0;
  }
  // How loud `blocks` of it are, with a tone of `hertz` going in.
  double play(int blocks, double hertz, const PhAudioEventList &notes = {},
              std::vector<PhAudioPluginChange> changes = {}) {
    const PhAudioPluginShape shape = plugin->shape();
    double sum = 0.0;
    const PhAudioEventList none;
    for (int b = 0; b < blocks; ++b) {
      std::vector<float> input(kFrames);
      for (int f = 0; f < kFrames; ++f)
        input[f] = static_cast<float>(
            0.5 * std::sin(2.0 * kPi * hertz * static_cast<double>(frame + f) /
                           48000.0));
      const std::vector<const float *> from(shape.inputs, input.data());
      const std::vector<const float *> side(shape.sidechain, input.data());
      std::vector<std::vector<float>> output(shape.made(),
                                             std::vector<float>(kFrames, 0.0f));
      std::vector<float *> to;
      for (auto &channel : output)
        to.push_back(channel.data());
      PhAudioPluginBlock block;
      block.input = from.data();
      block.sidechain = side.data();
      block.output = to.data();
      block.frames = kFrames;
      block.notes = b == 0 ? &notes : &none;
      if (b == 0)
        block.changes = changes;
      block.transport.frame = frame;
      plugin->process(block);
      frame += kFrames;
      for (const float sample : output.at(0))
        sum += sample * sample;
    }
    return std::sqrt(sum / (blocks * kFrames));
  }
};

TEST_F(PhantomAudioUnitTest, WhatTheSystemKnowsIsListed) {
  const auto found = format.candidates();
  const auto has = [&](const std::string &path) {
    return std::ranges::any_of(
        found, [&](const auto &each) { return each.path == path; });
  };
  EXPECT_TRUE(has(kLowpass));
  EXPECT_TRUE(has(kSynth));
  EXPECT_FALSE(has("auou:def :appl")) << "the speakers are no plugin";
  const auto one = format.look(kSynth);
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(one[0].id, kSynth);
  EXPECT_EQ(one[0].name, "DLSMusicDevice");
  EXPECT_EQ(one[0].vendor, "Apple");
  EXPECT_TRUE(one[0].instrument);
  EXPECT_FALSE(format.look(kLowpass).at(0).instrument);
  EXPECT_TRUE(format.look("aufx:none:none").empty());
  EXPECT_TRUE(format.look("nonsense").empty());
  std::string why;
  EXPECT_EQ(format.open({}, host, why), nullptr);
  EXPECT_FALSE(why.empty());
}

TEST_F(PhantomAudioUnitTest, AnEffectWorksOnTheSound) {
  open(kLowpass);
  EXPECT_EQ(plugin->shape().inputs, 2);
  EXPECT_EQ(plugin->shape().outputs, 2);
  const uint32_t cutoff = knob("Cutoff");
  play(20, 5000.0, {}, {{cutoff, 200.0}});
  EXPECT_LT(play(20, 5000.0), 0.01);
  play(20, 5000.0, {}, {{cutoff, 20000.0}});
  EXPECT_NEAR(play(20, 5000.0), 0.5 / std::sqrt(2.0), 0.03);
  EXPECT_NEAR(plugin->value(cutoff), 20000.0, 1.0);
  // Started for another rate, it is what it was.
  ASSERT_TRUE(plugin->start({44100, kFrames}));
  EXPECT_NEAR(plugin->value(cutoff), 20000.0, 1.0);
}

TEST_F(PhantomAudioUnitTest, ASilencedOneHasNoEchoLeft) {
  open(kDelay);
  play(60, 440.0, {}, {{knob("Delay Time"), 0.1}});
  EXPECT_GT(play(1, 0.0), 0.0) << "it goes on by itself";
  plugin->silence();
  EXPECT_LT(play(40, 0.0), 1e-4);
}

TEST_F(PhantomAudioUnitTest, ItsKnobsAreListed) {
  open(kLowpass, false);
  const auto knobs = plugin->parameters();
  ASSERT_GE(knobs.size(), 2u);
  const auto cutoff = std::ranges::find_if(
      knobs, [&](const auto &each) { return each.id == knob("Cutoff"); });
  EXPECT_NEAR(cutoff->least, 10.0, 1.0);
  EXPECT_GT(cutoff->most, 20000.0);
  EXPECT_FALSE(cutoff->readOnly);
  EXPECT_EQ(plugin->text(cutoff->id, 440.0), "440 Hz");
  plugin->apply(std::vector<PhAudioPluginChange>{{cutoff->id, 300.0}});
  EXPECT_NEAR(plugin->value(cutoff->id), 300.0, 0.1);
}

TEST_F(PhantomAudioUnitTest, NotesAreHeard) {
  open(kSynth);
  EXPECT_EQ(plugin->shape().inputs, 0);
  EXPECT_LT(play(10, 0.0), 1e-5);
  PhAudioEvent event;
  event.number = 60;
  event.value = 1.0f;
  event.note = 1;
  PhAudioEventList on;
  on.add(event);
  EXPECT_GT(play(40, 0.0, on), 0.001);
  event.type = PhAudioEventType::Silence;
  PhAudioEventList off;
  off.add(event);
  play(400, 0.0, off);
  EXPECT_LT(play(10, 0.0), 1e-3);
}

// A drum machine with three outputs, the second in one channel, each of a
// level of its own. None of Apple's gives a sound at a further one.
struct Drums {
  AudioComponentPlugInInterface interface{};
  AudioStreamBasicDescription formats[3]{};
  Float64 time = -1.0; // of the last block of the first output

  static constexpr UInt32 kChannels[3] = {2, 1, 2};
  static Drums &of(void *self) { return *static_cast<Drums *>(self); }

  static OSStatus info(void *, AudioUnitPropertyID, AudioUnitScope,
                       AudioUnitElement, UInt32 *, Boolean *) {
    return kAudioUnitErr_InvalidProperty;
  }
  static OSStatus get(void *self, AudioUnitPropertyID id, AudioUnitScope scope,
                      AudioUnitElement bus, void *to, UInt32 *size) {
    if (id == kAudioUnitProperty_ElementCount) {
      *static_cast<UInt32 *>(to) = scope == kAudioUnitScope_Output ? 3 : 0;
      *size = sizeof(UInt32);
      return noErr;
    }
    if (scope != kAudioUnitScope_Output || bus > 2)
      return kAudioUnitErr_InvalidProperty;
    if (id == kAudioUnitProperty_StreamFormat) {
      auto &format = of(self).formats[bus];
      format.mChannelsPerFrame = kChannels[bus];
      std::memcpy(to, &format, sizeof(format));
      *size = sizeof(format);
      return noErr;
    }
    if (id == kAudioUnitProperty_ElementName && bus == 1) {
      *static_cast<CFStringRef *>(to) =
          CFStringCreateWithCString(nullptr, "Snare", kCFStringEncodingUTF8);
      *size = sizeof(CFStringRef);
      return noErr;
    }
    return kAudioUnitErr_InvalidProperty;
  }
  static OSStatus set(void *self, AudioUnitPropertyID id, AudioUnitScope scope,
                      AudioUnitElement bus, const void *from, UInt32 size) {
    if (id != kAudioUnitProperty_StreamFormat)
      return noErr;
    AudioStreamBasicDescription format{};
    if (scope != kAudioUnitScope_Output || bus > 2 || size != sizeof(format))
      return kAudioUnitErr_InvalidProperty;
    std::memcpy(&format, from, sizeof(format));
    if (format.mChannelsPerFrame != kChannels[bus])
      return kAudioUnitErr_FormatNotSupported;
    of(self).formats[bus] = format;
    return noErr;
  }
  static OSStatus render(void *self, AudioUnitRenderActionFlags *,
                         const AudioTimeStamp *time, UInt32 bus, UInt32 frames,
                         AudioBufferList *to) {
    if (bus == 0)
      of(self).time = time->mSampleTime;
    if (time->mSampleTime != of(self).time ||
        to->mNumberBuffers != kChannels[bus])
      return kAudioUnitErr_InvalidParameter;
    for (UInt32 c = 0; c < to->mNumberBuffers; ++c)
      std::fill_n(static_cast<float *>(to->mBuffers[c].mData), frames,
                  0.25f * static_cast<float>(bus + 1));
    return noErr;
  }
  static OSStatus nothing(void *) { return noErr; }
  static OSStatus reset(void *, AudioUnitScope, AudioUnitElement) {
    return noErr;
  }
  static OSStatus listen(void *, AudioUnitPropertyID,
                         AudioUnitPropertyListenerProc, void *) {
    return noErr;
  }

  static AudioComponentMethod lookup(SInt16 selector) {
    const auto method = [](auto *function) {
      return reinterpret_cast<AudioComponentMethod>(function);
    };
    switch (selector) {
    case kAudioUnitInitializeSelect:
    case kAudioUnitUninitializeSelect:
      return method(nothing);
    case kAudioUnitGetPropertyInfoSelect:
      return method(info);
    case kAudioUnitGetPropertySelect:
      return method(get);
    case kAudioUnitSetPropertySelect:
      return method(set);
    case kAudioUnitAddPropertyListenerSelect:
    case kAudioUnitRemovePropertyListenerWithUserDataSelect:
      return method(listen);
    case kAudioUnitRenderSelect:
      return method(render);
    case kAudioUnitResetSelect:
      return method(reset);
    default:
      return nullptr;
    }
  }
  static AudioComponentPlugInInterface *
  make(const AudioComponentDescription *) {
    auto *made = new Drums();
    made->interface.Open = [](void *, AudioComponentInstance) -> OSStatus {
      return noErr;
    };
    made->interface.Close = [](void *self) -> OSStatus {
      delete static_cast<Drums *>(self);
      return noErr;
    };
    made->interface.Lookup = lookup;
    return &made->interface; // the first of it, and so it itself
  }
};

// An effect of three inputs, each ten times as loud as the one before it. None
// of Apple's has as many.
struct Blend : Drums {
  static inline AURenderCallbackStruct from[3]{};

  static OSStatus get(void *self, AudioUnitPropertyID id, AudioUnitScope scope,
                      AudioUnitElement bus, void *to, UInt32 *size) {
    if (id == kAudioUnitProperty_ElementCount) {
      *static_cast<UInt32 *>(to) = scope == kAudioUnitScope_Output  ? 1
                                   : scope == kAudioUnitScope_Input ? 3
                                                                    : 0;
      *size = sizeof(UInt32);
      return noErr;
    }
    if (id == kAudioUnitProperty_ElementName && bus == 2) {
      *static_cast<CFStringRef *>(to) =
          CFStringCreateWithCString(nullptr, "Extra", kCFStringEncodingUTF8);
      *size = sizeof(CFStringRef);
      return noErr;
    }
    // Every bus is as the first output is.
    return id == kAudioUnitProperty_StreamFormat
               ? Drums::get(self, id, kAudioUnitScope_Output, 0, to, size)
               : static_cast<OSStatus>(kAudioUnitErr_InvalidProperty);
  }
  static OSStatus set(void *self, AudioUnitPropertyID id, AudioUnitScope scope,
                      AudioUnitElement bus, const void *value, UInt32 size) {
    if (id == kAudioUnitProperty_SetRenderCallback) {
      if (scope != kAudioUnitScope_Input || bus > 2)
        return kAudioUnitErr_InvalidElement;
      std::memcpy(&from[bus], value, size);
      return noErr;
    }
    return Drums::set(self, id, kAudioUnitScope_Output, 0, value, size);
  }
  static OSStatus render(void *, AudioUnitRenderActionFlags *flags,
                         const AudioTimeStamp *time, UInt32, UInt32 frames,
                         AudioBufferList *to) {
    std::vector<float> sum(frames, 0.0f);
    float level = 1.0f;
    for (UInt32 bus = 0; bus < 3; ++bus, level *= 10.0f) {
      struct {
        AudioBufferList list;
        AudioBuffer second;
      } in{};
      in.list.mNumberBuffers = 2;
      if (from[bus].inputProc(from[bus].inputProcRefCon, flags, time, bus,
                              frames, &in.list) != noErr)
        continue; // nobody gives any
      for (UInt32 f = 0; f < frames; ++f)
        sum[f] += level * static_cast<const float *>(in.second.mData)[f];
    }
    for (UInt32 c = 0; c < to->mNumberBuffers; ++c)
      std::copy(sum.begin(), sum.end(),
                static_cast<float *>(to->mBuffers[c].mData));
    return noErr;
  }
  static AudioComponentMethod lookup(SInt16 selector) {
    switch (selector) {
    case kAudioUnitGetPropertySelect:
      return reinterpret_cast<AudioComponentMethod>(get);
    case kAudioUnitSetPropertySelect:
      return reinterpret_cast<AudioComponentMethod>(set);
    case kAudioUnitRenderSelect:
      return reinterpret_cast<AudioComponentMethod>(render);
    default:
      return Drums::lookup(selector);
    }
  }
  static AudioComponentPlugInInterface *
  make(const AudioComponentDescription *of) {
    AudioComponentPlugInInterface *made = Drums::make(of);
    made->Lookup = lookup;
    return made;
  }
};

TEST_F(PhantomAudioUnitTest, FurtherInputsAreHeard) {
  const AudioComponentDescription blend{kAudioUnitType_Effect, 'blnd', 'Phnt',
                                        0, 0};
  ASSERT_NE(
      AudioComponentRegister(&blend, CFSTR("Phantom: Blend"), 1, Blend::make),
      nullptr);
  open("aufx:blnd:Phnt");
  EXPECT_EQ(plugin->shape(), (PhAudioPluginShape{2, 2, 2, {}, {{"Extra", 2}}}));
  const auto play = [&](bool hasExtra) {
    const std::vector<float> in(kFrames, 0.001f), more(kFrames, 0.002f);
    const float *const pair[] = {in.data(), in.data()};
    const float *const extra[] = {more.data(), more.data()};
    std::vector<float> l(kFrames), r(kFrames);
    float *const to[] = {l.data(), r.data()};
    PhAudioPluginBlock block;
    block.input = pair;
    block.sidechain = pair;
    block.furtherInput = hasExtra ? extra : nullptr;
    block.output = to;
    block.frames = kFrames;
    plugin->process(block);
    return r.back();
  };
  EXPECT_NEAR(play(true), 0.211f, 1e-6f);
  EXPECT_NEAR(play(false), 0.011f, 1e-6f);
}

TEST_F(PhantomAudioUnitTest, FurtherOutputsAreHeardByThemselves) {
  const AudioComponentDescription drums{kAudioUnitType_MusicDevice, 'drum',
                                        'Phnt', 0, 0};
  ASSERT_NE(
      AudioComponentRegister(&drums, CFSTR("Phantom: Drums"), 1, Drums::make),
      nullptr);
  open("aumu:drum:Phnt");
  EXPECT_EQ(plugin->shape(),
            (PhAudioPluginShape{0, 0, 2, {{"Snare", 1}, {"", 2}}}));
  std::vector<std::vector<float>> made(5, std::vector<float>(kFrames, 0.0f));
  // Nobody hears the snare.
  float *const to[] = {made[0].data(), made[1].data(), nullptr, made[3].data(),
                       made[4].data()};
  PhAudioPluginBlock block;
  block.output = to;
  block.frames = kFrames;
  for (int i = 0; i < 2; ++i)
    plugin->process(block);
  EXPECT_EQ(made[1].back(), 0.25f);
  EXPECT_EQ(made[3].front(), 0.75f);
  EXPECT_EQ(made[4].back(), 0.75f);
  float *const all[] = {made[0].data(), made[1].data(), made[2].data(),
                        made[3].data(), made[4].data()};
  block.output = all;
  plugin->process(block);
  EXPECT_EQ(made[2].back(), 0.5f);
  EXPECT_EQ(made[4].back(), 0.75f);
}

TEST_F(PhantomAudioUnitTest, WhatItSavesItReads) {
  open(kLowpass);
  const uint32_t cutoff = knob("Cutoff");
  play(1, 100.0, {}, {{cutoff, 1234.0}});
  const auto saved = plugin->state();
  EXPECT_FALSE(saved.empty());
  open(kLowpass, false);
  EXPECT_TRUE(plugin->setState(saved));
  EXPECT_NEAR(plugin->value(cutoff), 1234.0, 0.5);
  EXPECT_FALSE(plugin->setState(std::vector<uint8_t>(10, 7)));
  EXPECT_FALSE(plugin->setState({}));
}

NSSlider *sliderIn(NSView *view) {
  if ([view isKindOfClass:[NSSlider class]])
    return static_cast<NSSlider *>(view);
  for (NSView *each in view.subviews)
    if (NSSlider *found = sliderIn(each))
      return found;
  return nil;
}

TEST_F(PhantomAudioUnitTest, WhatItsWindowTurnsIsTold) {
  @autoreleasepool {
    open(kPitch);  // has no window of its own: sliders, made by macOS
    knob("Pitch"); // listed, and so listened to
    NSView *parent = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 500, 300)];
    EXPECT_FALSE(plugin->openEditor(nullptr));
    ASSERT_TRUE(plugin->openEditor((__bridge void *)parent));
    EXPECT_EQ(parent.subviews.count, 1u);
    EXPECT_GT(plugin->editorSize().width, 50);
    EXPECT_GT(plugin->editorSize().height, 20);
    NSSlider *slider = sliderIn(parent);
    ASSERT_NE(slider, nil);
    slider.doubleValue = (slider.minValue + slider.maxValue) / 3.0;
    [slider sendAction:slider.action to:slider.target];
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.2, false);
    EXPECT_FALSE(host.moved.empty());
    for (const auto &[id, value] : host.moved)
      EXPECT_NEAR(plugin->value(id), value, 1e-3);
    [parent.subviews[0] setFrameSize:NSMakeSize(321, 123)];
    plugin->idle();
    EXPECT_EQ(host.size.width, 321);
    // The window following it does not make it grow again.
    host.size = {};
    [parent setFrameSize:NSMakeSize(700, 500)];
    plugin->idle();
    EXPECT_EQ(host.size.width, 0);
    EXPECT_TRUE(plugin->isEditorResizable());
    EXPECT_EQ(plugin->resizeEditor({400, 200}).width, 400);
    plugin->closeEditor();
    EXPECT_EQ(parent.subviews.count, 0u);
    open(kLowpass); // has one
    ASSERT_TRUE(plugin->openEditor((__bridge void *)parent));
    EXPECT_FALSE([parent.subviews[0] isKindOfClass:[AUGenericView class]]);
  }
}

} // namespace
