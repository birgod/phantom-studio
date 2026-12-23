#include "PhAudioUnitFormat.hpp"

#include <audio/plugin/PhAudioPluginMidi.hpp>
#include "PhAudioUnitView.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include <AudioToolbox/AudioToolbox.h>

namespace {

// ── Names ────────────────────────────────────────────────────────────────────

// "dls ", or its number where that is no text.
std::string textOfCode(OSType code) {
  std::string text;
  for (int shift = 24; shift >= 0; shift -= 8)
    text += static_cast<char>(code >> shift & 0xff);
  return std::ranges::all_of(
             text, [](char c) { return c >= ' ' && c <= '~' && c != ':'; })
             ? text
             : std::format("{:08x}", code);
}

std::optional<OSType> codeOfText(const std::string &text) {
  OSType code = 0;
  if (text.size() == 4) {
    for (const char c : text)
      code = code << 8 | static_cast<uint8_t>(c);
    return code;
  }
  if (text.size() == 8 && std::sscanf(text.c_str(), "%8x", &code) == 1)
    return code;
  return std::nullopt;
}

std::string pathOf(const AudioComponentDescription &unit) {
  return textOfCode(unit.componentType) + ":" +
         textOfCode(unit.componentSubType) + ":" +
         textOfCode(unit.componentManufacturer);
}

AudioComponent componentOf(const std::string &path) {
  const size_t first = path.find(':');
  const size_t second = path.find(':', first + 1);
  if (first == std::string::npos || second == std::string::npos)
    return nullptr;
  const auto type = codeOfText(path.substr(0, first));
  const auto subtype = codeOfText(path.substr(first + 1, second - first - 1));
  const auto maker = codeOfText(path.substr(second + 1));
  if (!type || !subtype || !maker)
    return nullptr;
  AudioComponentDescription wanted{};
  wanted.componentType = *type;
  wanted.componentSubType = *subtype;
  wanted.componentManufacturer = *maker;
  return AudioComponentFindNext(nullptr, &wanted);
}

std::string textOf(CFStringRef text) {
  if (!text)
    return {};
  const CFIndex room = CFStringGetMaximumSizeForEncoding(
                           CFStringGetLength(text), kCFStringEncodingUTF8) +
                       1;
  std::string out(static_cast<size_t>(room), '\0');
  if (!CFStringGetCString(text, out.data(), room, kCFStringEncodingUTF8))
    return {};
  out.resize(std::strlen(out.c_str()));
  return out;
}
std::string takeText(CFStringRef text) {
  std::string out = textOf(text);
  if (text)
    CFRelease(text);
  return out;
}

// The kinds that make or work on a sound here. The others mix, pan, convert or
// are the machine's own outputs.
bool isInstrument(OSType type) { return type == kAudioUnitType_MusicDevice; }
bool isWanted(OSType type) {
  return isInstrument(type) || type == kAudioUnitType_Effect ||
         type == kAudioUnitType_MusicEffect || type == kAudioUnitType_Generator;
}

const char *unitOf(AudioUnitParameterUnit unit) {
  switch (unit) {
  case kAudioUnitParameterUnit_Percent:
  case kAudioUnitParameterUnit_EqualPowerCrossfade:
    return " %";
  case kAudioUnitParameterUnit_Seconds:
    return " s";
  case kAudioUnitParameterUnit_Milliseconds:
    return " ms";
  case kAudioUnitParameterUnit_Hertz:
    return " Hz";
  case kAudioUnitParameterUnit_Decibels:
    return " dB";
  case kAudioUnitParameterUnit_Cents:
    return " cents";
  case kAudioUnitParameterUnit_RelativeSemiTones:
    return " semitones";
  case kAudioUnitParameterUnit_Degrees:
    return " °";
  case kAudioUnitParameterUnit_BPM:
    return " BPM";
  case kAudioUnitParameterUnit_Octaves:
    return " octaves";
  default:
    return "";
  }
}

} // namespace

// ── A unit ───────────────────────────────────────────────────────────────────

namespace {

class AudioUnitPlugin final : public PhAudioPlugin {
private:
  PhAudioPluginHost &_host;
  AudioUnit _unit = nullptr;
  OSType _type = 0;
  std::unique_ptr<PhAudioUnitView> _view;
  PhAudioPluginSize _viewSize;

  PhAudioPluginShape _shape;
  std::vector<AudioUnitElement> _furtherBuses; // of those in _shape
  // Of every input: what it is given, of the channels of all of its kind.
  struct Source {
    int first = 0;
    int channels = 0;
  };
  std::vector<Source> _sources;
  bool _active = false;
  int _framesMost = 0;
  double _sampleRate = 48000.0;
  int _latency = 0; // as it was when it started

  // Audio thread.
  const PhAudioPluginBlock *_block = nullptr; // the one it is in
  AudioBufferList *_buffers = nullptr;
  std::vector<uint8_t> _buffersRoom;
  double _time = 0.0; // samples, as the unit counts them
  PhAudioPluginPlayed _played;

  // Knobs turned by us, for its window to hear of.
  static constexpr uint32_t kRoom = 1024;
  std::array<AudioUnitParameterID, kRoom> _told{};
  std::atomic<uint32_t> _toldWritten{0};
  std::atomic<uint32_t> _toldRead{0};
  std::atomic<bool> _toldLost{false};

  AUEventListenerRef _listener = nullptr;
  std::set<AudioUnitParameterID> _listened;

  // Said by any thread, heard in idle().
  std::atomic<bool> _latencyChanged{false};
  std::atomic<bool> _listChanged{false};

  template <typename T>
  bool get(AudioUnitPropertyID id, T &value,
           AudioUnitScope scope = kAudioUnitScope_Global,
           AudioUnitElement element = 0) const {
    UInt32 size = sizeof(T);
    return AudioUnitGetProperty(_unit, id, scope, element, &value, &size) ==
               noErr &&
           size == sizeof(T);
  }
  template <typename T>
  bool set(AudioUnitPropertyID id, const T &value,
           AudioUnitScope scope = kAudioUnitScope_Global,
           AudioUnitElement element = 0) {
    return AudioUnitSetProperty(_unit, id, scope, element, &value, sizeof(T)) ==
           noErr;
  }

  // ── What the unit asks and says ──────────────────────────────────────────

  static void changed(void *self, AudioUnit, AudioUnitPropertyID id,
                      AudioUnitScope, AudioUnitElement) {
    auto &plugin = *static_cast<AudioUnitPlugin *>(self);
    if (id == kAudioUnitProperty_Latency)
      plugin._latencyChanged = true;
    else
      plugin._listChanged = true;
  }

  // On the main thread: the listener is of its run loop.
  static void turned(void *self, void *, const AudioUnitEvent *event, UInt64,
                     AudioUnitParameterValue value) {
    auto &plugin = *static_cast<AudioUnitPlugin *>(self);
    if (event->mEventType == kAudioUnitEvent_ParameterValueChange)
      plugin._host.parameterMoved(event->mArgument.mParameter.mParameterID,
                                  value);
  }

  // What goes in, by the bus.
  static OSStatus pull(void *self, AudioUnitRenderActionFlags *,
                       const AudioTimeStamp *, UInt32 bus, UInt32 frames,
                       AudioBufferList *to) {
    const auto &plugin = *static_cast<AudioUnitPlugin *>(self);
    const PhAudioPluginBlock *block = plugin._block;
    const Source source =
        bus < plugin._sources.size() ? plugin._sources[bus] : Source{};
    const float *const *from = !block     ? nullptr
                               : bus == 0 ? block->input
                               : bus == 1 ? block->sidechain
                                          : block->furtherInput;
    if (from)
      from += source.first;
    const int channels = source.channels;
    const bool fits = from && frames <= static_cast<UInt32>(block->frames);
    for (UInt32 c = 0; c < to->mNumberBuffers; ++c) {
      AudioBuffer &buffer = to->mBuffers[c];
      const bool isThere = fits && static_cast<int>(c) < channels;
      if (!buffer.mData) {
        if (!isThere)
          return kAudioUnitErr_NoConnection;
        buffer.mData = const_cast<float *>(from[c]); // it only reads them
        buffer.mDataByteSize = frames * sizeof(float);
      } else if (isThere) {
        std::memcpy(buffer.mData, from[c], frames * sizeof(float));
      } else {
        std::memset(buffer.mData, 0, buffer.mDataByteSize);
      }
    }
    return noErr;
  }

  static OSStatus beatOf(void *self, Float64 *beat, Float64 *tempo) {
    const auto *block = static_cast<AudioUnitPlugin *>(self)->_block;
    if (!block)
      return kAudioUnitErr_CannotDoInCurrentContext;
    if (beat)
      *beat = block->transport.quarter;
    if (tempo)
      *tempo = block->transport.perFrame * block->sampleRate * 60.0;
    return noErr;
  }
  static OSStatus barOf(void *self, UInt32 *toBeat, Float32 *over,
                        UInt32 *under, Float64 *start) {
    const auto *block = static_cast<AudioUnitPlugin *>(self)->_block;
    if (!block)
      return kAudioUnitErr_CannotDoInCurrentContext;
    const double quarter = block->transport.quarter;
    const double bar = std::max(block->transport.bar, 0.0625);
    const bool whole = bar == std::floor(bar);
    if (toBeat)
      *toBeat = static_cast<UInt32>((std::ceil(quarter) - quarter) /
                                    std::max(block->transport.perFrame, 1e-9));
    if (over)
      *over = static_cast<Float32>(whole ? bar : bar * 2.0);
    if (under)
      *under = whole ? 4 : 8;
    if (start)
      *start = std::floor(quarter / bar) * bar;
    return noErr;
  }
  static OSStatus transportOf(void *self, Boolean *playing, Boolean *changed,
                              Float64 *samples, Boolean *cycling,
                              Float64 *cycleStart, Float64 *cycleEnd) {
    const auto *block = static_cast<AudioUnitPlugin *>(self)->_block;
    if (!block)
      return kAudioUnitErr_CannotDoInCurrentContext;
    const PhAudioTransport &music = block->transport;
    if (playing)
      *playing = music.playing;
    if (changed)
      *changed = false;
    if (samples)
      *samples = music.perFrame > 0.0 ? music.quarter / music.perFrame : 0.0;
    if (cycling)
      *cycling = false;
    if (cycleStart)
      *cycleStart = 0.0;
    if (cycleEnd)
      *cycleEnd = 0.0;
    return noErr;
  }

  static OSStatus heard(void *self, const AudioTimeStamp *, UInt32,
                        const MIDIPacketList *list) {
    auto &plugin = *static_cast<AudioUnitPlugin *>(self);
    if (!plugin._block || !plugin._block->played)
      return noErr;
    const MIDIPacket *packet = &list->packet[0];
    for (UInt32 p = 0; p < list->numPackets; ++p) {
      const int offset = std::clamp(static_cast<int>(packet->timeStamp), 0,
                                    plugin._block->frames - 1);
      for (int i = 0; i < packet->length;) {
        const Byte status = packet->data[i];
        const int size = status < 0x80 || status >= 0xf0 ? 0
                         : (status & 0xe0) == 0xc0       ? 2
                                                         : 3;
        if (size == 0 || i + size > packet->length)
          break;
        const uint8_t bytes[3] = {status, packet->data[i + 1],
                                  size == 3 ? packet->data[i + 2] : Byte{0}};
        plugin._played.midi(plugin._block->played, offset, bytes);
        i += size;
      }
      packet = MIDIPacketNext(packet);
    }
    return noErr;
  }

  // ── Setting up ───────────────────────────────────────────────────────────

  int busesOf(AudioUnitScope scope) const {
    UInt32 count = 0;
    return get(kAudioUnitProperty_ElementCount, count, scope)
               ? static_cast<int>(count)
               : 0;
  }

  // Asks for two channels, unless it is to be `asItIs`, and takes what it gets.
  int channelsOf(AudioUnitScope scope, AudioUnitElement bus,
                 bool asItIs = false) {
    AudioStreamBasicDescription format{};
    format.mSampleRate = _sampleRate;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags =
        static_cast<AudioFormatFlags>(kAudioFormatFlagsNativeFloatPacked) |
        kAudioFormatFlagIsNonInterleaved;
    format.mBytesPerPacket = sizeof(float);
    format.mFramesPerPacket = 1;
    format.mBytesPerFrame = sizeof(float);
    format.mBitsPerChannel = 32;
    for (const UInt32 channels : {2u, 1u}) {
      format.mChannelsPerFrame = channels;
      if (!asItIs && set(kAudioUnitProperty_StreamFormat, format, scope, bus))
        return static_cast<int>(channels);
    }
    AudioStreamBasicDescription has{};
    if (!get(kAudioUnitProperty_StreamFormat, has, scope, bus))
      return 0;
    format.mChannelsPerFrame = has.mChannelsPerFrame;
    return set(kAudioUnitProperty_StreamFormat, format, scope, bus)
               ? static_cast<int>(std::min(has.mChannelsPerFrame, 64u))
               : 0;
  }

  std::string nameOf(AudioUnitScope scope, AudioUnitElement bus) const {
    CFStringRef name = nullptr;
    get(kAudioUnitProperty_ElementName, name, scope, bus);
    return takeText(name);
  }

  // While it is not active.
  void readBuses() {
    _shape = {};
    if (busesOf(kAudioUnitScope_Output) > 0)
      _shape.outputs = channelsOf(kAudioUnitScope_Output, 0);
    _furtherBuses.clear();
    for (int bus = 1; bus < busesOf(kAudioUnitScope_Output); ++bus) {
      const auto element = static_cast<AudioUnitElement>(bus);
      const int made = channelsOf(kAudioUnitScope_Output, element, true);
      if (made <= 0)
        continue;
      _shape.further.push_back({nameOf(kAudioUnitScope_Output, element), made});
      _furtherBuses.push_back(element);
    }
    const int inputs = isInstrument(_type) || _type == kAudioUnitType_Generator
                           ? 0
                           : busesOf(kAudioUnitScope_Input);
    _sources.assign(static_cast<size_t>(std::max(inputs, 0)), {});
    AURenderCallbackStruct callback{pull, this};
    for (int bus = 0; bus < inputs; ++bus) {
      const auto element = static_cast<AudioUnitElement>(bus);
      Source &source = _sources[element];
      source.channels = channelsOf(kAudioUnitScope_Input, element, bus > 1);
      if (bus == 0) {
        _shape.inputs = source.channels;
      } else if (bus == 1) {
        _shape.sidechain = source.channels;
      } else if (source.channels > 0) {
        source.first = _shape.taken();
        _shape.furtherInputs.push_back(
            {nameOf(kAudioUnitScope_Input, element), source.channels});
      }
      set(kAudioUnitProperty_SetRenderCallback, callback, kAudioUnitScope_Input,
          element);
    }
    const auto channels = static_cast<size_t>(_shape.made());
    _buffersRoom.assign(offsetof(AudioBufferList, mBuffers) +
                            sizeof(AudioBuffer) * std::max<size_t>(channels, 1),
                        0);
    _buffers = reinterpret_cast<AudioBufferList *>(_buffersRoom.data());
  }

  // Tells those who watch its knobs, which are its windows, of one we turned.
  void settle() {
    const uint32_t end = _toldWritten.load(std::memory_order_acquire);
    uint32_t at = _toldRead.load(std::memory_order_relaxed);
    const auto notify = [&](AudioUnitParameterID id) {
      const AudioUnitParameter parameter{_unit, id, kAudioUnitScope_Global, 0};
      AUParameterListenerNotify(_listener, nullptr, &parameter);
    };
    for (; at != end; ++at)
      notify(_told[at % kRoom]);
    _toldRead.store(at, std::memory_order_release);
    if (_toldLost.exchange(false))
      notify(kAUParameterListener_AnyParameter);
  }
  void turn(const PhAudioPluginChange &change) {
    AudioUnitSetParameter(_unit, change.id, kAudioUnitScope_Global, 0,
                          static_cast<float>(change.value), 0);
    const uint32_t at = _toldWritten.load(std::memory_order_relaxed);
    if (at - _toldRead.load(std::memory_order_acquire) >= kRoom) {
      _toldLost = true;
      return;
    }
    _told[at % kRoom] = change.id;
    _toldWritten.store(at + 1, std::memory_order_release);
  }

  void listen(const std::vector<PhAudioPluginParameter> &parameters) {
    for (const PhAudioPluginParameter &each : parameters) {
      if (each.readOnly || !_listened.insert(each.id).second)
        continue;
      AudioUnitEvent event{};
      event.mEventType = kAudioUnitEvent_ParameterValueChange;
      event.mArgument.mParameter = {_unit, each.id, kAudioUnitScope_Global, 0};
      AUEventListenerAddEventType(_listener, nullptr, &event);
    }
  }

  bool infoOf(AudioUnitParameterID id, AudioUnitParameterInfo &info) const {
    return get(kAudioUnitProperty_ParameterInfo, info, kAudioUnitScope_Global,
               id);
  }
  static void release(const AudioUnitParameterInfo &info) {
    if ((info.flags & kAudioUnitParameterFlag_CFNameRelease) &&
        (info.flags & kAudioUnitParameterFlag_HasCFNameString))
      CFRelease(info.cfNameString);
  }

public:
  explicit AudioUnitPlugin(PhAudioPluginHost &host) : _host(host) {}

  ~AudioUnitPlugin() override {
    if (!_unit)
      return;
    closeEditor();
    stop();
    if (_listener)
      AUListenerDispose(_listener);
    for (const AudioUnitPropertyID id :
         {kAudioUnitProperty_Latency, kAudioUnitProperty_ParameterList,
          kAudioUnitProperty_PresentPreset})
      AudioUnitRemovePropertyListenerWithUserData(_unit, id, changed, this);
    AudioComponentInstanceDispose(_unit);
  }

  bool open(AudioComponent component, std::string &why) {
    AudioComponentDescription description{};
    AudioComponentGetDescription(component, &description);
    _type = description.componentType;
    if (AudioComponentInstanceNew(component, &_unit) != noErr || !_unit) {
      _unit = nullptr;
      why = "it did not start";
      return false;
    }
    for (const AudioUnitPropertyID id :
         {kAudioUnitProperty_Latency, kAudioUnitProperty_ParameterList,
          kAudioUnitProperty_PresentPreset})
      AudioUnitAddPropertyListener(_unit, id, changed, this);
    AUEventListenerCreate(turned, this, CFRunLoopGetMain(),
                          kCFRunLoopCommonModes, 0.02f, 0.02f, &_listener);

    HostCallbackInfo callbacks{};
    callbacks.hostUserData = this;
    callbacks.beatAndTempoProc = beatOf;
    callbacks.musicalTimeLocationProc = barOf;
    callbacks.transportStateProc = transportOf;
    set(kAudioUnitProperty_HostCallbacks, callbacks);
    const AUMIDIOutputCallbackStruct midi{heard, this};
    set(kAudioUnitProperty_MIDIOutputCallback, midi);
    readBuses();
    if (_shape.outputs == 0) {
      why = "it has no sound to give";
      return false;
    }
    return true;
  }

  PhAudioPluginShape shape() const override { return _shape; }

  // ── Knobs ────────────────────────────────────────────────────────────────

  std::vector<PhAudioPluginParameter> parameters() const override {
    std::vector<PhAudioPluginParameter> found;
    UInt32 size = 0;
    if (AudioUnitGetPropertyInfo(_unit, kAudioUnitProperty_ParameterList,
                                 kAudioUnitScope_Global, 0, &size,
                                 nullptr) != noErr)
      return found;
    std::vector<AudioUnitParameterID> ids(size / sizeof(AudioUnitParameterID));
    if (ids.empty() ||
        AudioUnitGetProperty(_unit, kAudioUnitProperty_ParameterList,
                             kAudioUnitScope_Global, 0, ids.data(),
                             &size) != noErr)
      return found;
    for (const AudioUnitParameterID id : ids) {
      AudioUnitParameterInfo info{};
      if (!infoOf(id, info))
        continue;
      const bool isRead =
          (info.flags & kAudioUnitParameterFlag_IsReadable) != 0;
      const bool isWritten =
          (info.flags & kAudioUnitParameterFlag_IsWritable) != 0;
      if (isRead || isWritten) {
        PhAudioPluginParameter each;
        each.id = id;
        each.name =
            (info.flags & kAudioUnitParameterFlag_HasCFNameString)
                ? textOf(info.cfNameString)
                : std::string(info.name, strnlen(info.name, sizeof(info.name)));
        if (info.flags & kAudioUnitParameterFlag_HasClump) {
          AudioUnitParameterNameInfo group{};
          group.inID = info.clumpID;
          group.inDesiredLength = kAudioUnitParameterName_Full;
          if (get(kAudioUnitProperty_ParameterClumpName, group))
            each.group = takeText(group.outName);
        }
        each.least = info.minValue;
        each.most = info.maxValue;
        each.initial = info.defaultValue;
        const bool isWhole = info.unit == kAudioUnitParameterUnit_Indexed ||
                             info.unit == kAudioUnitParameterUnit_Boolean;
        each.steps = isWhole ? static_cast<int>(std::clamp(
                                   info.maxValue - info.minValue, 1.0f, 1e6f))
                             : 0;
        each.readOnly = !isWritten;
        found.push_back(std::move(each));
      }
      release(info);
    }
    const_cast<AudioUnitPlugin *>(this)->listen(found);
    return found;
  }
  double value(uint32_t id) const override {
    AudioUnitParameterValue value = 0.0f;
    AudioUnitGetParameter(_unit, id, kAudioUnitScope_Global, 0, &value);
    return value;
  }
  std::string text(uint32_t id, double value) const override {
    AudioUnitParameterInfo info{};
    if (!infoOf(id, info))
      return {};
    release(info);
    const auto number = static_cast<AudioUnitParameterValue>(value);
    if (info.flags & kAudioUnitParameterFlag_ValuesHaveStrings) {
      AudioUnitParameterStringFromValue text{};
      text.inParamID = id;
      text.inValue = &number;
      if (get(kAudioUnitProperty_ParameterStringFromValue, text))
        if (std::string out = takeText(text.outString); !out.empty())
          return out;
    }
    if (info.unit == kAudioUnitParameterUnit_Boolean)
      return value > 0.5 ? "On" : "Off";
    if (info.unit == kAudioUnitParameterUnit_Indexed) {
      CFArrayRef names = nullptr;
      if (get(kAudioUnitProperty_ParameterValueStrings, names,
              kAudioUnitScope_Global, id) &&
          names) {
        const auto index =
            static_cast<CFIndex>(std::lround(value - info.minValue));
        std::string out;
        if (index >= 0 && index < CFArrayGetCount(names))
          out = textOf(
              static_cast<CFStringRef>(CFArrayGetValueAtIndex(names, index)));
        CFRelease(names);
        return out;
      }
    }
    return std::format("{:.4g}{}", value, unitOf(info.unit));
  }
  void apply(std::span<const PhAudioPluginChange> changes) override {
    for (const PhAudioPluginChange &change : changes)
      turn(change);
  }

  // ── Running ──────────────────────────────────────────────────────────────

  bool start(const PhAudioPluginSetup &setup) override {
    stop();
    _framesMost = std::max(setup.blockSize, 1);
    _sampleRate = setup.sampleRate;
    readBuses();
    const auto most = static_cast<UInt32>(_framesMost);
    set(kAudioUnitProperty_MaximumFramesPerSlice, most);
    _active = AudioUnitInitialize(_unit) == noErr;
    _latency = latencyNow();
    _latencyChanged = false;
    return _active && _shape.outputs > 0;
  }
  void stop() override {
    if (std::exchange(_active, false))
      AudioUnitUninitialize(_unit);
  }
  int latencyNow() const {
    Float64 seconds = 0.0;
    return _active && get(kAudioUnitProperty_Latency, seconds)
               ? static_cast<int>(
                     std::lround(std::clamp(seconds, 0.0, 60.0) * _sampleRate))
               : 0;
  }
  int latency() const override { return _active ? _latency : 0; }

  void silence() override {
    addMidi(PhAudioEventType::Silence, 0);
    AudioUnitReset(_unit, kAudioUnitScope_Global, 0);
  }

  void process(const PhAudioPluginBlock &block) override {
    _block = &block;
    for (const PhAudioPluginChange &change : block.changes)
      turn(change);
    if (block.notes)
      for (const PhAudioEvent &event : *block.notes) {
        if (event.type == PhAudioEventType::Silence)
          addMidi(event.type, event.offset);
        else if (uint8_t bytes[3]; phMidiOfEvent(event, bytes) > 0)
          addMidi(bytes, event.offset);
      }

    render(0, block.output, _shape.outputs, block.frames);
    // At the same time as the first, so that it is the same sound.
    float *const *to = block.output + _shape.outputs;
    for (size_t i = 0; i < _furtherBuses.size(); ++i) {
      const int channels = _shape.further[i].channels;
      if (to[0])
        render(_furtherBuses[i], to, channels, block.frames);
      to += channels;
    }
    _time += block.frames;
    _block = nullptr;
  }

private:
  void render(AudioUnitElement bus, float *const *to, int count, int frames) {
    const auto channels = static_cast<UInt32>(count);
    const auto size = static_cast<UInt32>(frames) * sizeof(float);
    _buffers->mNumberBuffers = channels;
    for (UInt32 c = 0; c < channels; ++c)
      _buffers->mBuffers[c] = {1, static_cast<UInt32>(size), to[c]};
    AudioUnitRenderActionFlags flags = 0;
    AudioTimeStamp time{};
    time.mSampleTime = _time;
    time.mFlags = kAudioTimeStampSampleTimeValid;
    const OSStatus status = AudioUnitRender(
        _unit, &flags, &time, bus, static_cast<UInt32>(frames), _buffers);
    for (UInt32 c = 0; c < channels; ++c) {
      const AudioBuffer &buffer = _buffers->mBuffers[c];
      if (status != noErr || !buffer.mData)
        std::fill_n(to[c], frames, 0.0f);
      else if (buffer.mData != to[c]) // it has a place of its own
        std::memcpy(to[c], buffer.mData, size);
    }
  }
  void addMidi(const uint8_t (&bytes)[3], int offset) {
    if (isInstrument(_type) || _type == kAudioUnitType_MusicEffect)
      MusicDeviceMIDIEvent(_unit, bytes[0], bytes[1], bytes[2],
                           static_cast<UInt32>(std::max(offset, 0)));
  }
  // On every channel.
  void addMidi(PhAudioEventType type, int offset) {
    PhAudioEvent event;
    event.type = type;
    for (int channel = 1; channel <= 16; ++channel) {
      event.channel = static_cast<int16_t>(channel);
      if (uint8_t bytes[3]; phMidiOfEvent(event, bytes) > 0)
        addMidi(bytes, offset);
    }
  }

public:
  // ── State ────────────────────────────────────────────────────────────────

  std::vector<uint8_t> state() const override {
    CFPropertyListRef list = nullptr;
    if (!get(kAudioUnitProperty_ClassInfo, list) || !list)
      return {};
    CFDataRef data = CFPropertyListCreateData(
        nullptr, list, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
    CFRelease(list);
    if (!data)
      return {};
    const UInt8 *bytes = CFDataGetBytePtr(data);
    std::vector<uint8_t> out(bytes, bytes + CFDataGetLength(data));
    CFRelease(data);
    return out;
  }
  bool setState(std::span<const uint8_t> state) override {
    CFDataRef data =
        CFDataCreate(nullptr, state.data(), static_cast<CFIndex>(state.size()));
    CFPropertyListRef list = CFPropertyListCreateWithData(
        nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
    CFRelease(data);
    const bool isOne = list && CFGetTypeID(list) == CFDictionaryGetTypeID() &&
                       set(kAudioUnitProperty_ClassInfo, list);
    if (list)
      CFRelease(list);
    if (isOne)
      _toldLost = true; // all of them are new to its window
    return isOne;
  }

  // ── Window ───────────────────────────────────────────────────────────────

  bool hasEditor() const override { return true; }
  bool openEditor(void *parent) override {
    if (_view)
      return false;
    auto view = std::make_unique<PhAudioUnitView>(_unit, parent);
    if (!view->isOpen())
      return false;
    _view = std::move(view);
    _viewSize = _view->size();
    return true;
  }
  void closeEditor() override { _view.reset(); }
  PhAudioPluginSize editorSize() const override {
    return _view ? _view->size() : PhAudioPluginSize{};
  }
  bool isEditorResizable() const override {
    return _view && _view->isResizable();
  }
  PhAudioPluginSize resizeEditor(PhAudioPluginSize size) override {
    if (isEditorResizable())
      _view->resize(size);
    return _viewSize = editorSize();
  }

  void idle() override {
    settle();
    if (_latencyChanged.exchange(false) && _active && latencyNow() != _latency)
      _host.restartNeeded();
    if (_listChanged.exchange(false)) {
      _host.parametersChanged();
      _host.stateChanged();
    }
    if (_view)
      if (const PhAudioPluginSize size = _view->size();
          size.width != _viewSize.width || size.height != _viewSize.height) {
        _viewSize = size; // it grew by itself
        _host.editorResized(size);
      }
  }
};

} // namespace

// ── The format ───────────────────────────────────────────────────────────────

std::vector<PhAudioPluginCandidate> PhAudioUnitFormat::candidates() const {
  std::vector<PhAudioPluginCandidate> found;
  AudioComponentDescription any{};
  for (AudioComponent at = nullptr;
       (at = AudioComponentFindNext(at, &any)) != nullptr;) {
    AudioComponentDescription unit{};
    if (AudioComponentGetDescription(at, &unit) != noErr ||
        !isWanted(unit.componentType) ||
        // One that starts only while the program goes on with other things.
        (unit.componentFlags & kAudioComponentFlag_RequiresAsyncInstantiation))
      continue;
    UInt32 version = 0;
    AudioComponentGetVersion(at, &version);
    found.push_back({pathOf(unit), std::format("{:x}", version)});
  }
  std::ranges::sort(found, {}, &PhAudioPluginCandidate::path);
  const auto again =
      std::ranges::unique(found, {}, &PhAudioPluginCandidate::path);
  found.erase(again.begin(), again.end());
  return found;
}

// From the system's list: none of its code runs.
std::vector<PhAudioPluginInfo>
PhAudioUnitFormat::look(const std::string &path) {
  const AudioComponent component = componentOf(path);
  if (!component)
    return {};
  AudioComponentDescription unit{};
  AudioComponentGetDescription(component, &unit);
  CFStringRef text = nullptr;
  AudioComponentCopyName(component, &text);
  const std::string whole = takeText(text); // "Maker: Name"
  UInt32 version = 0;
  AudioComponentGetVersion(component, &version);
  PhAudioPluginInfo info;
  info.id = path;
  const size_t between = whole.find(": ");
  info.name = between == std::string::npos ? whole : whole.substr(between + 2);
  if (between != std::string::npos)
    info.vendor = whole.substr(0, between);
  if (info.name.empty())
    info.name = path;
  info.version = std::format("{}.{}.{}", version >> 16, version >> 8 & 0xff,
                             version & 0xff);
  info.instrument = isInstrument(unit.componentType);
  return {info};
}

std::unique_ptr<PhAudioPlugin>
PhAudioUnitFormat::open(const PhAudioPluginInfo &info, PhAudioPluginHost &host,
                        std::string &why) {
  const AudioComponent component = componentOf(info.id);
  if (!component) {
    why = "macOS knows of no such unit";
    return nullptr;
  }
  auto plugin = std::make_unique<AudioUnitPlugin>(host);
  if (!plugin->open(component, why))
    return nullptr;
  return plugin;
}
