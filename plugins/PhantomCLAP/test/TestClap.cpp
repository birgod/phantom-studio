// A CLAP file with three plugins in it, for PhantomCLAPTest: they do little,
// and count what a host must not do.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <clap/clap.h>

namespace {

int g_files = 0;  // init() without its deinit()
int g_faults = 0; // what the host did wrong

const char *const kEffect[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
const char *const kInstrument[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, nullptr};

const clap_plugin_descriptor kPlugins[] = {
    {CLAP_VERSION, "test.gain", "Gain", "Test", "", "", "", "1.2", "", kEffect},
    {CLAP_VERSION, "test.synth", "Synth", "Test", "", "", "", "1.0", "",
     kInstrument},
    {CLAP_VERSION, "test.midi", "Old Synth", nullptr, "", "", "", "1.0", "",
     kInstrument}};

enum : clap_id { kGain = 7, kMode = 9, kHidden = 11, kLevel = 13 };

// What turning Mode to one of them does.
enum { kCallsBack = 1, kRestarts = 2, kFails = 3 };

struct Plugin {
  clap_plugin self{};
  const clap_host *host = nullptr;
  bool synth = false;
  bool old = false; // hears MIDI only
  bool active = false;
  bool processing = false;
  uint32_t most = 0;
  double gain = 1.0;
  int mode = 0;
  std::atomic<bool> says{false}; // that its gain moved, when it next may
  std::set<int> on;              // note ids, or keys
  float bend = 0.0f;
  float pressure = 0.0f;
  double quarter = 0.0;
  double tempo = 0.0;
  uint32_t width = 300;
  uint32_t height = 200;

  static Plugin &of(const clap_plugin *plugin) {
    return *static_cast<Plugin *>(plugin->plugin_data);
  }
  void expect(bool right) const {
    if (!right)
      ++g_faults;
  }
  void main() const {
    const auto *threads = static_cast<const clap_host_thread_check *>(
        host->get_extension(host, CLAP_EXT_THREAD_CHECK));
    expect(threads && threads->is_main_thread(host) &&
           !threads->is_audio_thread(host));
  }
  void audio() const {
    const auto *threads = static_cast<const clap_host_thread_check *>(
        host->get_extension(host, CLAP_EXT_THREAD_CHECK));
    expect(threads && threads->is_audio_thread(host));
  }

  void hear(const clap_event_header *event) {
    switch (event->type) {
    case CLAP_EVENT_PARAM_VALUE: {
      const auto &value =
          *reinterpret_cast<const clap_event_param_value *>(event);
      if (value.param_id == kGain) {
        expect(value.cookie == &gain || (!value.cookie && !active));
        gain = value.value;
      } else if (value.param_id == kMode) {
        mode = static_cast<int>(value.value);
        if (mode == kCallsBack)
          host->request_callback(host);
        else if (mode == kRestarts)
          host->request_restart(host);
      }
      break;
    }
    case CLAP_EVENT_NOTE_ON:
      expect(!old);
      on.insert(reinterpret_cast<const clap_event_note *>(event)->note_id);
      break;
    case CLAP_EVENT_NOTE_OFF:
      expect(!old);
      if (const int id =
              reinterpret_cast<const clap_event_note *>(event)->note_id;
          id < 0)
        on.clear();
      else
        on.erase(id);
      break;
    case CLAP_EVENT_NOTE_EXPRESSION:
      pressure = static_cast<float>(
          reinterpret_cast<const clap_event_note_expression *>(event)->value);
      break;
    case CLAP_EVENT_MIDI: {
      const auto &midi = *reinterpret_cast<const clap_event_midi *>(event);
      switch (midi.data[0] & 0xf0) {
      case 0x90:
        on.insert(midi.data[1]);
        break;
      case 0x80:
        on.erase(midi.data[1]);
        break;
      case 0xb0:
        if (midi.data[1] == 123)
          on.clear();
        break;
      case 0xe0:
        bend = static_cast<float>((midi.data[2] << 7 | midi.data[1]) - 8192) /
               8192.0f;
        break;
      default:
        break;
      }
      break;
    }
    default:
      break;
    }
  }

  void say(const clap_output_events *to) {
    if (!says.exchange(false))
      return;
    clap_event_param_value value{};
    value.header = {sizeof(value), 0, CLAP_CORE_EVENT_SPACE_ID,
                    CLAP_EVENT_PARAM_VALUE, 0};
    value.param_id = kGain;
    value.note_id = -1;
    value.port_index = value.channel = value.key = -1;
    value.value = gain;
    to->try_push(to, &value.header);
  }

  clap_process_status process(const clap_process *block) {
    audio();
    expect(active && processing && block->frames_count <= most);
    expect(block->audio_inputs_count == (synth ? 0u : 3u));
    expect(block->audio_outputs_count == (synth ? 1u : 2u));
    if (block->transport) {
      quarter = static_cast<double>(block->transport->song_pos_beats) /
                CLAP_BEATTIME_FACTOR;
      tempo = block->transport->tempo;
    }
    say(block->out_events);
    const uint32_t count = block->in_events->size(block->in_events);
    uint32_t at = 0;
    uint32_t before = 0;
    for (uint32_t f = 0; f < block->frames_count; ++f) {
      for (; at < count; ++at) {
        const auto *event = block->in_events->get(block->in_events, at);
        expect(event->time >= before);
        before = event->time;
        if (event->time > f)
          break;
        hear(event);
        // It plays what it hears.
        if (event->type == CLAP_EVENT_NOTE_ON ||
            event->type == CLAP_EVENT_NOTE_OFF ||
            event->type == CLAP_EVENT_MIDI)
          block->out_events->try_push(block->out_events, event);
      }
      for (int c = 0; c < 2; ++c) {
        float &out = block->audio_outputs[0].data32[c][f];
        if (synth)
          out = static_cast<float>(on.size()) + bend + pressure;
        else
          out = block->audio_inputs[0].data32[c][f] * static_cast<float>(gain) +
                block->audio_inputs[1].data32[0][f] +
                block->audio_inputs[2].data32[c][f] * 10.0f;
      }
      if (!synth) // the second bus
        for (uint32_t c = 0; c < block->audio_outputs[1].channel_count; ++c)
          block->audio_outputs[1].data32[c][f] = 100.0f;
    }
    return mode == kFails ? CLAP_PROCESS_ERROR : CLAP_PROCESS_CONTINUE;
  }

  static const void *extension(const clap_plugin *plugin, const char *id);
};

const void *Plugin::extension(const clap_plugin *plugin, const char *id) {
  static const clap_plugin_audio_ports ports{
      [](const clap_plugin *plugin, bool input) -> uint32_t {
        return of(plugin).synth ? (input ? 0 : 1) : (input ? 3 : 2);
      },
      [](const clap_plugin *, uint32_t index, bool input,
         clap_audio_port_info *info) {
        *info = {};
        info->id = index;
        info->channel_count = input && index == 1 ? 1 : 2;
        if (!input && index == 1)
          std::strncpy(info->name, "Direct", sizeof(info->name) - 1);
        if (input && index == 2)
          std::strncpy(info->name, "Extra", sizeof(info->name) - 1);
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
      }};
  static const clap_plugin_note_ports notes{
      [](const clap_plugin *, bool) -> uint32_t { return 1; },
      [](const clap_plugin *plugin, uint32_t, bool, clap_note_port_info *info) {
        *info = {};
        info->supported_dialects =
            CLAP_NOTE_DIALECT_MIDI |
            (of(plugin).old ? 0 : CLAP_NOTE_DIALECT_CLAP);
        return true;
      }};
  static const clap_plugin_params params{
      [](const clap_plugin *) -> uint32_t { return 4; },
      [](const clap_plugin *plugin, uint32_t index, clap_param_info *info) {
        *info = {};
        const auto set = [&](clap_id id, const char *name, double most,
                             uint32_t flags) {
          info->id = id;
          info->max_value = most;
          info->flags = flags;
          std::strncpy(info->name, name, sizeof(info->name) - 1);
        };
        switch (index) {
        case 0:
          set(kGain, "Gain", 2.0, CLAP_PARAM_IS_AUTOMATABLE);
          info->default_value = 1.0;
          info->cookie = &of(plugin).gain;
          std::strncpy(info->module, "Main", sizeof(info->module) - 1);
          return true;
        case 1:
          set(kMode, "Mode", 3.0, CLAP_PARAM_IS_STEPPED);
          return true;
        case 2:
          set(kHidden, "Hidden", 1.0, CLAP_PARAM_IS_HIDDEN);
          return true;
        case 3:
          set(kLevel, "Level", 1.0, CLAP_PARAM_IS_READONLY);
          return true;
        default:
          return false;
        }
      },
      [](const clap_plugin *plugin, clap_id id, double *value) {
        const Plugin &self = of(plugin);
        self.main();
        *value = id == kGain ? self.gain : id == kMode ? self.mode : 0.0;
        return true;
      },
      [](const clap_plugin *, clap_id id, double value, char *text,
         uint32_t room) {
        if (id != kGain)
          return false;
        const std::string made =
            std::to_string(static_cast<int>(value * 100)) + " %";
        std::strncpy(text, made.c_str(), room);
        return true;
      },
      [](const clap_plugin *, clap_id, const char *, double *) {
        return false;
      },
      [](const clap_plugin *plugin, const clap_input_events *in,
         const clap_output_events *out) {
        Plugin &self = of(plugin);
        if (self.active)
          self.audio();
        else
          self.main();
        for (uint32_t i = 0; i < in->size(in); ++i)
          self.hear(in->get(in, i));
        self.say(out);
      }};
  static const clap_plugin_latency latency{
      [](const clap_plugin *) -> uint32_t { return 64; }};
  static const clap_plugin_state state{
      [](const clap_plugin *plugin, const clap_ostream *stream) {
        of(plugin).main();
        const double gain = of(plugin).gain;
        // In two parts, as a stream may be written.
        const auto *from = reinterpret_cast<const char *>(&gain);
        return stream->write(stream, from, 3) == 3 &&
               stream->write(stream, from + 3, 5) == 5;
      },
      [](const clap_plugin *plugin, const clap_istream *stream) {
        double gain = 0.0;
        auto *to = reinterpret_cast<char *>(&gain);
        size_t size = 0;
        char more[16];
        while (true) {
          const int64_t read = stream->read(stream, more, sizeof(more));
          if (read < 0)
            return false;
          if (read == 0)
            break;
          if (size + static_cast<size_t>(read) > sizeof(gain))
            return false;
          std::memcpy(to + size, more, static_cast<size_t>(read));
          size += static_cast<size_t>(read);
        }
        if (size != sizeof(gain))
          return false;
        of(plugin).gain = gain;
        return true;
      }};
  static const clap_plugin_gui gui{
      [](const clap_plugin *, const char *, bool floating) {
        return !floating;
      },
      [](const clap_plugin *, const char **, bool *) { return false; },
      [](const clap_plugin *, const char *, bool floating) {
        return !floating;
      },
      [](const clap_plugin *) {},
      [](const clap_plugin *, double) { return false; },
      [](const clap_plugin *plugin, uint32_t *width, uint32_t *height) {
        *width = of(plugin).width;
        *height = of(plugin).height;
        return true;
      },
      [](const clap_plugin *) { return true; },
      [](const clap_plugin *, clap_gui_resize_hints *) { return false; },
      [](const clap_plugin *, uint32_t *width, uint32_t *height) {
        *width = std::max(*width, 200u); // and as high as it is wide
        *height = *width;
        return true;
      },
      [](const clap_plugin *plugin, uint32_t width, uint32_t height) {
        of(plugin).expect(width == height);
        of(plugin).width = width;
        of(plugin).height = height;
        return true;
      },
      [](const clap_plugin *plugin, const clap_window *window) {
        const clap_host *host = of(plugin).host;
        const auto *gui = static_cast<const clap_host_gui *>(
            host->get_extension(host, CLAP_EXT_GUI));
        gui->request_resize(host, 400, 300);
        return window->ptr != nullptr;
      },
      [](const clap_plugin *, const clap_window *) { return false; },
      [](const clap_plugin *, const char *) {},
      [](const clap_plugin *) { return true; },
      [](const clap_plugin *) { return true; }};
  const std::pair<const char *, const void *> known[] = {
      {CLAP_EXT_AUDIO_PORTS, &ports}, {CLAP_EXT_NOTE_PORTS, &notes},
      {CLAP_EXT_PARAMS, &params},     {CLAP_EXT_LATENCY, &latency},
      {CLAP_EXT_STATE, &state},       {CLAP_EXT_GUI, &gui}};
  if (of(plugin).synth && std::strcmp(id, CLAP_EXT_GUI) == 0)
    return nullptr;
  if (!of(plugin).synth && std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0)
    return nullptr;
  for (const auto &[name, extension] : known)
    if (std::strcmp(name, id) == 0)
      return extension;
  return nullptr;
}

const clap_plugin *create(const clap_plugin_factory *, const clap_host *host,
                          const char *id) {
  for (const clap_plugin_descriptor &each : kPlugins) {
    if (std::strcmp(each.id, id) != 0)
      continue;
    auto *made = new Plugin();
    made->host = host;
    made->synth = std::strcmp(id, "test.gain") != 0;
    made->old = std::strcmp(id, "test.midi") == 0;
    clap_plugin &self = made->self;
    self.desc = &each;
    self.plugin_data = made;
    self.init = [](const clap_plugin *) { return true; };
    self.destroy = [](const clap_plugin *plugin) {
      Plugin::of(plugin).main();
      Plugin::of(plugin).expect(!Plugin::of(plugin).active);
      delete &Plugin::of(plugin);
    };
    self.activate = [](const clap_plugin *plugin, double rate, uint32_t,
                       uint32_t most) {
      Plugin &self = Plugin::of(plugin);
      self.main();
      self.expect(!self.active && rate > 0.0);
      self.most = most;
      return self.active = true;
    };
    self.deactivate = [](const clap_plugin *plugin) {
      Plugin &self = Plugin::of(plugin);
      self.main();
      self.expect(self.active && !self.processing);
      self.active = false;
    };
    self.start_processing = [](const clap_plugin *plugin) {
      Plugin &self = Plugin::of(plugin);
      self.audio();
      self.expect(self.active && !self.processing);
      return self.processing = true;
    };
    self.stop_processing = [](const clap_plugin *plugin) {
      Plugin &self = Plugin::of(plugin);
      self.audio();
      self.expect(self.processing);
      self.processing = false;
    };
    self.reset = [](const clap_plugin *plugin) {
      Plugin &self = Plugin::of(plugin);
      self.audio();
      self.expect(self.active);
      self.on.clear();
    };
    self.process = [](const clap_plugin *plugin, const clap_process *block) {
      return Plugin::of(plugin).process(block);
    };
    self.get_extension = Plugin::extension;
    self.on_main_thread = [](const clap_plugin *plugin) {
      Plugin &self = Plugin::of(plugin);
      self.main();
      self.gain = 0.5;
      self.says = true;
      const auto *params = static_cast<const clap_host_params *>(
          self.host->get_extension(self.host, CLAP_EXT_PARAMS));
      params->request_flush(self.host);
      const auto *state = static_cast<const clap_host_state *>(
          self.host->get_extension(self.host, CLAP_EXT_STATE));
      state->mark_dirty(self.host);
    };
    return &self;
  }
  return nullptr;
}

const clap_plugin_factory kFactory{
    [](const clap_plugin_factory *) -> uint32_t { return 3; },
    [](const clap_plugin_factory *, uint32_t index) {
      return index < 3 ? &kPlugins[index] : nullptr;
    },
    create};

} // namespace

extern "C" {

CLAP_EXPORT int phTestFaults() { return g_faults; }
CLAP_EXPORT int phTestFiles() { return g_files; }

CLAP_EXPORT const clap_plugin_entry clap_entry{
    CLAP_VERSION,
    [](const char *path) {
      // Copies of it that are up to no good, by their names.
      if (path && std::strstr(path, "Crash.clap")) {
        std::printf("about to crash\n");
        std::fflush(stdout);
        std::abort();
      }
      while (path && std::strstr(path, "Hang.clap"))
        std::this_thread::sleep_for(std::chrono::seconds(1));
      ++g_files;
      return path != nullptr && *path != '\0';
    },
    [] { --g_files; },
    [](const char *id) -> const void * {
      return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &kFactory : nullptr;
    }};
}
