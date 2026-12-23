#ifdef __linux__

#include "PhFakeDesktop.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using namespace std::chrono_literals;

constexpr int kWidth = 64, kHeight = 48;

// The machine's library, as the engine opens it.
void *pipeWire() {
  static void *const library = dlopen("libpipewire-0.3.so.0", RTLD_NOW);
  return library;
}
#define PW(name) reinterpret_cast<decltype(&::name)>(dlsym(pipeWire(), #name))

bool until(const std::function<bool()> &done,
           std::chrono::milliseconds most = 5000ms) {
  const auto end = std::chrono::steady_clock::now() + most;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

// A program that ends with the test. Its output goes to `log`.
pid_t start(const std::vector<std::string> &arguments,
            const std::filesystem::path &log) {
  std::vector<char *> list;
  for (const auto &argument : arguments)
    list.push_back(const_cast<char *>(argument.c_str()));
  list.push_back(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (FILE *to = std::fopen(log.c_str(), "w")) {
      dup2(fileno(to), 1);
      dup2(fileno(to), 2);
    }
    execvp(list[0], list.data());
    _exit(127);
  }
  return child;
}
bool runs(pid_t child) {
  return child > 0 && waitpid(child, nullptr, WNOHANG) == 0;
}
void stop(pid_t child) {
  if (child <= 0)
    return;
  kill(child, SIGTERM);
  waitpid(child, nullptr, 0);
}

constexpr const char *kSession = "org.freedesktop.portal.Session";
constexpr const char *kRequest = "org.freedesktop.portal.Request";

// The values of a dictionary of names, the ones that are text or numbers.
struct Options {
  std::map<std::string, std::string> texts;
  std::map<std::string, uint32_t> numbers;
};
Options optionsAt(DBusMessageIter *at) {
  Options options;
  DBusMessageIter entries;
  if (dbus_message_iter_get_arg_type(at) != DBUS_TYPE_ARRAY)
    return options;
  for (dbus_message_iter_recurse(at, &entries);
       dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY;
       dbus_message_iter_next(&entries)) {
    DBusMessageIter entry, value;
    dbus_message_iter_recurse(&entries, &entry);
    const char *name = nullptr;
    dbus_message_iter_get_basic(&entry, &name);
    dbus_message_iter_next(&entry);
    dbus_message_iter_recurse(&entry, &value);
    if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING) {
      const char *text = nullptr;
      dbus_message_iter_get_basic(&value, &text);
      options.texts[name] = text;
    } else {
      dbus_uint32_t number = 0;
      dbus_message_iter_get_basic(&value, &number);
      options.numbers[name] = number;
    }
  }
  return options;
}

void putText(DBusMessageIter *entries, const char *name,
             const std::string &text) {
  DBusMessageIter entry, variant;
  const char *value = text.c_str();
  dbus_message_iter_open_container(entries, DBUS_TYPE_DICT_ENTRY, nullptr,
                                   &entry);
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
  dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
  dbus_message_iter_close_container(&entry, &variant);
  dbus_message_iter_close_container(entries, &entry);
}

} // namespace

struct PhFakeDesktop::Impl {
  std::string missing;
  std::filesystem::path folder;
  pid_t busDaemon = -1, pipeWireDaemon = -1;

  mutable std::mutex mutex;
  Person person = Person::Chooses;
  bool remembers = true;
  int asked = 0;
  std::string open; // the request whose window is open
  std::vector<std::string> sessions;
  std::map<std::string, std::string> restores; // session -> token given
  uint32_t cursor = 0;
  std::string token;
  bool ending = false;

  std::jthread portal;

  // The screen.
  std::jthread screen;
  std::atomic<uint32_t> node{0};
  pw_main_loop *loop = nullptr;
  pw_core *core = nullptr;
  pw_stream *stream = nullptr;
  spa_hook streamHook{}, registryHook{};
  spa_video_info_raw format{};
  std::atomic<bool> streaming{false};
  std::optional<Picture> next; // under mutex

  bool startBus() {
    const auto config = folder / "bus.conf";
    std::ofstream(config)
        << "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus "
           "Configuration 1.0//EN\" "
           "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">"
        << "<busconfig><type>session</type><listen>unix:path="
        << (folder / "bus").string()
        << "</listen><auth>EXTERNAL</auth><policy context=\"default\">"
           "<allow send_destination=\"*\" eavesdrop=\"true\"/>"
           "<allow eavesdrop=\"true\"/><allow own=\"*\"/></policy>"
           "</busconfig>";
    busDaemon = start({"dbus-daemon", "--nofork", "--nopidfile",
                       "--config-file=" + config.string()},
                      folder / "bus.log");
    until([&] {
      return !runs(busDaemon) || std::filesystem::exists(folder / "bus");
    });
    return runs(busDaemon);
  }

  bool startPipeWire() {
    const auto config = folder / "pw.conf";
    std::ofstream(config) << R"(
context.properties = { core.daemon = true core.name = pipewire-0
  support.dbus = false }
context.spa-libs = { support.* = support/libspa-support
  video.convert.* = videoconvert/libspa-videoconvert
  audio.convert.* = audioconvert/libspa-audioconvert }
context.modules = [
  { name = libpipewire-module-protocol-native }
  { name = libpipewire-module-metadata }
  { name = libpipewire-module-spa-node-factory }
  { name = libpipewire-module-client-node }
  { name = libpipewire-module-access }
  { name = libpipewire-module-adapter }
  { name = libpipewire-module-link-factory }
]
)";
    setenv("PIPEWIRE_RUNTIME_DIR", folder.c_str(), 1);
    pipeWireDaemon =
        start({"pipewire", "-c", config.string()}, folder / "pw.log");
    until([&] {
      return !runs(pipeWireDaemon) ||
             std::filesystem::exists(folder / "pipewire-0");
    });
    return runs(pipeWireDaemon);
  }

  // ── The portal ─────────────────────────────────────────────────────────

  static void respond(DBusConnection *bus, const std::string &request,
                      const std::string &to, uint32_t code,
                      const std::function<void(DBusMessageIter *)> &results) {
    DBusMessage *signal =
        dbus_message_new_signal(request.c_str(), kRequest, "Response");
    dbus_message_set_destination(signal, to.c_str());
    DBusMessageIter at, entries;
    dbus_message_iter_init_append(signal, &at);
    const dbus_uint32_t number = code;
    dbus_message_iter_append_basic(&at, DBUS_TYPE_UINT32, &number);
    dbus_message_iter_open_container(&at, DBUS_TYPE_ARRAY, "{sv}", &entries);
    if (results)
      results(&entries);
    dbus_message_iter_close_container(&at, &entries);
    dbus_connection_send(bus, signal, nullptr);
    dbus_message_unref(signal);
  }

  void answer(DBusConnection *bus, DBusMessage *message) {
    const std::string member = dbus_message_get_member(message);
    const std::string from = dbus_message_get_sender(message);
    const std::string path = dbus_message_get_path(message);
    DBusMessageIter at;
    dbus_message_iter_init(message, &at);
    DBusMessage *reply = dbus_message_new_method_return(message);
    const auto send = [&] {
      dbus_connection_send(bus, reply, nullptr);
      dbus_message_unref(reply);
    };

    if (member == "Get") {
      const char *interface = nullptr, *name = nullptr;
      dbus_message_get_args(message, nullptr, DBUS_TYPE_STRING, &interface,
                            DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
      const dbus_uint32_t number = std::string(name) == "version" ? 5 : 7;
      DBusMessageIter out, variant;
      dbus_message_iter_init_append(reply, &out);
      dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "u", &variant);
      dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &number);
      dbus_message_iter_close_container(&out, &variant);
      return send();
    }
    if (member == "Close") {
      std::lock_guard lock(mutex);
      std::erase(sessions, path);
      if (open == path)
        open.clear();
      return send();
    }
    if (member == "OpenPipeWireRemote") {
      const int remote = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      std::strncpy(address.sun_path, (folder / "pipewire-0").c_str(),
                   sizeof(address.sun_path) - 1);
      connect(remote, reinterpret_cast<sockaddr *>(&address), sizeof(address));
      dbus_message_append_args(reply, DBUS_TYPE_UNIX_FD, &remote,
                               DBUS_TYPE_INVALID);
      close(remote); // the message has its own
      return send();
    }

    // The rest are answered later, by a signal of a request.
    std::string session;
    if (member != "CreateSession") {
      const char *text = nullptr;
      dbus_message_iter_get_basic(&at, &text);
      session = text;
      dbus_message_iter_next(&at);
      if (member == "Start")
        dbus_message_iter_next(&at); // the window it is asked from
    }
    Options options = optionsAt(&at);
    std::string client = from.substr(1);
    std::ranges::replace(client, '.', '_');
    const std::string request =
        std::format("/org/freedesktop/portal/desktop/request/{}/{}", client,
                    options.texts["handle_token"]);
    const char *handle = request.c_str();
    dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &handle,
                             DBUS_TYPE_INVALID);

    if (member == "CreateSession") {
      send();
      const std::string made =
          std::format("/org/freedesktop/portal/desktop/session/{}/{}", client,
                      options.texts["session_handle_token"]);
      return respond(bus, request, from, 0, [&](DBusMessageIter *entries) {
        putText(entries, "session_handle", made);
      });
    }
    if (member == "SelectSources") {
      {
        std::lock_guard lock(mutex);
        cursor = options.numbers["cursor_mode"];
        restores[session] = options.texts["restore_token"];
      }
      // Ahead of its reply, which the real one may do as well.
      respond(bus, request, from, 0, {});
      return send();
    }
    send(); // Start
    std::unique_lock lock(mutex);
    // A token is good once.
    const std::string given = std::exchange(restores[session], {});
    Person does = Person::Chooses;
    if (given.empty() || given != std::exchange(token, {})) {
      ++asked;
      does = person;
    }
    if (does == Person::Thinks) {
      open = request;
      return;
    }
    if (does == Person::Cancels)
      return respond(bus, request, from, 1, {});
    static int count = 0;
    if (remembers)
      token = std::format("token {}", ++count);
    sessions.push_back(session);
    respond(bus, request, from, 0, [&](DBusMessageIter *entries) {
      if (remembers)
        putText(entries, "restore_token", token);
      DBusMessageIter entry, variant, streams, stream, none;
      const char *name = "streams";
      const dbus_uint32_t number = node;
      dbus_message_iter_open_container(entries, DBUS_TYPE_DICT_ENTRY, nullptr,
                                       &entry);
      dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
      dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(ua{sv})",
                                       &variant);
      dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "(ua{sv})",
                                       &streams);
      dbus_message_iter_open_container(&streams, DBUS_TYPE_STRUCT, nullptr,
                                       &stream);
      dbus_message_iter_append_basic(&stream, DBUS_TYPE_UINT32, &number);
      dbus_message_iter_open_container(&stream, DBUS_TYPE_ARRAY, "{sv}", &none);
      dbus_message_iter_close_container(&stream, &none);
      dbus_message_iter_close_container(&streams, &stream);
      dbus_message_iter_close_container(&variant, &streams);
      dbus_message_iter_close_container(&entry, &variant);
      dbus_message_iter_close_container(entries, &entry);
    });
  }

  // A program that went: what it asked for goes with it, as on a real desktop,
  // whether or not its last messages got here.
  void forget(DBusMessage *message) {
    const char *name = nullptr, *before = nullptr, *now = nullptr;
    if (!dbus_message_get_args(message, nullptr, DBUS_TYPE_STRING, &name,
                               DBUS_TYPE_STRING, &before, DBUS_TYPE_STRING,
                               &now, DBUS_TYPE_INVALID) ||
        *now || *name != ':')
      return;
    std::string client = std::string("/") + (name + 1) + "/";
    std::ranges::replace(client, '.', '_');
    const auto its = [&](const std::string &path) {
      return path.find(client) != std::string::npos;
    };
    std::lock_guard lock(mutex);
    std::erase_if(sessions, its);
    if (its(open))
      open.clear();
  }

  void runPortal(std::stop_token stopping, DBusConnection *bus) {
    while (!stopping.stop_requested()) {
      dbus_connection_read_write(bus, 5);
      while (DBusMessage *message = dbus_connection_pop_message(bus)) {
        if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_CALL)
          answer(bus, message);
        else if (dbus_message_is_signal(message, DBUS_INTERFACE_DBUS,
                                        "NameOwnerChanged"))
          forget(message);
        dbus_message_unref(message);
      }
      std::lock_guard lock(mutex);
      if (std::exchange(ending, false)) {
        for (const auto &session : std::exchange(sessions, {})) {
          DBusMessage *signal =
              dbus_message_new_signal(session.c_str(), kSession, "Closed");
          dbus_connection_send(bus, signal, nullptr);
          dbus_message_unref(signal);
        }
      }
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
  }

  bool startPortal() {
    const std::string address = "unix:path=" + (folder / "bus").string();
    setenv("DBUS_SESSION_BUS_ADDRESS", address.c_str(), 1);
    dbus_threads_init_default();
    DBusConnection *bus =
        dbus_connection_open_private(address.c_str(), nullptr);
    if (!bus || !dbus_bus_register(bus, nullptr) ||
        dbus_bus_request_name(bus, "org.freedesktop.portal.Desktop", 0,
                              nullptr) < 0)
      return false;
    dbus_connection_set_exit_on_disconnect(bus, false);
    dbus_bus_add_match(bus, "type='signal',member='NameOwnerChanged'", nullptr);
    portal = std::jthread(
        [this, bus](std::stop_token stopping) { runPortal(stopping, bus); });
    return true;
  }

  // ── The screen ─────────────────────────────────────────────────────────

  void draw() {
    std::lock_guard lock(mutex);
    if (!next || !streaming)
      return;
    pw_buffer *buffer = PW(pw_stream_dequeue_buffer)(stream);
    if (!buffer)
      return; // again the next time
    const Picture picture = *std::exchange(next, std::nullopt);
    spa_data &data = buffer->buffer->datas[0];
    auto *pixels = static_cast<uint8_t *>(data.data);
    const bool blueFirst = format.format == SPA_VIDEO_FORMAT_BGRx ||
                           format.format == SPA_VIDEO_FORMAT_BGRA;
    const int width = picture.width ? picture.width : kWidth;
    const int height = picture.height ? picture.height : kHeight;
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x) {
        uint8_t *pixel = pixels + (y * kWidth + x) * 4;
        const bool within = x >= picture.x && x < picture.x + width &&
                            y >= picture.y && y < picture.y + height;
        const bool first = x == picture.x && y == picture.y;
        const uint8_t red = first ? 255 : within ? picture.red : 1;
        const uint8_t green = first ? 255 : within ? picture.green : 1;
        const uint8_t blue = first ? 255 : within ? picture.blue : 1;
        pixel[0] = blueFirst ? blue : red;
        pixel[1] = green;
        pixel[2] = blueFirst ? red : blue;
        pixel[3] = 0; // what there is of it means nothing
      }
    data.chunk->offset = 0;
    data.chunk->stride = kWidth * 4;
    data.chunk->size = kWidth * kHeight * 4;
    data.chunk->flags = 0;
    if (auto *region = static_cast<spa_meta_region *>(spa_buffer_find_meta_data(
            buffer->buffer, SPA_META_VideoCrop, sizeof(spa_meta_region)))) {
      region->region.position = {picture.x, picture.y};
      region->region.size = {static_cast<uint32_t>(width),
                             static_cast<uint32_t>(height)};
    }
    PW(pw_stream_queue_buffer)(stream, buffer);
  }

  bool startScreen() {
    PW(pw_init)(nullptr, nullptr);
    loop = PW(pw_main_loop_new)(nullptr);
    pw_context *context =
        PW(pw_context_new)(PW(pw_main_loop_get_loop)(loop), nullptr, 0);
    core = context ? PW(pw_context_connect)(context, nullptr, 0) : nullptr;
    if (!core)
      return false;

    // Whoever comes to capture is connected to it, which is the business of a
    // session manager; there is none here.
    static const pw_registry_events registryEvents = [] {
      pw_registry_events events{};
      events.version = PW_VERSION_REGISTRY_EVENTS;
      events.global = [](void *self, uint32_t id, uint32_t, const char *type,
                         uint32_t, const spa_dict *properties) {
        auto &me = *static_cast<Impl *>(self);
        if (std::strcmp(type, PW_TYPE_INTERFACE_Port) != 0 || !properties)
          return;
        const char *owner = spa_dict_lookup(properties, PW_KEY_NODE_ID);
        const char *direction =
            spa_dict_lookup(properties, PW_KEY_PORT_DIRECTION);
        if (!owner || !direction || std::strcmp(direction, "in") != 0)
          return;
        const std::string output = std::to_string(me.node.load());
        const std::string port = std::to_string(id);
        const spa_dict_item items[] = {
            {PW_KEY_LINK_OUTPUT_NODE, output.c_str()},
            {PW_KEY_LINK_INPUT_NODE, owner},
            {PW_KEY_LINK_INPUT_PORT, port.c_str()}};
        const spa_dict link = SPA_DICT_INIT_ARRAY(items);
        pw_core_create_object(me.core, "link-factory", PW_TYPE_INTERFACE_Link,
                              PW_VERSION_LINK, &link, 0);
      };
      return events;
    }();
    pw_registry *registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(registry, &registryHook, &registryEvents, this);

    stream = PW(pw_stream_new)(
        core, "a screen",
        PW(pw_properties_new_string)("media.class=Video/Source"));
    static const pw_stream_events events = [] {
      pw_stream_events made{};
      made.version = PW_VERSION_STREAM_EVENTS;
      made.state_changed = [](void *self, pw_stream_state, pw_stream_state now,
                              const char *) {
        auto &me = *static_cast<Impl *>(self);
        me.node = PW(pw_stream_get_node_id)(me.stream);
        me.streaming = now == PW_STREAM_STATE_STREAMING;
      };
      made.param_changed = [](void *self, uint32_t id, const spa_pod *param) {
        auto &me = *static_cast<Impl *>(self);
        if (!param || id != SPA_PARAM_Format)
          return;
        spa_format_video_raw_parse(param, &me.format);
        uint8_t room[1024];
        spa_pod_builder builder;
        spa_pod_builder_init(&builder, room, sizeof(room));
        const spa_pod *params[] = {
            static_cast<spa_pod *>(spa_pod_builder_add_object(
                &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
                SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(8, 2, 16),
                SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
                SPA_PARAM_BUFFERS_size, SPA_POD_Int(kWidth * kHeight * 4),
                SPA_PARAM_BUFFERS_stride, SPA_POD_Int(kWidth * 4))),
            static_cast<spa_pod *>(spa_pod_builder_add_object(
                &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
                SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoCrop),
                SPA_PARAM_META_size,
                SPA_POD_Int(static_cast<int>(sizeof(spa_meta_region)))))};
        PW(pw_stream_update_params)(me.stream, params, 2);
      };
      return made;
    }();
    PW(pw_stream_add_listener)(stream, &streamHook, &events, this);
    uint8_t room[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, room, sizeof(room));
    const spa_rectangle size = SPA_RECTANGLE(kWidth, kHeight);
    const spa_fraction none = SPA_FRACTION(0, 1), most = SPA_FRACTION(60, 1);
    const spa_pod *offered = static_cast<spa_pod *>(spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_BGRx),
        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&none),
        SPA_FORMAT_VIDEO_maxFramerate,
        SPA_POD_CHOICE_RANGE_Fraction(&most, &none, &most)));
    PW(pw_stream_connect)(
        stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_DRIVER |
                                     PW_STREAM_FLAG_MAP_BUFFERS),
        &offered, 1);
    screen = std::jthread([this, context](std::stop_token stopping) {
      pw_loop *turns = PW(pw_main_loop_get_loop)(loop);
      pw_loop_enter(turns);
      while (!stopping.stop_requested()) {
        pw_loop_iterate(turns, 2);
        draw();
      }
      pw_loop_leave(turns);
      PW(pw_stream_destroy)(stream);
      PW(pw_core_disconnect)(core);
      PW(pw_context_destroy)(context);
      PW(pw_main_loop_destroy)(loop);
    });
    return until([&] { return node != 0 && node != PW_ID_ANY; });
  }
};

PhFakeDesktop::PhFakeDesktop() : _impl(std::make_unique<Impl>()) {
  // Of the process: libdbus asks where the bus is only once.
  _impl->folder = std::filesystem::temp_directory_path() /
                  std::format("PhFakeDesktop-{}", getpid());
  std::filesystem::create_directories(_impl->folder);
  if (!pipeWire())
    _impl->missing = "no libpipewire-0.3 here";
  else if (!_impl->startBus())
    _impl->missing = "no dbus-daemon that starts here";
  else if (!_impl->startPipeWire())
    _impl->missing = "no pipewire that starts here";
  else if (!_impl->startPortal())
    _impl->missing = "the fake portal does not start";
  else if (!_impl->startScreen())
    _impl->missing = "the fake screen does not start";
}

PhFakeDesktop::~PhFakeDesktop() {
  _impl->screen = {};
  _impl->portal = {};
  stop(_impl->pipeWireDaemon);
  stop(_impl->busDaemon);
  std::error_code ignored;
  std::filesystem::remove_all(_impl->folder, ignored);
}

const std::string &PhFakeDesktop::missing() const { return _impl->missing; }

void PhFakeDesktop::setPerson(Person person) {
  std::lock_guard lock(_impl->mutex);
  _impl->person = person;
}
int PhFakeDesktop::timesAsked() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->asked;
}
bool PhFakeDesktop::isAsking() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->open.empty();
}
int PhFakeDesktop::sessions() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->sessions.size());
}
uint32_t PhFakeDesktop::cursorMode() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor;
}
void PhFakeDesktop::setRemembers(bool remembers) {
  std::lock_guard lock(_impl->mutex);
  _impl->remembers = remembers;
}
void PhFakeDesktop::endSessions() {
  std::lock_guard lock(_impl->mutex);
  _impl->ending = true;
}

bool PhFakeDesktop::show(const Picture &picture) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->next = picture;
  }
  return until([&] {
    std::lock_guard lock(_impl->mutex);
    return !_impl->next;
  });
}

#endif
