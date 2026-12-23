// A VST3 file with two plugins in it, for PhantomVST3Test: an effect of two
// halves and an instrument that is one object. They do little, and count what a
// host must not do.

#include "PhVst3Host.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string>

#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/gui/iplugview.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstmidicontrollers.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
#include <pluginterfaces/vst/ivstunits.h>

using namespace vst3;

namespace {

int g_files = 0;   // entered, not left
int g_faults = 0;  // what the host did wrong
int g_objects = 0; // that are still held

const TUID kGainId = INLINE_UID(0x01020304, 0x05060708, 0x090A0B0C, 0x0D0E0F10);
const TUID kKnobsId = INLINE_UID(0x11, 0x12, 0x13, 0x14);
const TUID kSynthId = INLINE_UID(0x21, 0x22, 0x23, 0x24);

enum : Vst::ParamID {
  kGain = 7,
  kMode = 9,
  kHidden = 11,
  kLevel = 13,
  kBend = 50,
  kProgram = 51,
  kVolume = 100
};

void expect(bool right) {
  if (!right)
    ++g_faults;
}

void write(Vst::String128 to, const char *from) {
  size_t i = 0;
  for (; from[i] && i < 127; ++i)
    to[i] = static_cast<char16_t>(from[i]);
  to[i] = 0;
}

void describe(Vst::ParameterInfo &info, Vst::ParamID id, const char *title,
              int32 flags, int32 steps = 0) {
  info = {};
  info.id = id;
  write(info.title, title);
  info.stepCount = steps;
  info.flags = flags;
}

tresult save(IBStream *stream, double value) {
  return stream->write(&value, sizeof(value), nullptr);
}
tresult load(IBStream *stream, double &value) {
  double read = 0.0;
  int32 size = 0;
  stream->read(&read, sizeof(read), &size);
  if (size != sizeof(read))
    return kResultFalse;
  value = read;
  return kResultOk;
}

// What both have of a half that sounds.
template <typename... I>
class Sounding : public PhCounted<Vst::IComponent, Vst::IAudioProcessor, I...> {
protected:
  bool begun = false;
  bool ready = false;
  bool active = false;
  bool processing = false;
  int32 most = 0;

  template <typename Do> void forEachPoint(Vst::ProcessData &data, Do &&act) {
    if (!data.inputParameterChanges)
      return;
    for (int32 i = 0; i < data.inputParameterChanges->getParameterCount();
         ++i) {
      auto *queue = data.inputParameterChanges->getParameterData(i);
      int32 before = 0;
      for (int32 p = 0; p < queue->getPointCount(); ++p) {
        int32 offset = 0;
        Vst::ParamValue value = 0.0;
        expect(queue->getPoint(p, offset, value) == kResultOk);
        expect(offset >= before && value >= 0.0 && value <= 1.0);
        before = offset;
        act(queue->getParameterId(), value);
      }
    }
  }
  void check(const Vst::ProcessData &data) const {
    expect(active && processing && data.numSamples <= most);
  }

public:
  Sounding() { ++g_objects; }
  ~Sounding() override {
    expect(!begun && !active);
    --g_objects;
  }
  tresult PLUGIN_API initialize(FUnknown *context) override {
    Vst::IHostApplication *host = nullptr;
    expect(!begun && context->queryInterface(
                         Vst::IHostApplication::iid.toTUID(),
                         reinterpret_cast<void **>(&host)) == kResultOk);
    begun = true;
    return kResultOk;
  }
  tresult PLUGIN_API terminate() override {
    expect(begun && !active);
    begun = false;
    return kResultOk;
  }
  tresult PLUGIN_API setIoMode(Vst::IoMode) override { return kNotImplemented; }
  tresult PLUGIN_API getRoutingInfo(Vst::RoutingInfo &,
                                    Vst::RoutingInfo &) override {
    return kNotImplemented;
  }
  tresult PLUGIN_API setActive(TBool state) override {
    expect(ready && (state != 0) != active && !processing);
    active = state != 0;
    return kResultOk;
  }
  tresult PLUGIN_API setBusArrangements(Vst::SpeakerArrangement *, int32,
                                        Vst::SpeakerArrangement *,
                                        int32) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getBusArrangement(Vst::BusDirection, int32,
                                       Vst::SpeakerArrangement &) override {
    return kResultFalse;
  }
  tresult PLUGIN_API canProcessSampleSize(int32 size) override {
    return size == Vst::kSample32 ? kResultTrue : kResultFalse;
  }
  uint32 PLUGIN_API getLatencySamples() override { return 64; }
  uint32 PLUGIN_API getTailSamples() override { return 0; }
  tresult PLUGIN_API setupProcessing(Vst::ProcessSetup &setup) override {
    expect(begun && !active && setup.sampleRate > 0.0);
    most = setup.maxSamplesPerBlock;
    ready = true;
    return kResultOk;
  }
  tresult PLUGIN_API setProcessing(TBool state) override {
    expect(active && (state != 0) != processing);
    processing = state != 0;
    return kNotImplemented; // as many do
  }
};

class Gain final : public Sounding<Vst::IConnectionPoint> {
private:
  FUnknown *_context = nullptr;
  Vst::IConnectionPoint *_other = nullptr;
  double _gain = 0.5; // twice that
  double _said = -1.0;
  int _mode = 0;
  std::set<int32> _on; // buses

public:
  tresult PLUGIN_API initialize(FUnknown *context) override {
    _context = context;
    return Sounding::initialize(context);
  }
  tresult PLUGIN_API getControllerClassId(TUID id) override {
    std::memcpy(id, kKnobsId, sizeof(TUID));
    return kResultOk;
  }
  int32 PLUGIN_API getBusCount(Vst::MediaType type,
                               Vst::BusDirection direction) override {
    return type != Vst::kAudio ? 0 : direction == Vst::kInput ? 3 : 2;
  }
  tresult PLUGIN_API getBusInfo(Vst::MediaType type,
                                Vst::BusDirection direction, int32 index,
                                Vst::BusInfo &bus) override {
    bus = {};
    bus.mediaType = type;
    bus.direction = direction;
    bus.channelCount = direction == Vst::kInput && index == 1 ? 1 : 2;
    bus.busType = index == 0 ? Vst::kMain : Vst::kAux;
    if (direction == Vst::kOutput && index == 1)
      std::copy_n(u"Direct", 7, bus.name);
    if (direction == Vst::kInput && index == 2)
      std::copy_n(u"Extra", 6, bus.name);
    return kResultOk;
  }
  tresult PLUGIN_API activateBus(Vst::MediaType type,
                                 Vst::BusDirection direction, int32 index,
                                 TBool state) override {
    expect(type == Vst::kAudio && !active);
    if (state)
      _on.insert(direction * 3 + index);
    else
      _on.erase(direction * 3 + index);
    return kResultOk;
  }
  tresult PLUGIN_API setActive(TBool state) override {
    if (state) {
      expect(_on == std::set<int32>{0, 1, 2, 3, 4});
      // A word to the other half.
      Vst::IHostApplication *host = nullptr;
      _context->queryInterface(Vst::IHostApplication::iid.toTUID(),
                               reinterpret_cast<void **>(&host));
      TUID id;
      Vst::IMessage::iid.toTUID(id);
      Vst::IMessage *message = nullptr;
      expect(host->createInstance(
                 id, id, reinterpret_cast<void **>(&message)) == kResultOk);
      message->setMessageID("active");
      message->getAttributes()->setInt("most", most);
      message->getAttributes()->setString("text", u"on");
      message->getAttributes()->setBinary("bytes", "abc", 3);
      expect(_other != nullptr);
      if (_other)
        _other->notify(message);
      message->release();
    }
    return Sounding::setActive(state);
  }
  tresult PLUGIN_API setState(IBStream *state) override {
    return load(state, _gain);
  }
  tresult PLUGIN_API getState(IBStream *state) override {
    return save(state, _gain);
  }
  tresult PLUGIN_API connect(Vst::IConnectionPoint *other) override {
    _other = other;
    return kResultOk;
  }
  tresult PLUGIN_API disconnect(Vst::IConnectionPoint *other) override {
    expect(other == _other);
    _other = nullptr;
    return kResultOk;
  }
  tresult PLUGIN_API notify(Vst::IMessage *) override { return kResultOk; }

  tresult PLUGIN_API process(Vst::ProcessData &data) override {
    check(data);
    forEachPoint(data, [&](Vst::ParamID id, double value) {
      if (id == kGain)
        _gain = value;
      else if (id == kMode)
        _mode = static_cast<int>(std::lround(value * 3.0));
    });
    if (_mode == 1) { // turns its own knob
      _mode = 0;
      _gain = 0.25;
      int32 index = 0;
      data.outputParameterChanges->addParameterData(kGain, index)
          ->addPoint(0, _gain, index);
    }
    if (_gain != _said) { // the meter
      _said = _gain;
      int32 index = 0;
      data.outputParameterChanges->addParameterData(kLevel, index)
          ->addPoint(0, _gain, index);
    }
    if (data.numSamples == 0)
      return kResultOk;
    expect(data.numInputs == 3 && data.numOutputs == 2);
    for (int32 f = 0; f < data.numSamples; ++f)
      for (int c = 0; c < 2; ++c) {
        data.outputs[0].channelBuffers32[c][f] =
            data.inputs[0].channelBuffers32[c][f] *
                static_cast<float>(_gain * 2.0) +
            data.inputs[1].channelBuffers32[0][f] +
            data.inputs[2].channelBuffers32[c][f] * 10.0f;
        data.outputs[1].channelBuffers32[c][f] = 100.0f;
      }
    return kResultOk;
  }
};

class View final : public PhCounted<IPlugView> {
private:
  Vst::IComponentHandler *_handler;
  IPlugFrame *_frame = nullptr;
  ViewRect _size{0, 0, 300, 200};
  bool _attached = false;

public:
  explicit View(Vst::IComponentHandler *handler) : _handler(handler) {
    ++g_objects;
  }
  ~View() override {
    expect(!_attached && !_frame);
    --g_objects;
  }
  tresult PLUGIN_API isPlatformTypeSupported(FIDString) override {
    return kResultTrue;
  }
  // The knob is turned as soon as it is seen, and the window grows.
  tresult PLUGIN_API attached(void *parent, FIDString) override {
    if (!parent)
      return kResultFalse;
    expect(_frame != nullptr);
    _attached = true;
    _handler->beginEdit(kGain);
    _handler->performEdit(kGain, 0.75);
    _handler->endEdit(kGain);
    ViewRect size{0, 0, 400, 300};
    expect(_frame->resizeView(this, &size) == kResultTrue);
    expect(_size.getWidth() == 400);
    return kResultOk;
  }
  tresult PLUGIN_API removed() override {
    expect(_attached);
    _attached = false;
    return kResultOk;
  }
  tresult PLUGIN_API onWheel(float) override { return kResultFalse; }
  tresult PLUGIN_API onKeyDown(char16, int16, int16) override {
    return kResultFalse;
  }
  tresult PLUGIN_API onKeyUp(char16, int16, int16) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getSize(ViewRect *size) override {
    *size = _size;
    return kResultOk;
  }
  tresult PLUGIN_API onSize(ViewRect *size) override {
    _size = *size;
    return kResultOk;
  }
  tresult PLUGIN_API onFocus(TBool) override { return kResultOk; }
  tresult PLUGIN_API setFrame(IPlugFrame *frame) override {
    _frame = frame;
    return kResultOk;
  }
  tresult PLUGIN_API canResize() override { return kResultTrue; }
  tresult PLUGIN_API checkSizeConstraint(ViewRect *rect) override {
    // As high as it is wide, from 200.
    rect->right = rect->left + std::max(rect->getWidth(), 200);
    rect->bottom = rect->top + rect->getWidth();
    return kResultTrue;
  }
};

class Knobs final : public PhCounted<Vst::IEditController, Vst::IMidiMapping,
                                     Vst::IUnitInfo, Vst::IConnectionPoint> {
private:
  Vst::IComponentHandler *_handler = nullptr;
  bool _begun = false;
  double _gain = 0.5;
  double _mode = 0.0;
  double _level = 0.0;
  double _own = 0.0; // saved by this half alone

public:
  Knobs() { ++g_objects; }
  ~Knobs() override {
    expect(!_begun && !_handler);
    --g_objects;
  }
  tresult PLUGIN_API initialize(FUnknown *) override {
    expect(!_begun);
    _begun = true;
    return kResultOk;
  }
  tresult PLUGIN_API terminate() override {
    _begun = false;
    return kResultOk;
  }
  tresult PLUGIN_API setComponentState(IBStream *state) override {
    return load(state, _gain);
  }
  tresult PLUGIN_API setState(IBStream *state) override {
    return load(state, _own);
  }
  tresult PLUGIN_API getState(IBStream *state) override {
    return save(state, _own);
  }
  int32 PLUGIN_API getParameterCount() override { return 5; }
  tresult PLUGIN_API getParameterInfo(int32 index,
                                      Vst::ParameterInfo &info) override {
    using P = Vst::ParameterInfo;
    switch (index) {
    case 0:
      describe(info, kGain, "Gain", P::kCanAutomate);
      write(info.units, "%");
      info.defaultNormalizedValue = 0.5;
      info.unitId = 2;
      return kResultOk;
    case 1:
      describe(info, kMode, "Mode", P::kCanAutomate, 3);
      return kResultOk;
    case 2:
      describe(info, kHidden, "Hidden", P::kIsHidden);
      return kResultOk;
    case 3:
      describe(info, kLevel, "Level", P::kIsReadOnly);
      return kResultOk;
    case 4:
      describe(info, kVolume, "MIDI CC 7", P::kNoFlags);
      return kResultOk;
    default:
      return kResultFalse;
    }
  }
  tresult PLUGIN_API getParamStringByValue(Vst::ParamID id,
                                           Vst::ParamValue value,
                                           Vst::String128 text) override {
    if (id != kGain)
      return kResultFalse;
    write(text, std::to_string(std::lround(value * 200.0)).c_str());
    return kResultOk;
  }
  tresult PLUGIN_API getParamValueByString(Vst::ParamID, Vst::TChar *,
                                           Vst::ParamValue &) override {
    return kNotImplemented;
  }
  Vst::ParamValue PLUGIN_API
  normalizedParamToPlain(Vst::ParamID, Vst::ParamValue value) override {
    return value;
  }
  Vst::ParamValue PLUGIN_API
  plainParamToNormalized(Vst::ParamID, Vst::ParamValue value) override {
    return value;
  }
  Vst::ParamValue PLUGIN_API getParamNormalized(Vst::ParamID id) override {
    return id == kGain    ? _gain
           : id == kMode  ? _mode
           : id == kLevel ? _level
                          : 0.0;
  }
  tresult PLUGIN_API setParamNormalized(Vst::ParamID id,
                                        Vst::ParamValue value) override {
    (id == kGain    ? _gain
     : id == kMode  ? _mode
     : id == kLevel ? _level
                    : _own) = value;
    return kResultOk;
  }
  tresult PLUGIN_API
  setComponentHandler(Vst::IComponentHandler *handler) override {
    _handler = handler;
    return kResultOk;
  }
  IPlugView *PLUGIN_API createView(FIDString name) override {
    return std::strcmp(name, Vst::ViewType::kEditor) == 0 ? new View(_handler)
                                                          : nullptr;
  }
  tresult PLUGIN_API getMidiControllerAssignment(int32, int16,
                                                 Vst::CtrlNumber control,
                                                 Vst::ParamID &id) override {
    if (control != Vst::kCtrlVolume)
      return kResultFalse;
    id = kVolume;
    return kResultTrue;
  }
  int32 PLUGIN_API getUnitCount() override { return 3; }
  tresult PLUGIN_API getUnitInfo(int32 index, Vst::UnitInfo &info) override {
    info = {};
    info.id = index;
    info.parentUnitId = index - 1;
    write(info.name, index == 0 ? "Root" : index == 1 ? "Main" : "Amp");
    return kResultOk;
  }
  int32 PLUGIN_API getProgramListCount() override { return 0; }
  tresult PLUGIN_API getProgramListInfo(int32,
                                        Vst::ProgramListInfo &) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getProgramName(Vst::ProgramListID, int32,
                                    Vst::String128) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getProgramInfo(Vst::ProgramListID, int32, Vst::CString,
                                    Vst::String128) override {
    return kResultFalse;
  }
  tresult PLUGIN_API hasProgramPitchNames(Vst::ProgramListID, int32) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getProgramPitchName(Vst::ProgramListID, int32, int16,
                                         Vst::String128) override {
    return kResultFalse;
  }
  Vst::UnitID PLUGIN_API getSelectedUnit() override { return 0; }
  tresult PLUGIN_API selectUnit(Vst::UnitID) override { return kResultFalse; }
  tresult PLUGIN_API getUnitByBus(Vst::MediaType, Vst::BusDirection, int32,
                                  int32, Vst::UnitID &) override {
    return kResultFalse;
  }
  tresult PLUGIN_API setUnitProgramData(int32, int32, IBStream *) override {
    return kResultFalse;
  }
  tresult PLUGIN_API connect(Vst::IConnectionPoint *) override {
    return kResultOk;
  }
  tresult PLUGIN_API disconnect(Vst::IConnectionPoint *) override {
    return kResultOk;
  }
  tresult PLUGIN_API notify(Vst::IMessage *message) override {
    int64 most = 0;
    char16_t text[8] = {};
    const void *bytes = nullptr;
    uint32 size = 0;
    auto *values = message->getAttributes();
    expect(std::strcmp(message->getMessageID(), "active") == 0);
    expect(values->getInt("most", most) == kResultOk && most > 0);
    expect(values->getInt("text", most) != kResultOk);
    expect(values->getString("text", text, sizeof(text)) == kResultOk &&
           text[1] == u'n');
    expect(values->getBinary("bytes", bytes, size) == kResultOk && size == 3);
    _handler->restartComponent(Vst::kLatencyChanged | Vst::kParamValuesChanged);
    return kResultOk;
  }
};

class Synth final : public Sounding<Vst::IEditController, Vst::IMidiMapping> {
private:
  std::set<int32> _notes;
  double _bend = 0.5;
  double _pressure = 0.0;
  double _program = 0.0;

public:
  tresult PLUGIN_API getControllerClassId(TUID) override {
    return kResultFalse;
  }
  int32 PLUGIN_API getBusCount(Vst::MediaType type,
                               Vst::BusDirection direction) override {
    return type == Vst::kEvent || direction == Vst::kOutput ? 1 : 0;
  }
  tresult PLUGIN_API getBusInfo(Vst::MediaType type,
                                Vst::BusDirection direction, int32,
                                Vst::BusInfo &bus) override {
    bus = {};
    bus.mediaType = type;
    bus.direction = direction;
    bus.channelCount = type == Vst::kEvent ? 16 : 2;
    return kResultOk;
  }
  tresult PLUGIN_API activateBus(Vst::MediaType, Vst::BusDirection, int32,
                                 TBool) override {
    return kResultOk;
  }
  // One function for the two halves.
  tresult PLUGIN_API setState(IBStream *state) override {
    return load(state, _program);
  }
  tresult PLUGIN_API getState(IBStream *state) override {
    return save(state, _program);
  }
  tresult PLUGIN_API setComponentState(IBStream *) override {
    expect(false);
    return kNotImplemented;
  }
  int32 PLUGIN_API getParameterCount() override { return 2; }
  tresult PLUGIN_API getParameterInfo(int32 index,
                                      Vst::ParameterInfo &info) override {
    using P = Vst::ParameterInfo;
    if (index == 0)
      describe(info, kBend, "Bend", P::kIsHidden);
    else
      describe(info, kProgram, "Program", P::kIsProgramChange | P::kIsList,
               127);
    return kResultOk;
  }
  tresult PLUGIN_API getParamStringByValue(Vst::ParamID, Vst::ParamValue,
                                           Vst::String128) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getParamValueByString(Vst::ParamID, Vst::TChar *,
                                           Vst::ParamValue &) override {
    return kResultFalse;
  }
  Vst::ParamValue PLUGIN_API
  normalizedParamToPlain(Vst::ParamID, Vst::ParamValue value) override {
    return value;
  }
  Vst::ParamValue PLUGIN_API
  plainParamToNormalized(Vst::ParamID, Vst::ParamValue value) override {
    return value;
  }
  Vst::ParamValue PLUGIN_API getParamNormalized(Vst::ParamID id) override {
    return id == kBend ? _bend : _program;
  }
  tresult PLUGIN_API setParamNormalized(Vst::ParamID,
                                        Vst::ParamValue) override {
    return kResultOk;
  }
  tresult PLUGIN_API setComponentHandler(Vst::IComponentHandler *) override {
    return kResultOk;
  }
  IPlugView *PLUGIN_API createView(FIDString) override { return nullptr; }
  tresult PLUGIN_API getMidiControllerAssignment(int32, int16,
                                                 Vst::CtrlNumber control,
                                                 Vst::ParamID &id) override {
    if (control != Vst::kPitchBend)
      return kResultFalse;
    id = kBend;
    return kResultTrue;
  }

  tresult PLUGIN_API process(Vst::ProcessData &data) override {
    check(data);
    forEachPoint(data, [&](Vst::ParamID id, double value) {
      if (id == kBend)
        _bend = value;
      else if (id == kProgram)
        _program = value;
    });
    int32 at = 0;
    int32 before = 0;
    for (int32 f = 0; f < data.numSamples; ++f) {
      Vst::Event event{};
      for (; at < data.inputEvents->getEventCount(); ++at) {
        data.inputEvents->getEvent(at, event);
        expect(event.sampleOffset >= before);
        before = event.sampleOffset;
        if (event.sampleOffset > f)
          break;
        if (event.type == Vst::Event::kNoteOnEvent)
          _notes.insert(event.noteOn.noteId);
        else if (event.type == Vst::Event::kNoteOffEvent)
          expect(_notes.erase(event.noteOff.noteId) == 1);
        else if (event.type == Vst::Event::kPolyPressureEvent)
          _pressure = event.polyPressure.pressure;
        data.outputEvents->addEvent(event); // it plays what it hears
      }
      for (int c = 0; c < 2; ++c)
        data.outputs[0].channelBuffers32[c][f] = static_cast<float>(
            static_cast<double>(_notes.size()) + (_bend - 0.5) * 2.0 +
            _pressure + std::round(_program * 127.0));
    }
    return kResultOk;
  }
};

class Factory final : public PhOwned<IPluginFactory2> {
private:
  struct Class {
    const TUID &id;
    const char *category;
    const char *name;
    const char *kind;
    const char *vendor;
  };
  static constexpr int kCount = 3;
  const Class _classes[kCount] = {
      {kGainId, kVstAudioEffectClass, "Gain", "Fx|Dynamics", "Somebody"},
      {kKnobsId, kVstComponentControllerClass, "Gain Knobs", "", ""},
      {kSynthId, kVstAudioEffectClass, "Synth", "Instrument|Synth", ""}};

public:
  tresult PLUGIN_API queryInterface(const TUID iid, void **found) override {
    if (FUnknownPrivate::iidEqual(iid, IPluginFactory::iid.toTUID())) {
      *found = static_cast<IPluginFactory *>(this);
      return kResultOk;
    }
    return PhOwned::queryInterface(iid, found);
  }
  tresult PLUGIN_API getFactoryInfo(PFactoryInfo *info) override {
    *info = PFactoryInfo("Test", "", "", 0);
    return kResultOk;
  }
  int32 PLUGIN_API countClasses() override { return kCount; }
  tresult PLUGIN_API getClassInfo(int32 index, PClassInfo *info) override {
    const Class &each = _classes[index];
    *info = PClassInfo(each.id, PClassInfo::kManyInstances, each.category,
                       each.name);
    return kResultOk;
  }
  tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2 *info) override {
    const Class &each = _classes[index];
    *info = PClassInfo2(each.id, PClassInfo::kManyInstances, each.category,
                        each.name, 0, each.kind, each.vendor, "1.2", "");
    return kResultOk;
  }
  tresult PLUGIN_API createInstance(FIDString id, FIDString iid,
                                    void **made) override {
    const auto give = [&](auto *object) {
      const tresult result = object->queryInterface(iid, made);
      object->release();
      return result;
    };
    if (FUnknownPrivate::iidEqual(id, kGainId))
      return give(new Gain());
    if (FUnknownPrivate::iidEqual(id, kKnobsId))
      return give(new Knobs());
    if (FUnknownPrivate::iidEqual(id, kSynthId))
      return give(new Synth());
    *made = nullptr;
    return kNoInterface;
  }
};

bool enter() {
  ++g_files;
  return true;
}
bool leave() {
  --g_files;
  expect(g_objects == 0);
  return true;
}

} // namespace

extern "C" {

SMTG_EXPORT_SYMBOL int phTestFaults() { return g_faults; }
SMTG_EXPORT_SYMBOL int phTestFiles() { return g_files; }

#if defined(_WIN32)
SMTG_EXPORT_SYMBOL bool PLUGIN_API InitDll() { return enter(); }
SMTG_EXPORT_SYMBOL bool PLUGIN_API ExitDll() { return leave(); }
#elif defined(__APPLE__)
SMTG_EXPORT_SYMBOL bool bundleEntry(void *bundle) {
  expect(bundle != nullptr);
  return enter();
}
SMTG_EXPORT_SYMBOL bool bundleExit() { return leave(); }
#else
SMTG_EXPORT_SYMBOL bool ModuleEntry(void *module) {
  expect(module != nullptr);
  return enter();
}
SMTG_EXPORT_SYMBOL bool ModuleExit() { return leave(); }
#endif

SMTG_EXPORT_SYMBOL IPluginFactory *PLUGIN_API GetPluginFactory() {
  static Factory factory;
  return &factory;
}
}
