#include "PhClapFormat.hpp"

#include <audio/plugin/PhAudioPluginMidi.hpp>
#include <audio/plugin/PhAudioPluginModule.hpp>
#include <core/PhLog.hpp>
#include <os/PhEnvironment.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

#include <clap/clap.h>

namespace {

constexpr const char *kWindowApi =
#if defined(_WIN32)
    CLAP_WINDOW_API_WIN32;
#elif defined(__APPLE__)
    CLAP_WINDOW_API_COCOA;
#else
    CLAP_WINDOW_API_X11;
#endif

std::string textOr(const char *text) { return text ? text : ""; }

// A file's code, told that it begins and, once the last plugin of it is gone,
// that it ends.
class ClapFile {
private:
  std::shared_ptr<PhAudioPluginModule> _module;
  const clap_plugin_entry *_entry = nullptr;
  const clap_plugin_factory *_factory = nullptr;

  ClapFile() = default;

public:
  ~ClapFile() {
    if (_entry)
      _entry->deinit();
  }
  ClapFile(const ClapFile &) = delete;
  ClapFile &operator=(const ClapFile &) = delete;

  static std::shared_ptr<ClapFile> open(const std::string &path,
                                        std::string &why) {
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<ClapFile>> files;
    std::lock_guard lock(mutex);
    if (auto held = files[path].lock())
      return held;
    std::shared_ptr<ClapFile> file(new ClapFile());
    file->_module = PhAudioPluginModule::load(path, why);
    if (!file->_module)
      return nullptr;
    const auto *entry = static_cast<const clap_plugin_entry *>(
        file->_module->symbol("clap_entry"));
    if (!entry || !clap_version_is_compatible(entry->clap_version)) {
      why = "it is no CLAP plugin of this version";
      return nullptr;
    }
    if (!entry->init(path.c_str())) {
      why = "it did not start";
      return nullptr;
    }
    file->_entry = entry;
    file->_factory = static_cast<const clap_plugin_factory *>(
        entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!file->_factory) {
      why = "it has no plugins";
      return nullptr;
    }
    files[path] = file;
    return file;
  }

  const clap_plugin_factory *factory() const { return _factory; }
};

// Whether this thread is the audio thread of whatever it calls just now.
thread_local bool g_audioThread = false;

struct AudioThread {
  bool was = std::exchange(g_audioThread, true);
  ~AudioThread() { g_audioThread = was; }
};

// What goes to a plugin with a block, in order.
class EventsIn {
private:
  union Event {
    clap_event_header header;
    clap_event_note note;
    clap_event_note_expression expression;
    clap_event_param_value value;
    clap_event_midi midi;
  };
  // Every event of ours is a few at the most: Silence is 16.
  std::vector<Event> _events = std::vector<Event>(2048);
  size_t _count = 0;

  static const EventsIn &of(const clap_input_events *list) {
    return *static_cast<const EventsIn *>(list->ctx);
  }

public:
  const clap_input_events list{this,
                               [](const clap_input_events *list) {
                                 return static_cast<uint32_t>(of(list)._count);
                               },
                               [](const clap_input_events *list,
                                  uint32_t index) -> const clap_event_header * {
                                 return index < of(list)._count
                                            ? &of(list)._events[index].header
                                            : nullptr;
                               }};

  void clear() { _count = 0; }

  template <typename T> void add(T event, int time, int type) {
    if (_count >= _events.size())
      return;
    event.header.size = sizeof(T);
    event.header.time = static_cast<uint32_t>(std::max(time, 0));
    event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    event.header.type = static_cast<uint16_t>(type);
    event.header.flags = 0;
    std::memcpy(static_cast<void *>(&_events[_count++]), &event, sizeof(T));
  }
};

} // namespace

// ── A plugin ─────────────────────────────────────────────────────────────────

namespace {

class ClapPlugin final : public PhAudioPlugin {
private:
  std::shared_ptr<ClapFile> _file;
  PhAudioPluginHost &_host;
  clap_host _self{};
  const clap_plugin *_plugin = nullptr;
  std::thread::id _mainThread = std::this_thread::get_id();

  const clap_plugin_params *_params = nullptr;
  const clap_plugin_state *_state = nullptr;
  const clap_plugin_gui *_gui = nullptr;
  const clap_plugin_latency *_latency = nullptr;
  const clap_plugin_audio_ports *_audioPorts = nullptr;
  const clap_plugin_note_ports *_notePorts = nullptr;

  // One bus, and the channels it is given.
  struct Bus {
    std::vector<float *> channels;
    std::string name;
    int first = 0; // of all channels, bus after bus
  };
  std::vector<Bus> _inputs;
  std::vector<Bus> _outputs;
  std::vector<clap_audio_buffer> _in;
  std::vector<clap_audio_buffer> _out;
  std::vector<float> _nothing; // for the channels nobody wants
  int _mainInput = -1;
  int _sidechain = -1;
  int _mainOutput = -1;
  bool _hearsNotes = false;
  bool _takesClap = false; // events, rather than MIDI's
  bool _takesMidi = false;

  std::unordered_map<uint32_t, void *> _cookies;
  EventsIn _events;
  bool _active = false;
  bool _processing = false; // audio thread, or while there is none
  int _framesMost = 0;
  bool _editorOpen = false;

  // Said by any thread, heard in idle().
  std::atomic<bool> _wantsCallback{false};
  std::atomic<bool> _wantsRestart{false};
  std::atomic<bool> _wantsFlush{false};
  std::atomic<uint64_t> _wantsSize{0};

  PhAudioPluginReports *_reports = nullptr; // for as long as a block takes
  PhAudioEventList *_played = nullptr;
  PhAudioPluginPlayed _notes;

  static ClapPlugin &of(const clap_host *host) {
    return *static_cast<ClapPlugin *>(host->host_data);
  }

  template <typename T> const T *extension(const char *id) const {
    return static_cast<const T *>(_plugin->get_extension(_plugin, id));
  }

  static const void *extensionOfHost(const clap_host *, const char *id) {
    static const clap_host_params params{
        [](const clap_host *host, clap_param_rescan_flags) {
          ClapPlugin &self = of(host);
          if (!self._active) // else they stay as they are
            self._cookies.clear();
          self._host.parametersChanged();
        },
        [](const clap_host *, clap_id, clap_param_clear_flags) {},
        [](const clap_host *host) { of(host)._wantsFlush = true; }};
    static const clap_host_state state{
        [](const clap_host *host) { of(host)._host.stateChanged(); }};
    static const clap_host_latency latency{
        [](const clap_host *host) { of(host)._host.restartNeeded(); }};
    static const clap_host_audio_ports audioPorts{
        [](const clap_host *, uint32_t) { return true; },
        [](const clap_host *host, uint32_t) {
          of(host)._host.parametersChanged();
          of(host)._host.restartNeeded();
        }};
    static const clap_host_note_ports notePorts{
        [](const clap_host *) -> uint32_t {
          return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
        },
        [](const clap_host *host, uint32_t) {
          of(host)._host.restartNeeded();
        }};
    static const clap_host_gui gui{
        [](const clap_host *) {},
        [](const clap_host *host, uint32_t width, uint32_t height) {
          of(host)._wantsSize = uint64_t{width} << 32 | height;
          return true;
        },
        [](const clap_host *) { return false; },
        [](const clap_host *) { return false; },
        [](const clap_host *, bool) {}};
    static const clap_host_thread_check threads{
        [](const clap_host *host) {
          return std::this_thread::get_id() == of(host)._mainThread;
        },
        [](const clap_host *) { return g_audioThread; }};
    static const clap_host_log log{[](const clap_host *host,
                                      clap_log_severity severity,
                                      const char *message) {
      if (severity >= CLAP_LOG_WARNING && !g_audioThread)
        PH_LOG_WARN("{}: {}", textOr(of(host)._plugin->desc->name),
                    textOr(message));
    }};
    const std::pair<const char *, const void *> known[] = {
        {CLAP_EXT_PARAMS, &params},          {CLAP_EXT_STATE, &state},
        {CLAP_EXT_LATENCY, &latency},        {CLAP_EXT_GUI, &gui},
        {CLAP_EXT_AUDIO_PORTS, &audioPorts}, {CLAP_EXT_NOTE_PORTS, &notePorts},
        {CLAP_EXT_THREAD_CHECK, &threads},   {CLAP_EXT_LOG, &log}};
    for (const auto &[name, extension] : known)
      if (std::strcmp(name, id) == 0)
        return extension;
    return nullptr;
  }

  // What the plugin says back, in a block or a flush.
  static bool heard(const clap_output_events *list,
                    const clap_event_header *event) {
    ClapPlugin &self = *static_cast<ClapPlugin *>(list->ctx);
    if (event->space_id != CLAP_CORE_EVENT_SPACE_ID)
      return true;
    const auto offset = static_cast<int>(event->time);
    switch (event->type) {
    case CLAP_EVENT_PARAM_VALUE: {
      const auto &value =
          *reinterpret_cast<const clap_event_param_value *>(event);
      if (self._reports)
        self._reports->moved(value.param_id, value.value);
      else
        self._host.parameterMoved(value.param_id, value.value);
      break;
    }
    case CLAP_EVENT_NOTE_ON:
    case CLAP_EVENT_NOTE_OFF: {
      const auto &note = *reinterpret_cast<const clap_event_note *>(event);
      if (event->type == CLAP_EVENT_NOTE_ON)
        self._notes.begin(self._played, offset, note.channel, note.key,
                          static_cast<float>(note.velocity));
      else
        self._notes.end(self._played, offset, note.channel, note.key);
      break;
    }
    case CLAP_EVENT_MIDI: {
      const auto &midi = *reinterpret_cast<const clap_event_midi *>(event);
      self._notes.midi(self._played, offset, midi.data);
      break;
    }
    default:
      break;
    }
    return true;
  }
  const clap_output_events _heard{this, heard};

  void addChange(const PhAudioPluginChange &change) {
    clap_event_param_value event{};
    event.param_id = change.id;
    const auto cookie = _cookies.find(change.id);
    event.cookie = cookie != _cookies.end() ? cookie->second : nullptr;
    event.note_id = -1;
    event.port_index = event.channel = event.key = -1;
    event.value = change.value;
    _events.add(event, 0, CLAP_EVENT_PARAM_VALUE);
  }

  void addMidi(const PhAudioEvent &event) {
    if (!_takesMidi)
      return;
    clap_event_midi midi{};
    if (phMidiOfEvent(event, midi.data) > 0)
      _events.add(midi, event.offset, CLAP_EVENT_MIDI);
  }

  void addNote(const PhAudioEvent &event) {
    const auto add = [&](int type, int id, int channel, int key) {
      clap_event_note note{};
      note.note_id = id;
      note.port_index = static_cast<int16_t>(id < 0 ? -1 : 0);
      note.channel = static_cast<int16_t>(channel);
      note.key = static_cast<int16_t>(key);
      note.velocity = event.value;
      _events.add(note, event.offset, type);
    };
    const int id = static_cast<int>(event.note & 0x7fffffffu);
    switch (event.type) {
    case PhAudioEventType::NoteOn:
    case PhAudioEventType::NoteOff:
      if (_takesClap)
        add(event.type == PhAudioEventType::NoteOn ? CLAP_EVENT_NOTE_ON
                                                   : CLAP_EVENT_NOTE_OFF,
            id, event.channel - 1, event.number);
      else
        addMidi(event);
      return;
    case PhAudioEventType::Silence:
      if (_takesClap) {
        add(CLAP_EVENT_NOTE_OFF, -1, -1, -1);
        return;
      }
      for (int channel = 1; channel <= 16; ++channel) {
        PhAudioEvent each = event;
        each.channel = static_cast<int16_t>(channel);
        addMidi(each);
      }
      return;
    case PhAudioEventType::Pressure:
      if (_takesClap && event.note != 0) {
        clap_event_note_expression expression{};
        expression.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE;
        expression.note_id = id;
        expression.port_index = 0;
        expression.channel = static_cast<int16_t>(event.channel - 1);
        expression.key = event.number;
        expression.value = event.value;
        _events.add(expression, event.offset, CLAP_EVENT_NOTE_EXPRESSION);
        return;
      }
      addMidi(event);
      return;
    default:
      addMidi(event);
    }
  }

  std::vector<Bus> busesOf(bool isInput, int &main, int *second) const {
    std::vector<Bus> buses;
    main = -1;
    if (second)
      *second = -1;
    const uint32_t count =
        _audioPorts ? _audioPorts->count(_plugin, isInput) : 0;
    for (uint32_t i = 0; i < count; ++i) {
      clap_audio_port_info info{};
      Bus bus;
      if (!buses.empty())
        bus.first =
            buses.back().first + static_cast<int>(buses.back().channels.size());
      if (_audioPorts->get(_plugin, i, isInput, &info)) {
        bus.channels.resize(std::min(info.channel_count, 64u));
        bus.name.assign(info.name, strnlen(info.name, sizeof(info.name)));
      }
      // The main one is the first.
      if (i == 0)
        main = 0;
      else if (i == 1 && second)
        *second = 1;
      buses.push_back(std::move(bus));
    }
    return buses;
  }

  void readPorts() {
    _inputs = busesOf(true, _mainInput, &_sidechain);
    _outputs = busesOf(false, _mainOutput, nullptr);
    _in.resize(_inputs.size());
    _out.resize(_outputs.size());
    clap_note_port_info notes{};
    _hearsNotes = _notePorts && _notePorts->count(_plugin, true) > 0 &&
                  _notePorts->get(_plugin, 0, true, &notes);
    _takesClap =
        _hearsNotes && (notes.supported_dialects & CLAP_NOTE_DIALECT_CLAP);
    _takesMidi =
        _hearsNotes && (notes.supported_dialects &
                        (CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE));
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

public:
  ClapPlugin(std::shared_ptr<ClapFile> file, PhAudioPluginHost &host)
      : _file(std::move(file)), _host(host) {
    _self.clap_version = CLAP_VERSION;
    _self.host_data = this;
    _self.name = "Phantom Studio";
    _self.vendor = "birgod.com";
    _self.url = "https://birgod.com";
    _self.version = "1.0";
    _self.get_extension = extensionOfHost;
    _self.request_restart = [](const clap_host *host) {
      of(host)._wantsRestart = true;
    };
    _self.request_process = [](const clap_host *) {}; // it always does
    _self.request_callback = [](const clap_host *host) {
      of(host)._wantsCallback = true;
    };
  }

  ~ClapPlugin() override {
    if (!_plugin)
      return;
    closeEditor();
    stop();
    _plugin->destroy(_plugin);
  }

  bool open(const std::string &id, std::string &why) {
    _plugin =
        _file->factory()->create_plugin(_file->factory(), &_self, id.c_str());
    if (!_plugin) {
      why = "it is no longer in its file";
      return false;
    }
    if (!_plugin->init(_plugin)) {
      why = "it did not start";
      return false;
    }
    _params = extension<clap_plugin_params>(CLAP_EXT_PARAMS);
    _state = extension<clap_plugin_state>(CLAP_EXT_STATE);
    _gui = extension<clap_plugin_gui>(CLAP_EXT_GUI);
    _latency = extension<clap_plugin_latency>(CLAP_EXT_LATENCY);
    _audioPorts = extension<clap_plugin_audio_ports>(CLAP_EXT_AUDIO_PORTS);
    _notePorts = extension<clap_plugin_note_ports>(CLAP_EXT_NOTE_PORTS);
    readPorts();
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

  // ── Knobs ───────────────────────────────────────────────────────────────

  std::vector<PhAudioPluginParameter> parameters() const override {
    std::vector<PhAudioPluginParameter> found;
    const uint32_t count = _params ? _params->count(_plugin) : 0;
    for (uint32_t i = 0; i < count; ++i) {
      clap_param_info info{};
      if (!_params->get_info(_plugin, i, &info) ||
          (info.flags & CLAP_PARAM_IS_HIDDEN))
        continue;
      PhAudioPluginParameter each;
      each.id = info.id;
      each.name = info.name;
      each.group = info.module;
      each.least = info.min_value;
      each.most = info.max_value;
      each.initial = info.default_value;
      each.steps = info.flags & CLAP_PARAM_IS_STEPPED
                       ? static_cast<int>(std::clamp(
                             info.max_value - info.min_value, 1.0, 1e6))
                       : 0;
      each.readOnly = (info.flags & CLAP_PARAM_IS_READONLY) != 0;
      found.push_back(std::move(each));
    }
    return found;
  }
  double value(uint32_t id) const override {
    double value = 0.0;
    return _params && _params->get_value(_plugin, id, &value) ? value : 0.0;
  }
  std::string text(uint32_t id, double value) const override {
    char text[256] = {};
    return _params && _params->value_to_text(_plugin, id, value, text,
                                             sizeof(text))
               ? std::string(text, strnlen(text, sizeof(text)))
               : std::string();
  }
  void apply(std::span<const PhAudioPluginChange> changes) override {
    _wantsFlush = false;
    if (!_params)
      return;
    _events.clear();
    for (const PhAudioPluginChange &change : changes)
      addChange(change);
    // With the plugin active this is the audio thread's to do, which is not
    // there now.
    const bool was = std::exchange(g_audioThread, _active);
    _params->flush(_plugin, &_events.list, &_heard);
    g_audioThread = was;
  }
  bool wantsApply() const override { return _wantsFlush; }

  // ── Running ─────────────────────────────────────────────────────────────

  bool start(const PhAudioPluginSetup &setup) override {
    stop();
    readPorts();
    _cookies.clear();
    const uint32_t count = _params ? _params->count(_plugin) : 0;
    for (uint32_t i = 0; i < count; ++i)
      if (clap_param_info info{}; _params->get_info(_plugin, i, &info))
        _cookies[info.id] = info.cookie;
    _framesMost = std::max(setup.blockSize, 1);
    _nothing.assign(static_cast<size_t>(_framesMost) * 2, 0.0f);
    _active = _plugin->activate(_plugin, setup.sampleRate, 1,
                                static_cast<uint32_t>(_framesMost));
    return _active;
  }

  void stop() override {
    if (!_active)
      return;
    if (_processing) {
      const AudioThread as;
      _plugin->stop_processing(_plugin);
      _processing = false;
    }
    _plugin->deactivate(_plugin);
    _active = false;
  }

  int latency() const override {
    return _latency && _active ? static_cast<int>(_latency->get(_plugin)) : 0;
  }

  void silence() override {
    const AudioThread as;
    _plugin->reset(_plugin);
  }

  void process(const PhAudioPluginBlock &block) override {
    const AudioThread as;
    if (!_processing && !(_processing = _plugin->start_processing(_plugin)))
      return;

    // What no one hears goes to the first half of `_nothing`, and what is not
    // there is silence from the second.
    float *unheard = _nothing.data();
    float *silent = _nothing.data() + _framesMost;
    std::fill_n(silent, _framesMost, 0.0f);
    const auto connect = [](std::vector<Bus> &buses,
                            std::vector<clap_audio_buffer> &to,
                            auto channelOf) {
      for (size_t b = 0; b < buses.size(); ++b) {
        Bus &bus = buses[b];
        for (size_t c = 0; c < bus.channels.size(); ++c)
          bus.channels[c] = channelOf(static_cast<int>(b), c);
        to[b] = {};
        to[b].data32 = bus.channels.data();
        to[b].channel_count = static_cast<uint32_t>(bus.channels.size());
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

    _events.clear();
    for (const PhAudioPluginChange &change : block.changes)
      addChange(change);
    if (block.notes && _hearsNotes)
      for (const PhAudioEvent &event : *block.notes)
        addNote(event);

    const PhAudioTransport &music = block.transport;
    clap_event_transport transport{};
    transport.header = {sizeof(transport), 0, CLAP_CORE_EVENT_SPACE_ID,
                        CLAP_EVENT_TRANSPORT, 0};
    const auto beats = [](double quarters) {
      return static_cast<clap_beattime>(
          std::llround(quarters * static_cast<double>(CLAP_BEATTIME_FACTOR)));
    };
    const double bar = std::max(music.bar, 0.0625);
    transport.flags = CLAP_TRANSPORT_HAS_TEMPO |
                      CLAP_TRANSPORT_HAS_BEATS_TIMELINE |
                      CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
    if (music.playing)
      transport.flags |= CLAP_TRANSPORT_IS_PLAYING;
    transport.song_pos_beats = beats(music.quarter);
    transport.tempo = music.perFrame * block.sampleRate * 60.0;
    transport.bar_number =
        static_cast<int32_t>(std::floor(music.quarter / bar));
    transport.bar_start = beats(transport.bar_number * bar);
    transport.tsig_num = static_cast<uint16_t>(
        std::max(1l, std::lround(bar == std::floor(bar) ? bar : bar * 2.0)));
    transport.tsig_denom = bar == std::floor(bar) ? 4 : 8;

    clap_process process{};
    process.steady_time = music.frame;
    process.frames_count = static_cast<uint32_t>(block.frames);
    process.transport = &transport;
    process.audio_inputs = _in.data();
    process.audio_outputs = _out.data();
    process.audio_inputs_count = static_cast<uint32_t>(_in.size());
    process.audio_outputs_count = static_cast<uint32_t>(_out.size());
    process.in_events = &_events.list;
    process.out_events = &_heard;
    _reports = block.reports;
    _played = block.played;
    _wantsFlush = false; // a block is one, too
    const clap_process_status status = _plugin->process(_plugin, &process);
    _reports = nullptr;
    _played = nullptr;
    if (status == CLAP_PROCESS_ERROR) // what it left there means nothing
      for (const Bus &bus : _outputs)
        for (float *channel : bus.channels)
          std::fill_n(channel, block.frames, 0.0f);
  }

  // ── State ───────────────────────────────────────────────────────────────

  std::vector<uint8_t> state() const override {
    std::vector<uint8_t> bytes;
    const clap_ostream stream{
        &bytes,
        [](const clap_ostream *stream, const void *from,
           uint64_t size) -> int64_t {
          auto &to = *static_cast<std::vector<uint8_t> *>(stream->ctx);
          const auto *begin = static_cast<const uint8_t *>(from);
          to.insert(to.end(), begin, begin + size);
          return static_cast<int64_t>(size);
        }};
    if (!_state || !_state->save(_plugin, &stream))
      bytes.clear();
    return bytes;
  }

  bool setState(std::span<const uint8_t> state) override {
    const clap_istream stream{
        &state,
        [](const clap_istream *stream, void *to, uint64_t size) -> int64_t {
          auto &left = *static_cast<std::span<const uint8_t> *>(stream->ctx);
          const size_t count = std::min(static_cast<size_t>(size), left.size());
          std::memcpy(to, left.data(), count);
          left = left.subspan(count);
          return static_cast<int64_t>(count);
        }};
    return _state && _state->load(_plugin, &stream);
  }

  // ── Window ──────────────────────────────────────────────────────────────

  bool hasEditor() const override {
    return _gui && _gui->is_api_supported(_plugin, kWindowApi, false);
  }
  bool openEditor(void *parent) override {
    if (!hasEditor() || !_gui->create(_plugin, kWindowApi, false))
      return false;
    _editorOpen = true;
    clap_window window{};
    window.api = kWindowApi;
    window.ptr = parent;
    if (!_gui->set_parent(_plugin, &window)) {
      closeEditor();
      return false;
    }
    _gui->show(_plugin);
    return true;
  }
  void closeEditor() override {
    if (!std::exchange(_editorOpen, false))
      return;
    _gui->hide(_plugin);
    _gui->destroy(_plugin);
  }
  PhAudioPluginSize editorSize() const override {
    uint32_t width = 0;
    uint32_t height = 0;
    if (!_editorOpen || !_gui->get_size(_plugin, &width, &height))
      return {};
    return {static_cast<int>(width), static_cast<int>(height)};
  }
  bool isEditorResizable() const override {
    return _editorOpen && _gui->can_resize(_plugin);
  }
  PhAudioPluginSize resizeEditor(PhAudioPluginSize size) override {
    auto width = static_cast<uint32_t>(std::max(size.width, 1));
    auto height = static_cast<uint32_t>(std::max(size.height, 1));
    if (!isEditorResizable())
      return editorSize();
    _gui->adjust_size(_plugin, &width, &height);
    _gui->set_size(_plugin, width, height);
    return {static_cast<int>(width), static_cast<int>(height)};
  }

  void idle() override {
    if (_wantsCallback.exchange(false))
      _plugin->on_main_thread(_plugin);
    if (_wantsRestart.exchange(false))
      _host.restartNeeded();
    if (const uint64_t size = _wantsSize.exchange(0); size != 0 && _editorOpen)
      _host.editorResized(
          {static_cast<int>(size >> 32), static_cast<int>(size & 0xffffffff)});
  }
};

std::vector<std::string> foldersOfSystem() {
  std::vector<std::string> folders;
  const auto below = [&](const char *variable, const char *folder) {
    if (const auto base = PhEnvironment::get(variable))
      folders.push_back(*base + folder);
  };
#if defined(_WIN32)
  constexpr char kBetween = ';';
  below("COMMONPROGRAMFILES", "\\CLAP");
  below("LOCALAPPDATA", "\\Programs\\Common\\CLAP");
#elif defined(__APPLE__)
  constexpr char kBetween = ':';
  below("HOME", "/Library/Audio/Plug-Ins/CLAP");
  folders.emplace_back("/Library/Audio/Plug-Ins/CLAP");
#else
  constexpr char kBetween = ':';
  below("HOME", "/.clap");
  folders.emplace_back("/usr/lib/clap");
#endif
  const std::string more = PhEnvironment::get("CLAP_PATH").value_or("");
  for (size_t at = 0; at < more.size();) {
    const size_t end = std::min(more.find(kBetween, at), more.size());
    if (end > at)
      folders.push_back(more.substr(at, end - at));
    at = end + 1;
  }
  return folders;
}

} // namespace

// ── The format ───────────────────────────────────────────────────────────────

PhClapFormat::PhClapFormat() : _folders(foldersOfSystem()) {}
PhClapFormat::PhClapFormat(std::vector<std::string> folders)
    : _folders(std::move(folders)) {}

std::vector<PhAudioPluginCandidate> PhClapFormat::candidates() const {
  return find(_folders, ".clap");
}

std::vector<PhAudioPluginInfo> PhClapFormat::look(const std::string &path) {
  std::vector<PhAudioPluginInfo> found;
  std::string why;
  const auto file = ClapFile::open(path, why);
  if (!file) {
    PH_LOG_WARN("CLAP: {}: {}", path, why);
    return found;
  }
  const clap_plugin_factory *factory = file->factory();
  for (uint32_t i = 0; i < factory->get_plugin_count(factory); ++i) {
    const auto *plugin = factory->get_plugin_descriptor(factory, i);
    if (!plugin || !plugin->id || !plugin->name)
      continue;
    PhAudioPluginInfo info;
    info.id = plugin->id;
    info.name = plugin->name;
    info.vendor = textOr(plugin->vendor);
    info.version = textOr(plugin->version);
    for (const char *const *feature = plugin->features; feature && *feature;
         ++feature)
      info.instrument |=
          std::strcmp(*feature, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0;
    found.push_back(std::move(info));
  }
  return found;
}

std::unique_ptr<PhAudioPlugin> PhClapFormat::open(const PhAudioPluginInfo &info,
                                                  PhAudioPluginHost &host,
                                                  std::string &why) {
  auto file = ClapFile::open(info.path, why);
  if (!file)
    return nullptr;
  auto plugin = std::make_unique<ClapPlugin>(std::move(file), host);
  if (!plugin->open(info.id, why))
    return nullptr;
  return plugin;
}
