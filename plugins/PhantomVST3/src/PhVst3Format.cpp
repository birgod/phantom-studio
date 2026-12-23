#include "PhVst3Format.hpp"

#include <audio/plugin/PhAudioPluginMidi.hpp>
#include <audio/plugin/PhAudioPluginModule.hpp>
#include <core/PhLog.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>
#include "PhVst3Host.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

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

const FIDString kWindowType =
#if defined(_WIN32)
    kPlatformTypeHWND;
#elif defined(__APPLE__)
    kPlatformTypeNSView;
#else
    kPlatformTypeX11EmbedWindowID;
#endif

// `from` as another interface it has, held. Null when it has not.
template <typename T> IPtr<T> as(FUnknown *from) {
  void *found = nullptr;
  if (!from || from->queryInterface(T::iid.toTUID(), &found) != kResultOk)
    return {};
  return IPtr<T>(static_cast<T *>(found), false);
}

template <size_t N> std::string textOf(const char (&text)[N]) {
  return std::string(text, strnlen(text, N));
}

bool isDone(tresult result) {
  return result == kResultOk || result == kNotImplemented;
}

// What is to be loaded of a plugin: on macOS the bundle, elsewhere a file in
// it, or the file it is itself.
std::string codeOf(const std::string &path) {
#ifndef __APPLE__
  namespace fs = std::filesystem;
  const fs::path bundle = PhFilePath::fromUtf8(path);
  std::error_code error;
  if (fs::is_directory(bundle, error)) {
#if defined(_WIN32)
    constexpr const char *kFolder =
#if defined(_M_ARM64)
        "arm64-win";
#else
        "x86_64-win";
#endif
    constexpr const char *kExtension = ".vst3";
#else
    constexpr const char *kFolder =
#if defined(__aarch64__)
        "aarch64-linux";
#else
        "x86_64-linux";
#endif
    constexpr const char *kExtension = ".so";
#endif
    fs::path file = bundle / "Contents" / kFolder / bundle.stem();
    file += kExtension;
    return PhFilePath::toUtf8(file);
  }
#endif
  return path;
}

// A file's code, told that it begins and, once the last plugin of it is gone,
// that it ends.
class Vst3File {
private:
  std::shared_ptr<PhAudioPluginModule> _module;
  bool _begun = false;
  IPtr<IPluginFactory> _factory;

  Vst3File() = default;

  template <typename T> T function(const char *name) const {
    return reinterpret_cast<T>(_module->symbol(name));
  }

  bool begin() {
#if defined(_WIN32)
    const auto enter = function<bool(PLUGIN_API *)()>("InitDll");
    return !enter || enter();
#elif defined(__APPLE__)
    const auto enter = function<bool (*)(void *)>("bundleEntry");
    return enter && enter(_module->bundle());
#else
    const auto enter = function<bool (*)(void *)>("ModuleEntry");
    return enter && enter(_module->handle());
#endif
  }
  void end() {
#if defined(_WIN32)
    if (const auto leave = function<bool(PLUGIN_API *)()>("ExitDll"))
#elif defined(__APPLE__)
    if (const auto leave = function<bool (*)()>("bundleExit"))
#else
    if (const auto leave = function<bool (*)()>("ModuleExit"))
#endif
      leave();
  }

public:
  ~Vst3File() {
    _factory = nullptr;
    if (_begun)
      end();
  }
  Vst3File(const Vst3File &) = delete;
  Vst3File &operator=(const Vst3File &) = delete;

  static std::shared_ptr<Vst3File> open(const std::string &path,
                                        std::string &why) {
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<Vst3File>> files;
    std::lock_guard lock(mutex);
    if (auto held = files[path].lock())
      return held;
    std::shared_ptr<Vst3File> file(new Vst3File());
    file->_module = PhAudioPluginModule::load(codeOf(path), why);
    if (!file->_module)
      return nullptr;
    if (!(file->_begun = file->begin())) {
      why = "it did not start";
      return nullptr;
    }
    const auto factory =
        file->function<IPluginFactory *(PLUGIN_API *)()>("GetPluginFactory");
    if (factory)
      file->_factory = IPtr<IPluginFactory>(factory(), false);
    if (!file->_factory) {
      why = "it is no VST3 plugin";
      return nullptr;
    }
    if (const auto third = as<IPluginFactory3>(file->_factory))
      third->setHostContext(&PhApplication::instance());
    files[path] = file;
    return file;
  }

  IPluginFactory *factory() const { return _factory; }

  template <typename T> IPtr<T> create(const TUID id) const {
    void *made = nullptr;
    if (_factory->createInstance(id, T::iid.toTUID(), &made) != kResultOk)
      return {};
    return IPtr<T>(static_cast<T *>(made), false);
  }
};

} // namespace

// ── A plugin ─────────────────────────────────────────────────────────────────

namespace {

/**
 * A VST3 plugin is two: one that makes the sound and one with the knobs and the
 * window, which only know of each other what the host carries across. What a
 * block turns is told to the other half in settle(), and what the window turns
 * goes along with the next block.
 */
class Vst3Plugin final
    : public PhAudioPlugin,
      private PhOwned<Vst::IComponentHandler, Vst::IComponentHandler2>,
      private PhOwned<IPlugFrame> {
private:
  using Handler = PhOwned<Vst::IComponentHandler, Vst::IComponentHandler2>;
  using Frame = PhOwned<IPlugFrame>;

  std::shared_ptr<Vst3File> _file;
  PhAudioPluginHost &_host;
  std::thread::id _mainThread = std::this_thread::get_id();

  IPtr<Vst::IComponent> _component;
  IPtr<Vst::IAudioProcessor> _processor;
  IPtr<Vst::IEditController> _controller;
  bool _separate = false; // the two halves are two objects
  bool _begun = false;    // and each was initialized
  bool _controllerBegun = false;
  IPtr<IPlugView> _view;
  mutable std::optional<bool> _hasView;

  struct Bus {
    std::vector<float *> channels;
    std::string name;
    int first = 0; // of all channels, bus after bus
    bool isAux = false;
  };
  std::vector<Bus> _inputs;
  std::vector<Bus> _outputs;
  std::vector<Vst::AudioBusBuffers> _in;
  std::vector<Vst::AudioBusBuffers> _out;
  std::vector<float> _nothing; // for the channels nobody wants
  int _mainInput = -1;
  int _sidechain = -1;
  int _mainOutput = -1;
  bool _hearsNotes = false;

  bool _active = false;
  int _framesMost = 0;
  int _sampleRate = 48000;
  uint32 _latency = 0; // as it was when it started

  // MIDI's controllers are parameters here, by channel.
  static constexpr size_t kControls = Vst::kCountCtrlNumber;
  std::array<std::array<Vst::ParamID, kControls>, 16> _controls;
  Vst::ParamID _program = Vst::kNoParamId;
  int _programs = 0; // steps of it

  // Audio thread.
  PhChanges _changes;
  PhChanges _moved;
  PhEvents _events;
  PhEvents _said;
  PhAudioPluginPlayed _played;
  struct On {
    int16 channel = 0;
    int16 pitch = 0;
    int32 id = 0;
  };
  std::array<On, 256> _on;
  size_t _onCount = 0;
  bool _hush = false;

  // From the audio thread to the half with the knobs.
  static constexpr uint32_t kRoom = 2048;
  mutable std::array<PhAudioPluginChange, kRoom> _told;
  mutable std::atomic<uint32_t> _toldWritten{0};
  mutable std::atomic<uint32_t> _toldRead{0};
  mutable std::atomic<bool> _toldLost{false};

  // What was turned in the window, from any thread, for either thread. The
  // audio thread never waits for it.
  mutable std::mutex _mutex;
  std::vector<PhAudioPluginChange> _edits; // for the next block
  std::vector<PhAudioPluginChange> _news;  // for the host
  std::atomic<bool> _hasEdits{false};

  std::atomic<int32> _restarts{0};
  std::atomic<bool> _dirty{false};

  bool isMain() const { return std::this_thread::get_id() == _mainThread; }

  // ── What the plugin says ─────────────────────────────────────────────────

  tresult PLUGIN_API beginEdit(Vst::ParamID) override { return kResultOk; }
  tresult PLUGIN_API endEdit(Vst::ParamID) override { return kResultOk; }
  tresult PLUGIN_API performEdit(Vst::ParamID id,
                                 Vst::ParamValue value) override {
    {
      std::lock_guard lock(_mutex);
      _edits.push_back({id, value});
      _news.push_back({id, value});
      _hasEdits = true;
    }
    if (isMain())
      tellNews();
    return kResultOk;
  }
  tresult PLUGIN_API restartComponent(int32 flags) override {
    _restarts |= flags;
    return kResultOk;
  }
  tresult PLUGIN_API setDirty(TBool state) override {
    if (state)
      _dirty = true;
    return kResultOk;
  }
  tresult PLUGIN_API requestOpenEditor(FIDString) override {
    return kResultFalse;
  }
  tresult PLUGIN_API startGroupEdit() override { return kResultOk; }
  tresult PLUGIN_API finishGroupEdit() override { return kResultOk; }

  tresult PLUGIN_API resizeView(IPlugView *view, ViewRect *size) override {
    if (!view || !size || !isMain())
      return kInvalidArgument;
    ViewRect to = *size;
    _host.editorResized({to.getWidth(), to.getHeight()});
    return view->onSize(&to);
  }

  void tellNews() {
    std::vector<PhAudioPluginChange> news;
    {
      std::lock_guard lock(_mutex);
      news.swap(_news);
    }
    for (const PhAudioPluginChange &each : news)
      _host.parameterMoved(each.id, each.value);
  }

  // The half with the knobs hears what the other did. Main thread.
  void settle() const {
    if (!_controller)
      return;
    uint32_t at = _toldRead.load(std::memory_order_relaxed);
    const uint32_t end = _toldWritten.load(std::memory_order_acquire);
    for (; at != end; ++at) {
      const PhAudioPluginChange change = _told[at % kRoom];
      _controller->setParamNormalized(change.id, change.value);
      _toldRead.store(at + 1, std::memory_order_release);
    }
    if (_toldLost.exchange(false))
      share();
  }
  void tell(uint32_t id, double value) {
    const uint32_t at = _toldWritten.load(std::memory_order_relaxed);
    if (at - _toldRead.load(std::memory_order_acquire) >= kRoom) {
      _toldLost = true;
      return;
    }
    _told[at % kRoom] = {id, value};
    _toldWritten.store(at + 1, std::memory_order_release);
  }

  // The state of the one half, given to the other.
  void share() const {
    if (!_separate)
      return;
    IPtr<PhStream> stream(new PhStream(), false);
    if (_component->getState(stream) != kResultOk)
      return;
    stream->seek(0, IBStream::kIBSeekSet, nullptr);
    _controller->setComponentState(stream);
  }

  // ── Setting up ───────────────────────────────────────────────────────────

  std::vector<Bus> busesOf(Vst::BusDirection direction) const {
    std::vector<Bus> buses;
    const int32 count = _component->getBusCount(Vst::kAudio, direction);
    for (int32 i = 0; i < count; ++i) {
      Vst::BusInfo info{};
      Bus bus;
      if (!buses.empty())
        bus.first =
            buses.back().first + static_cast<int>(buses.back().channels.size());
      if (_component->getBusInfo(Vst::kAudio, direction, i, info) ==
          kResultOk) {
        bus.channels.resize(
            static_cast<size_t>(std::clamp(info.channelCount, 0, 64)));
        bus.name = phTextOf(info.name, 128);
        bus.isAux = info.busType == Vst::kAux;
      }
      buses.push_back(std::move(bus));
    }
    return buses;
  }

  void readBuses() {
    _inputs = busesOf(Vst::kInput);
    _outputs = busesOf(Vst::kOutput);
    // The main ones come first.
    _mainInput = !_inputs.empty() && !_inputs[0].isAux ? 0 : -1;
    _mainOutput = _outputs.empty() ? -1 : 0;
    const int second = _mainInput + 1;
    _sidechain = second < static_cast<int>(_inputs.size()) ? second : -1;
    _in.assign(_inputs.size(), {});
    _out.assign(_outputs.size(), {});
    _hearsNotes = _component->getBusCount(Vst::kEvent, Vst::kInput) > 0;
  }

  void activateBuses() {
    for (int32 i = 0; i < static_cast<int32>(_inputs.size()); ++i)
      _component->activateBus(Vst::kAudio, Vst::kInput, i, true);
    for (int32 i = 0; i < static_cast<int32>(_outputs.size()); ++i)
      // Whether anyone hears it or not: that may change while it plays.
      _component->activateBus(Vst::kAudio, Vst::kOutput, i, true);
    for (const auto direction : {Vst::kInput, Vst::kOutput})
      if (_component->getBusCount(Vst::kEvent, direction) > 0)
        _component->activateBus(Vst::kEvent, direction, 0, true);
  }

  void readControls() {
    for (auto &channel : _controls)
      channel.fill(Vst::kNoParamId);
    _program = Vst::kNoParamId;
    if (!_controller)
      return;
    if (const auto mapping = as<Vst::IMidiMapping>(_controller))
      for (int16 channel = 0; channel < 16; ++channel)
        for (size_t control = 0; control < kControls; ++control) {
          Vst::ParamID id = Vst::kNoParamId;
          if (mapping->getMidiControllerAssignment(
                  0, channel, static_cast<Vst::CtrlNumber>(control), id) ==
              kResultTrue)
            _controls[static_cast<size_t>(channel)][control] = id;
        }
    const int32 count = _controller->getParameterCount();
    for (int32 i = 0; i < count && _program == Vst::kNoParamId; ++i) {
      Vst::ParameterInfo info{};
      if (_controller->getParameterInfo(i, info) == kResultOk &&
          (info.flags & Vst::ParameterInfo::kIsProgramChange) &&
          info.stepCount > 0) {
        _program = info.id;
        _programs = info.stepCount;
      }
    }
  }

  // Of the inputs.
  bool isFurther(int bus) const {
    return bus != _mainInput && bus != _sidechain;
  }
  static int channelsOf(const std::vector<Bus> &buses, int index) {
    return index >= 0 ? static_cast<int>(
                            buses[static_cast<size_t>(index)].channels.size())
                      : 0;
  }

  // ── A block ──────────────────────────────────────────────────────────────

  // What was turned in the window goes to the half that sounds.
  void takeEdits() {
    if (!_hasEdits)
      return;
    const std::unique_lock lock(_mutex, std::try_to_lock);
    if (!lock.owns_lock())
      return; // with the next one
    for (const PhAudioPluginChange &each : _edits)
      _changes.add(each.id, 0, each.value);
    _edits.clear();
    _hasEdits = false;
  }

  void addControl(const PhAudioEvent &event, size_t control, double value) {
    const auto channel =
        static_cast<size_t>(std::clamp<int>(event.channel, 1, 16) - 1);
    const Vst::ParamID id = _controls[channel][control];
    if (id == Vst::kNoParamId)
      return;
    _changes.add(id, event.offset, std::clamp(value, 0.0, 1.0));
    tell(id, std::clamp(value, 0.0, 1.0));
  }

  void addOff(const On &on, int offset) {
    Vst::Event off{};
    off.sampleOffset = offset;
    off.type = Vst::Event::kNoteOffEvent;
    off.noteOff.channel = on.channel;
    off.noteOff.pitch = on.pitch;
    off.noteOff.noteId = on.id;
    _events.addEvent(off);
  }
  void addSilence(int offset) {
    for (size_t i = 0; i < _onCount; ++i)
      addOff(_on[i], offset);
    _onCount = 0;
  }

  void addEvent(const PhAudioEvent &event) {
    const On on{static_cast<int16>(std::clamp<int>(event.channel, 1, 16) - 1),
                static_cast<int16>(std::clamp<int>(event.number, 0, 127)),
                static_cast<int32>(event.note & 0x7fffffffu)};
    switch (event.type) {
    case PhAudioEventType::NoteOn: {
      if (_onCount == _on.size())
        return;
      _on[_onCount++] = on;
      Vst::Event note{};
      note.sampleOffset = event.offset;
      note.type = Vst::Event::kNoteOnEvent;
      note.noteOn.channel = on.channel;
      note.noteOn.pitch = on.pitch;
      note.noteOn.velocity = event.value;
      note.noteOn.noteId = on.id;
      _events.addEvent(note);
      return;
    }
    case PhAudioEventType::NoteOff:
      for (size_t i = 0; i < _onCount; ++i)
        if (_on[i].id == on.id) {
          addOff(_on[i], event.offset);
          _on[i] = _on[--_onCount];
          return;
        }
      return;
    case PhAudioEventType::Silence:
      addSilence(event.offset);
      return;
    case PhAudioEventType::Pressure:
      if (event.note != 0) {
        Vst::Event pressure{};
        pressure.sampleOffset = event.offset;
        pressure.type = Vst::Event::kPolyPressureEvent;
        pressure.polyPressure.channel = on.channel;
        pressure.polyPressure.pitch = on.pitch;
        pressure.polyPressure.pressure = event.value;
        pressure.polyPressure.noteId = on.id;
        _events.addEvent(pressure);
      } else {
        addControl(event, Vst::kAfterTouch, event.value);
      }
      return;
    case PhAudioEventType::PitchBend:
      addControl(event, Vst::kPitchBend, (event.value + 1.0) * 0.5);
      return;
    case PhAudioEventType::Control:
      if (event.number >= 0 && event.number < 128)
        addControl(event, static_cast<size_t>(event.number), event.value);
      return;
    case PhAudioEventType::Program:
      if (_program != Vst::kNoParamId) {
        const double value =
            std::clamp(static_cast<double>(event.number) / _programs, 0.0, 1.0);
        _changes.add(_program, event.offset, value);
        tell(_program, value);
      }
      return;
    }
  }

  void hear(PhAudioEventList *to) {
    for (const Vst::Event &event : _said.all()) {
      const int offset = event.sampleOffset;
      switch (event.type) {
      case Vst::Event::kNoteOnEvent:
        _played.begin(to, offset, event.noteOn.channel, event.noteOn.pitch,
                      event.noteOn.velocity);
        break;
      case Vst::Event::kNoteOffEvent:
        _played.end(to, offset, event.noteOff.channel, event.noteOff.pitch);
        break;
      case Vst::Event::kLegacyMIDICCOutEvent: {
        const auto &control = event.midiCCOut;
        const auto first = static_cast<uint8_t>(control.value & 0x7f);
        const auto second = static_cast<uint8_t>(control.value2 & 0x7f);
        const int channel = control.channel & 0x0f;
        const auto midi = [&](int kind, uint8_t a, uint8_t b) {
          const uint8_t bytes[3] = {static_cast<uint8_t>(kind | channel), a, b};
          _played.midi(to, offset, bytes);
        };
        if (control.controlNumber < 128)
          midi(0xb0, control.controlNumber, first);
        else if (control.controlNumber == Vst::kAfterTouch)
          midi(0xd0, first, 0);
        else if (control.controlNumber == Vst::kPitchBend)
          midi(0xe0, first, second);
        else if (control.controlNumber == Vst::kCtrlProgramChange)
          midi(0xc0, first, 0);
        break;
      }
      default:
        break;
      }
    }
  }

  void run(Vst::ProcessData &data, PhAudioPluginReports *reports,
           PhAudioEventList *played) {
    data.processMode = Vst::kRealtime;
    data.symbolicSampleSize = Vst::kSample32;
    data.inputParameterChanges = &_changes;
    data.outputParameterChanges = &_moved;
    data.inputEvents = &_events;
    data.outputEvents = &_said;
    _moved.clear();
    _said.clear();
    _processor->process(data);
    for (int32 i = 0; i < _moved.getParameterCount(); ++i) {
      auto *points = static_cast<PhPoints *>(_moved.getParameterData(i));
      Vst::ParamValue value = 0.0;
      if (!points->last(value))
        continue;
      tell(points->getParameterId(), value);
      if (reports)
        reports->moved(points->getParameterId(), value);
      else
        _host.parameterMoved(points->getParameterId(), value);
    }
    hear(played);
    _changes.clear();
    _events.clear();
  }

public:
  Vst3Plugin(std::shared_ptr<Vst3File> file, PhAudioPluginHost &host)
      : _file(std::move(file)), _host(host) {
    _edits.reserve(256);
  }

  ~Vst3Plugin() override {
    closeEditor();
    stop();
    if (_controllerBegun)
      _controller->setComponentHandler(nullptr);
    if (_separate) {
      const auto one = as<Vst::IConnectionPoint>(_component);
      const auto other = as<Vst::IConnectionPoint>(_controller);
      if (one && other) {
        one->disconnect(other);
        other->disconnect(one);
      }
      if (_controllerBegun)
        _controller->terminate();
    }
    _processor = nullptr;
    _controller = nullptr;
    if (_begun)
      _component->terminate();
    _component = nullptr;
  }

  bool open(const std::string &id, std::string &why) {
    TUID cid;
    if (phIdOf(id, cid))
      _component = _file->create<Vst::IComponent>(cid);
    if (!_component) {
      why = "it is no longer in its file";
      return false;
    }
    if (!(_begun = _component->initialize(&PhApplication::instance()) ==
                   kResultOk)) {
      why = "it did not start";
      return false;
    }
    _processor = as<Vst::IAudioProcessor>(_component);
    if (!_processor ||
        _processor->canProcessSampleSize(Vst::kSample32) != kResultOk) {
      why = "it does not work on sound as this program has it";
      return false;
    }
    _controller = as<Vst::IEditController>(_component);
    if (!_controller) {
      TUID other{};
      if (_component->getControllerClassId(other) == kResultOk)
        _controller = _file->create<Vst::IEditController>(other);
      _separate = _controller != nullptr;
    }
    if (_controller) {
      _controllerBegun =
          !_separate ||
          _controller->initialize(&PhApplication::instance()) == kResultOk;
      if (!_controllerBegun) {
        why = "its controls did not start";
        return false;
      }
      _controller->setComponentHandler(static_cast<Handler *>(this));
    }
    if (_separate) {
      const auto one = as<Vst::IConnectionPoint>(_component);
      const auto other = as<Vst::IConnectionPoint>(_controller);
      if (one && other) {
        one->connect(other);
        other->connect(one);
      }
      share();
    }
    readBuses();
    readControls();
    return true;
  }

  PhAudioPluginShape shape() const override {
    PhAudioPluginShape shape{channelsOf(_inputs, _mainInput),
                             channelsOf(_inputs, _sidechain),
                             channelsOf(_outputs, _mainOutput)};
    for (size_t b = 1; b < _outputs.size(); ++b)
      if (const Bus &bus = _outputs[b]; !bus.channels.empty())
        shape.further.push_back(
            {bus.name, static_cast<int>(bus.channels.size())});
    for (size_t b = 0; b < _inputs.size(); ++b)
      if (const Bus &bus = _inputs[b];
          isFurther(static_cast<int>(b)) && !bus.channels.empty())
        shape.furtherInputs.push_back(
            {bus.name, static_cast<int>(bus.channels.size())});
    return shape;
  }

  // ── Knobs ────────────────────────────────────────────────────────────────

  std::vector<PhAudioPluginParameter> parameters() const override {
    std::vector<PhAudioPluginParameter> found;
    if (!_controller)
      return found;
    // Its units: folders of knobs.
    std::map<Vst::UnitID, std::pair<std::string, Vst::UnitID>> units;
    if (const auto info = as<Vst::IUnitInfo>(_controller))
      for (int32 i = 0; i < info->getUnitCount(); ++i)
        if (Vst::UnitInfo unit{}; info->getUnitInfo(i, unit) == kResultOk)
          units[unit.id] = {phTextOf(unit.name, 128), unit.parentUnitId};
    const auto groupOf = [&](Vst::UnitID id) {
      std::string group;
      for (int depth = 0; depth < 8 && id != Vst::kRootUnitId; ++depth) {
        const auto unit = units.find(id);
        if (unit == units.end())
          break;
        group = unit->second.first + (group.empty() ? "" : "/" + group);
        id = unit->second.second;
      }
      return group;
    };
    // Many a plugin has a knob for each of MIDI's controllers on each of its
    // channels, which are nobody's to turn.
    std::set<Vst::ParamID> controls;
    for (const auto &channel : _controls)
      controls.insert(channel.begin(), channel.end());

    const int32 count = _controller->getParameterCount();
    for (int32 i = 0; i < count; ++i) {
      Vst::ParameterInfo info{};
      if (_controller->getParameterInfo(i, info) != kResultOk ||
          (info.flags & Vst::ParameterInfo::kIsHidden) ||
          (!(info.flags & Vst::ParameterInfo::kCanAutomate) &&
           controls.contains(info.id)))
        continue;
      PhAudioPluginParameter each;
      each.id = info.id;
      each.name = phTextOf(info.title, 128);
      each.group = groupOf(info.unitId);
      each.initial = std::clamp(info.defaultNormalizedValue, 0.0, 1.0);
      each.steps = std::max(info.stepCount, 0);
      each.readOnly = (info.flags & Vst::ParameterInfo::kIsReadOnly) != 0;
      found.push_back(std::move(each));
    }
    return found;
  }
  double value(uint32_t id) const override {
    settle();
    return _controller ? _controller->getParamNormalized(id) : 0.0;
  }
  std::string text(uint32_t id, double value) const override {
    Vst::String128 text = {};
    if (!_controller ||
        _controller->getParamStringByValue(id, value, text) != kResultOk)
      return {};
    std::string out = phTextOf(text, 128);
    const int32 count = _controller->getParameterCount();
    for (int32 i = 0; i < count; ++i)
      if (Vst::ParameterInfo info{};
          _controller->getParameterInfo(i, info) == kResultOk &&
          info.id == id) {
        const std::string unit = phTextOf(info.units, 128);
        if (!unit.empty() && !out.ends_with(unit))
          out += " " + unit;
        break;
      }
    return out;
  }
  // With a block of no length, for which it has to run.
  void apply(std::span<const PhAudioPluginChange> changes) override {
    if (!_active && !start({_sampleRate, std::max(_framesMost, 512)}))
      return;
    settle();
    takeEdits();
    for (const PhAudioPluginChange &change : changes) {
      _changes.add(change.id, 0, change.value);
      if (_controller)
        _controller->setParamNormalized(change.id, change.value);
    }
    Vst::ProcessData data;
    run(data, nullptr, nullptr);
  }
  bool wantsApply() const override { return _hasEdits; }

  // ── Running ──────────────────────────────────────────────────────────────

  bool start(const PhAudioPluginSetup &setup) override {
    stop();
    _framesMost = std::max(setup.blockSize, 1);
    _sampleRate = setup.sampleRate;
    Vst::ProcessSetup with{};
    with.processMode = Vst::kRealtime;
    with.symbolicSampleSize = Vst::kSample32;
    with.maxSamplesPerBlock = _framesMost;
    with.sampleRate = setup.sampleRate;
    if (!isDone(_processor->setupProcessing(with)))
      return false;
    readBuses();
    readControls();
    activateBuses();
    _nothing.assign(static_cast<size_t>(_framesMost) * 2, 0.0f);
    if (!isDone(_component->setActive(true)))
      return false;
    _active = true;
    _latency = _processor->getLatencySamples();
    _processor->setProcessing(true);
    return true;
  }

  void stop() override {
    if (!std::exchange(_active, false))
      return;
    _processor->setProcessing(false);
    _component->setActive(false);
    _onCount = 0; // over, all of them
    _hush = false;
  }

  int latency() const override {
    return _active ? static_cast<int>(std::min(_latency, uint32{1} << 24)) : 0;
  }

  void silence() override {
    _hush = true;
    _processor->setProcessing(false);
    _processor->setProcessing(true);
  }

  void process(const PhAudioPluginBlock &block) override {
    float *unheard = _nothing.data();
    float *silent = _nothing.data() + _framesMost;
    std::fill_n(silent, _framesMost, 0.0f);
    const auto connect = [](std::vector<Bus> &buses,
                            std::vector<Vst::AudioBusBuffers> &to,
                            auto channelOf) {
      for (size_t b = 0; b < buses.size(); ++b) {
        Bus &bus = buses[b];
        for (size_t c = 0; c < bus.channels.size(); ++c)
          bus.channels[c] = channelOf(static_cast<int>(b), c);
        to[b].numChannels = static_cast<int32>(bus.channels.size());
        to[b].silenceFlags = 0;
        to[b].channelBuffers32 = bus.channels.data();
      }
    };
    size_t further = 0; // channels
    connect(_inputs, _in, [&](int bus, size_t c) {
      const float *from = bus == _mainInput    ? block.input[c]
                          : bus == _sidechain  ? block.sidechain[c]
                          : block.furtherInput ? block.furtherInput[further++]
                                               : silent;
      return const_cast<float *>(from);
    });
    connect(_outputs, _out, [&](int bus, size_t c) {
      float *to = block.output[static_cast<size_t>(
                                   _outputs[static_cast<size_t>(bus)].first) +
                               c];
      return to ? to : unheard;
    });

    takeEdits();
    for (const PhAudioPluginChange &change : block.changes) {
      _changes.add(change.id, 0, change.value);
      tell(change.id, change.value);
    }
    if (std::exchange(_hush, false))
      addSilence(0);
    if (block.notes && _hearsNotes)
      for (const PhAudioEvent &event : *block.notes)
        addEvent(event);

    const PhAudioTransport &music = block.transport;
    const double bar = std::max(music.bar, 0.0625);
    const bool whole = bar == std::floor(bar); // of quarters
    Vst::ProcessContext context{};
    context.state = Vst::ProcessContext::kProjectTimeMusicValid |
                    Vst::ProcessContext::kBarPositionValid |
                    Vst::ProcessContext::kTempoValid |
                    Vst::ProcessContext::kTimeSigValid |
                    Vst::ProcessContext::kContTimeValid;
    if (music.playing)
      context.state |= Vst::ProcessContext::kPlaying;
    context.sampleRate = block.sampleRate;
    context.tempo = music.perFrame * block.sampleRate * 60.0;
    context.projectTimeMusic = music.quarter;
    context.projectTimeSamples =
        music.perFrame > 0.0 ? std::llround(music.quarter / music.perFrame) : 0;
    context.continousTimeSamples = music.frame;
    context.barPositionMusic = std::floor(music.quarter / bar) * bar;
    context.timeSigNumerator =
        static_cast<int32>(std::max(1l, std::lround(whole ? bar : bar * 2.0)));
    context.timeSigDenominator = whole ? 4 : 8;

    Vst::ProcessData data;
    data.numSamples = block.frames;
    data.numInputs = static_cast<int32>(_in.size());
    data.numOutputs = static_cast<int32>(_out.size());
    data.inputs = _in.data();
    data.outputs = _out.data();
    data.processContext = &context;
    run(data, block.reports, block.played);
  }

  // ── State ────────────────────────────────────────────────────────────────

  // Both halves, of one that has two: the length of the first, the first, and
  // the second.
  std::vector<uint8_t> state() const override {
    settle();
    IPtr<PhStream> sound(new PhStream(), false);
    IPtr<PhStream> knobs(new PhStream(), false);
    if (_component->getState(sound) != kResultOk)
      return {};
    if (_separate)
      _controller->getState(knobs);
    const auto size = static_cast<uint32_t>(sound->bytes().size());
    std::vector<uint8_t> bytes;
    for (int shift = 0; shift < 32; shift += 8)
      bytes.push_back(static_cast<uint8_t>(size >> shift));
    bytes.insert(bytes.end(), sound->bytes().begin(), sound->bytes().end());
    bytes.insert(bytes.end(), knobs->bytes().begin(), knobs->bytes().end());
    return bytes;
  }

  bool setState(std::span<const uint8_t> state) override {
    if (state.size() < 4)
      return false;
    uint32_t size = 0;
    for (size_t i = 0; i < 4; ++i)
      size |= static_cast<uint32_t>(state[i]) << (i * 8);
    state = state.subspan(4);
    if (size > state.size())
      return false;
    settle(); // what was before it is not to come after it
    {
      std::lock_guard lock(_mutex);
      _edits.clear();
      _hasEdits = false;
    }
    IPtr<PhStream> sound(new PhStream(state.first(size)), false);
    if (!isDone(_component->setState(sound)))
      return false;
    if (_separate) {
      sound->seek(0, IBStream::kIBSeekSet, nullptr);
      _controller->setComponentState(sound);
      if (state.size() > size) {
        IPtr<PhStream> knobs(new PhStream(state.subspan(size)), false);
        _controller->setState(knobs);
      }
    }
    return true;
  }

  // ── Window ───────────────────────────────────────────────────────────────

  // Only by making one is it known.
  bool hasEditor() const override {
    if (!_hasView) {
      IPtr<IPlugView> view(_controller
                               ? _controller->createView(Vst::ViewType::kEditor)
                               : nullptr,
                           false);
      _hasView =
          view && view->isPlatformTypeSupported(kWindowType) == kResultTrue;
    }
    return *_hasView;
  }
  bool openEditor(void *parent) override {
    if (_view || !hasEditor())
      return false;
    _view =
        IPtr<IPlugView>(_controller->createView(Vst::ViewType::kEditor), false);
    if (!_view)
      return false;
    _view->setFrame(static_cast<Frame *>(this));
    if (_view->attached(parent, kWindowType) != kResultOk) {
      _view->setFrame(nullptr);
      _view = nullptr;
      return false;
    }
    return true;
  }
  void closeEditor() override {
    if (!_view)
      return;
    _view->setFrame(nullptr);
    _view->removed();
    _view = nullptr;
  }
  PhAudioPluginSize editorSize() const override {
    ViewRect size;
    if (!_view || _view->getSize(&size) != kResultOk)
      return {};
    return {size.getWidth(), size.getHeight()};
  }
  bool isEditorResizable() const override {
    return _view && _view->canResize() == kResultTrue;
  }
  PhAudioPluginSize resizeEditor(PhAudioPluginSize size) override {
    if (!isEditorResizable())
      return editorSize();
    ViewRect to(0, 0, std::max(size.width, 1), std::max(size.height, 1));
    _view->checkSizeConstraint(&to);
    _view->onSize(&to);
    return {to.getWidth(), to.getHeight()};
  }

  void idle() override {
    tellNews();
    if (const int32 flags = _restarts.exchange(0); flags != 0) {
      // Some say so each time they start, which is not to start them again.
      const bool isLater = (flags & Vst::kLatencyChanged) && _active &&
                           _processor->getLatencySamples() != _latency;
      if (isLater || (flags & (Vst::kReloadComponent | Vst::kIoChanged |
                               Vst::kMidiCCAssignmentChanged)))
        _host.restartNeeded();
      if (flags & (Vst::kReloadComponent | Vst::kIoChanged |
                   Vst::kParamValuesChanged | Vst::kParamTitlesChanged))
        _host.parametersChanged();
    }
    if (_dirty.exchange(false))
      _host.stateChanged();
    settle();
  }
};

std::vector<std::string> foldersOfSystem() {
  std::vector<std::string> folders;
  const auto below = [&](const char *variable, const char *folder) {
    if (const auto base = PhEnvironment::get(variable))
      folders.push_back(*base + folder);
  };
#if defined(_WIN32)
  below("COMMONPROGRAMFILES", "\\VST3");
  below("LOCALAPPDATA", "\\Programs\\Common\\VST3");
#elif defined(__APPLE__)
  below("HOME", "/Library/Audio/Plug-Ins/VST3");
  folders.emplace_back("/Library/Audio/Plug-Ins/VST3");
#else
  below("HOME", "/.vst3");
  folders.emplace_back("/usr/lib/vst3");
  folders.emplace_back("/usr/local/lib/vst3");
#endif
  return folders;
}

} // namespace

// ── The format ───────────────────────────────────────────────────────────────

PhVst3Format::PhVst3Format() : _folders(foldersOfSystem()) {}
PhVst3Format::PhVst3Format(std::vector<std::string> folders)
    : _folders(std::move(folders)) {}

std::vector<PhAudioPluginCandidate> PhVst3Format::candidates() const {
  return find(_folders, ".vst3");
}

std::vector<PhAudioPluginInfo> PhVst3Format::look(const std::string &path) {
  std::vector<PhAudioPluginInfo> found;
  std::string why;
  const auto file = Vst3File::open(path, why);
  if (!file) {
    PH_LOG_WARN("VST3: {}: {}", path, why);
    return found;
  }
  IPluginFactory *factory = file->factory();
  const auto second = as<IPluginFactory2>(factory);
  PFactoryInfo maker;
  factory->getFactoryInfo(&maker);
  for (int32 i = 0; i < factory->countClasses(); ++i) {
    PClassInfo one;
    if (factory->getClassInfo(i, &one) != kResultOk ||
        textOf(one.category) != kVstAudioEffectClass)
      continue;
    PhAudioPluginInfo info;
    info.id = phDigitsOf(one.cid);
    info.name = textOf(one.name);
    info.vendor = textOf(maker.vendor);
    if (PClassInfo2 more;
        second && second->getClassInfo2(i, &more) == kResultOk) {
      if (const std::string vendor = textOf(more.vendor); !vendor.empty())
        info.vendor = vendor;
      info.version = textOf(more.version);
      // "Fx|Instrument" is both; it plays notes.
      info.instrument =
          textOf(more.subCategories).find("Instrument") != std::string::npos;
    }
    found.push_back(std::move(info));
  }
  return found;
}

std::unique_ptr<PhAudioPlugin> PhVst3Format::open(const PhAudioPluginInfo &info,
                                                  PhAudioPluginHost &host,
                                                  std::string &why) {
  auto file = Vst3File::open(info.path, why);
  if (!file)
    return nullptr;
  auto plugin = std::make_unique<Vst3Plugin>(std::move(file), host);
  if (!plugin->open(info.id, why))
    return nullptr;
  return plugin;
}
