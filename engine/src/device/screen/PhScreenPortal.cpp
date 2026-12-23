#ifdef __linux__

#include "device/screen/PhScreenPortal.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <utility>

#include <dbus/dbus.h>
#include <unistd.h>

namespace {

constexpr const char *kPortal = "org.freedesktop.portal.Desktop";
constexpr const char *kPath = "/org/freedesktop/portal/desktop";
constexpr const char *kScreenCast = "org.freedesktop.portal.ScreenCast";
constexpr const char *kRequest = "org.freedesktop.portal.Request";
constexpr const char *kSession = "org.freedesktop.portal.Session";
// The portal may have to be started first.
constexpr std::chrono::seconds kReplyTime{25};

constexpr const char *kGone = "The desktop's bus went away.";
constexpr const char *kSenseless = "The desktop's answer makes no sense.";

// The portal's numbers.
constexpr uint32_t kMonitor = 1, kWindow = 2;
constexpr uint32_t kCursorHidden = 1, kCursorDrawn = 2;
constexpr uint32_t kUntilRevoked = 2;

struct MessageDelete {
  void operator()(DBusMessage *message) const { dbus_message_unref(message); }
};
using Message = std::unique_ptr<DBusMessage, MessageDelete>;

struct Error {
  DBusError error;
  Error() { dbus_error_init(&error); }
  ~Error() { dbus_error_free(&error); }
  Error(const Error &) = delete;
  Error &operator=(const Error &) = delete;
  std::string text() const { return error.message ? error.message : "?"; }
};

// Writes a dictionary of names and values, the last argument of each call.
class Options {
public:
  explicit Options(DBusMessage *message) {
    dbus_message_iter_init_append(message, &_whole);
    dbus_message_iter_open_container(&_whole, DBUS_TYPE_ARRAY, "{sv}",
                                     &_entries);
  }
  ~Options() { dbus_message_iter_close_container(&_whole, &_entries); }
  Options(const Options &) = delete;
  Options &operator=(const Options &) = delete;

  void add(const char *name, const std::string &value) {
    const char *text = value.c_str();
    put(name, DBUS_TYPE_STRING, "s", &text);
  }
  void add(const char *name, uint32_t value) {
    const dbus_uint32_t number = value;
    put(name, DBUS_TYPE_UINT32, "u", &number);
  }
  void add(const char *name, bool value) {
    const dbus_bool_t flag = value;
    put(name, DBUS_TYPE_BOOLEAN, "b", &flag);
  }

private:
  void put(const char *name, int type, const char *signature,
           const void *value) {
    DBusMessageIter entry, variant;
    dbus_message_iter_open_container(&_entries, DBUS_TYPE_DICT_ENTRY, nullptr,
                                     &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, signature,
                                     &variant);
    dbus_message_iter_append_basic(&variant, type, value);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(&_entries, &entry);
  }
  DBusMessageIter _whole, _entries;
};

// What a request was answered with, as far as it is asked for here.
struct Answer {
  uint32_t code = 2; // 0 done, 1 the person cancelled, 2 it ended otherwise
  std::map<std::string, std::string> texts;
  std::optional<uint32_t> node;
};

std::string textAt(DBusMessageIter *at) {
  const int type = dbus_message_iter_get_arg_type(at);
  if (type != DBUS_TYPE_STRING && type != DBUS_TYPE_OBJECT_PATH)
    return {};
  const char *text = nullptr;
  dbus_message_iter_get_basic(at, &text);
  return text ? text : "";
}

Answer read(DBusMessage *message) {
  Answer answer;
  DBusMessageIter at;
  if (!dbus_message_iter_init(message, &at) ||
      dbus_message_iter_get_arg_type(&at) != DBUS_TYPE_UINT32)
    return answer;
  dbus_uint32_t code = 2;
  dbus_message_iter_get_basic(&at, &code);
  answer.code = code;
  if (!dbus_message_iter_next(&at) ||
      dbus_message_iter_get_arg_type(&at) != DBUS_TYPE_ARRAY)
    return answer;
  DBusMessageIter entries;
  for (dbus_message_iter_recurse(&at, &entries);
       dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY;
       dbus_message_iter_next(&entries)) {
    DBusMessageIter entry, value;
    dbus_message_iter_recurse(&entries, &entry);
    const std::string name = textAt(&entry);
    if (!dbus_message_iter_next(&entry) ||
        dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT)
      continue;
    dbus_message_iter_recurse(&entry, &value);
    if (name == "streams" &&
        dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_ARRAY) {
      // Of a(ua{sv}) the first: one is all that was asked for.
      DBusMessageIter streams, stream;
      dbus_message_iter_recurse(&value, &streams);
      if (dbus_message_iter_get_arg_type(&streams) != DBUS_TYPE_STRUCT)
        continue;
      dbus_message_iter_recurse(&streams, &stream);
      if (dbus_message_iter_get_arg_type(&stream) != DBUS_TYPE_UINT32)
        continue;
      dbus_uint32_t node = 0;
      dbus_message_iter_get_basic(&stream, &node);
      answer.node = node;
    } else if (std::string text = textAt(&value); !text.empty()) {
      answer.texts[name] = std::move(text);
    }
  }
  return answer;
}

std::string nextName() {
  static std::atomic<unsigned> count{0};
  return std::format("phantom_{}_{}", getpid(), ++count);
}

} // namespace

struct PhScreenPortal::Impl {
  DBusConnection *bus = nullptr;
  std::string session;
  std::string token;
  uint32_t node = 0;
  bool closed = false;
  std::deque<Message> others; // came while something else was waited for

  ~Impl() {
    if (!bus)
      return;
    if (!session.empty() && !closed) {
      Message message(dbus_message_new_method_call(kPortal, session.c_str(),
                                                   kSession, "Close"));
      dbus_message_set_no_reply(message.get(), true);
      dbus_connection_send(bus, message.get(), nullptr);
      dbus_connection_flush(bus);
    }
    others.clear();
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
  }

  bool connect(std::string &why) {
    dbus_threads_init_default();
    Error error;
    // Of our own: SDL and GStreamer have the shared one.
    bus = dbus_bus_get_private(DBUS_BUS_SESSION, &error.error);
    if (!bus) {
      why = std::format("No desktop to ask for a screen: {}.", error.text());
      return false;
    }
    dbus_connection_set_exit_on_disconnect(bus, false);
    for (const char *signal : {"type='signal',member='Response',interface="
                               "'org.freedesktop.portal.Request'",
                               "type='signal',member='Closed',interface="
                               "'org.freedesktop.portal.Session'"})
      dbus_bus_add_match(bus, signal, nullptr);
    return true;
  }

  Message call(const char *method) const {
    return Message(
        dbus_message_new_method_call(kPortal, kPath, kScreenCast, method));
  }
  // Sends one and waits for its answer. Null without a reason when `waiting`
  // ended it. What else comes meanwhile stays in `others`: the signal a
  // request is answered with may be ahead of the reply to it.
  Message reply(const Message &message, const std::function<bool()> &waiting,
                std::string &why) {
    dbus_uint32_t serial = 0;
    dbus_connection_send(bus, message.get(), &serial);
    const auto until = std::chrono::steady_clock::now() + kReplyTime;
    while (waiting()) {
      while (Message came{dbus_connection_pop_message(bus)}) {
        if (dbus_message_get_reply_serial(came.get()) != serial) {
          others.push_back(std::move(came));
          continue;
        }
        Error error;
        if (!dbus_set_error_from_message(&error.error, came.get()))
          return came;
        const auto is = [&](const char *name) {
          return dbus_error_has_name(&error.error, name);
        };
        why = is(DBUS_ERROR_SERVICE_UNKNOWN) || is(DBUS_ERROR_UNKNOWN_METHOD) ||
                      is(DBUS_ERROR_UNKNOWN_INTERFACE) ||
                      is(DBUS_ERROR_UNKNOWN_OBJECT)
                  ? "This desktop does not let its screens be captured: it has "
                    "no xdg-desktop-portal, or one without screen casts."
                  : std::format("The desktop would not have it: {}",
                                error.text());
        return nullptr;
      }
      if (!dbus_connection_read_write(bus, 50)) {
        why = kGone;
        return nullptr;
      }
      if (std::chrono::steady_clock::now() > until) {
        why = "The desktop does not answer.";
        return nullptr;
      }
    }
    return nullptr;
  }

  Message next() {
    if (others.empty())
      return Message(dbus_connection_pop_message(bus));
    Message first = std::move(others.front());
    others.pop_front();
    return first;
  }

  uint32_t number(const char *property, const std::function<bool()> &waiting) {
    Message message(dbus_message_new_method_call(
        kPortal, kPath, "org.freedesktop.DBus.Properties", "Get"));
    dbus_message_append_args(message.get(), DBUS_TYPE_STRING, &kScreenCast,
                             DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID);
    std::string ignored;
    const Message answer = reply(message, waiting, ignored);
    DBusMessageIter at, value;
    if (!answer || !dbus_message_iter_init(answer.get(), &at) ||
        dbus_message_iter_get_arg_type(&at) != DBUS_TYPE_VARIANT)
      return 0;
    dbus_message_iter_recurse(&at, &value);
    dbus_uint32_t number = 0;
    if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_UINT32)
      dbus_message_iter_get_basic(&value, &number);
    return number;
  }

  // Sends one that is answered later, by a signal, and waits for that.
  std::optional<Answer> request(const Message &message,
                                const std::function<bool()> &waiting,
                                std::string &why) {
    const Message handle = reply(message, waiting, why);
    if (!handle)
      return std::nullopt;
    const char *path = nullptr;
    if (!dbus_message_get_args(handle.get(), nullptr, DBUS_TYPE_OBJECT_PATH,
                               &path, DBUS_TYPE_INVALID)) {
      why = kSenseless;
      return std::nullopt;
    }
    while (waiting()) {
      while (const Message signal = next()) {
        if (dbus_message_is_signal(signal.get(), kRequest, "Response") &&
            dbus_message_has_path(signal.get(), path))
          return read(signal.get());
        note(signal.get());
      }
      if (closed) {
        why = "The desktop ended the capture.";
        return std::nullopt;
      }
      if (!dbus_connection_read_write(bus, 50)) {
        why = kGone;
        return std::nullopt;
      }
    }
    // Takes the question off the screen.
    Message close(
        dbus_message_new_method_call(kPortal, path, kRequest, "Close"));
    dbus_message_set_no_reply(close.get(), true);
    dbus_connection_send(bus, close.get(), nullptr);
    return std::nullopt;
  }

  void note(DBusMessage *signal) {
    if (dbus_message_is_signal(signal, DBUS_INTERFACE_LOCAL, "Disconnected") ||
        (!session.empty() &&
         dbus_message_is_signal(signal, kSession, "Closed") &&
         dbus_message_has_path(signal, session.c_str())))
      closed = true;
  }
};

PhScreenPortal::PhScreenPortal(std::unique_ptr<Impl> impl)
    : _impl(std::move(impl)) {}
PhScreenPortal::~PhScreenPortal() = default;

std::string PhScreenPortal::token() const { return _impl->token; }
uint32_t PhScreenPortal::node() const { return _impl->node; }

std::shared_ptr<PhScreenPortal>
PhScreenPortal::ask(const PhScreenCapture::Request &request,
                    const std::function<bool()> &waiting, std::string &why) {
  auto impl = std::make_unique<Impl>();
  if (!impl->connect(why))
    return nullptr;
  // Done, or the reason it is not: none when it was the person's.
  const auto done = [&](const std::optional<Answer> &answer) {
    if (answer && answer->code > 1)
      why = "The desktop ended the question.";
    return answer && answer->code == 0;
  };

  const Message create = impl->call("CreateSession");
  {
    Options options(create.get());
    options.add("handle_token", nextName());
    options.add("session_handle_token", nextName());
  }
  auto answer = impl->request(create, waiting, why);
  if (!done(answer))
    return nullptr;
  impl->session = answer->texts["session_handle"];
  if (impl->session.empty()) {
    why = kSenseless;
    return nullptr;
  }

  const char *session = impl->session.c_str();
  const uint32_t kinds = impl->number("AvailableSourceTypes", waiting);
  const uint32_t cursors = impl->number("AvailableCursorModes", waiting);
  const uint32_t version = impl->number("version", waiting);
  const Message select = impl->call("SelectSources");
  dbus_message_append_args(select.get(), DBUS_TYPE_OBJECT_PATH, &session,
                           DBUS_TYPE_INVALID);
  {
    Options options(select.get());
    options.add("handle_token", nextName());
    if (const uint32_t wanted = kinds & (kMonitor | kWindow))
      options.add("types", wanted);
    options.add("multiple", false);
    if (const uint32_t mode = request.cursor ? kCursorDrawn : kCursorHidden;
        cursors & mode)
      options.add("cursor_mode", mode);
    // A mode or a token an older one does not know is refused.
    if (version >= 4) {
      options.add("persist_mode", kUntilRevoked);
      if (!request.token.empty())
        options.add("restore_token", request.token);
    }
  }
  if (!done(impl->request(select, waiting, why)))
    return nullptr;

  const Message start = impl->call("Start");
  const char *noWindow = "";
  dbus_message_append_args(start.get(), DBUS_TYPE_OBJECT_PATH, &session,
                           DBUS_TYPE_STRING, &noWindow, DBUS_TYPE_INVALID);
  {
    Options options(start.get());
    options.add("handle_token", nextName());
  }
  answer = impl->request(start, waiting, why);
  if (!done(answer))
    return nullptr;
  if (!answer->node) {
    why = "The desktop let something be captured, but gave nothing.";
    return nullptr;
  }
  impl->node = *answer->node;
  impl->token = answer->texts["restore_token"];
  return std::shared_ptr<PhScreenPortal>(new PhScreenPortal(std::move(impl)));
}

int PhScreenPortal::openRemote(std::string &why) {
  const Message message = _impl->call("OpenPipeWireRemote");
  const char *session = _impl->session.c_str();
  dbus_message_append_args(message.get(), DBUS_TYPE_OBJECT_PATH, &session,
                           DBUS_TYPE_INVALID);
  {
    const Options none(message.get());
  }
  const Message answer = _impl->reply(message, [] { return true; }, why);
  if (!answer)
    return -1;
  int remote = -1;
  if (!dbus_message_get_args(answer.get(), nullptr, DBUS_TYPE_UNIX_FD, &remote,
                             DBUS_TYPE_INVALID)) {
    why = kSenseless;
    return -1;
  }
  return remote;
}

bool PhScreenPortal::isClosed() {
  if (!dbus_connection_read_write(_impl->bus, 0))
    _impl->closed = true;
  while (const Message signal = _impl->next())
    _impl->note(signal.get());
  return _impl->closed;
}

#endif
