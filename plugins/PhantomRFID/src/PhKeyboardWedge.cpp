#include "PhKeyboardWedge.hpp"

#include <core/PhLog.hpp>
#include "PhIso14443a.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <thread>

#ifdef __linux__
#include <cstring>
#include <filesystem>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {

// How long a silence means the card has gone.
//
// ⚠️ A wedge reports a tap, not a presence: most emit one line per card and
// then say nothing while the card still lies on the reader. So this is not
// really "the card left" but "nothing more has been typed", and a graph will
// see a removal about a second after every read. There is nothing in the
// stream to do better with.
constexpr auto kSilenceMeansGone = std::chrono::milliseconds(1000);
constexpr auto kPollInterval = std::chrono::milliseconds(20);

// Digits, and the keys that end a line. Nothing else is meaningful: these
// readers are configurable and may be set to send a prefix or a trailing tab.
char characterFor(int code, bool shifted) {
  (void)shifted;
#ifdef __linux__
  switch (code) {
  case KEY_1:
    return '1';
  case KEY_2:
    return '2';
  case KEY_3:
    return '3';
  case KEY_4:
    return '4';
  case KEY_5:
    return '5';
  case KEY_6:
    return '6';
  case KEY_7:
    return '7';
  case KEY_8:
    return '8';
  case KEY_9:
    return '9';
  case KEY_0:
    return '0';
  case KEY_KP1:
    return '1';
  case KEY_KP2:
    return '2';
  case KEY_KP3:
    return '3';
  case KEY_KP4:
    return '4';
  case KEY_KP5:
    return '5';
  case KEY_KP6:
    return '6';
  case KEY_KP7:
    return '7';
  case KEY_KP8:
    return '8';
  case KEY_KP9:
    return '9';
  case KEY_KP0:
    return '0';
  case KEY_A:
    return 'A';
  case KEY_B:
    return 'B';
  case KEY_C:
    return 'C';
  case KEY_D:
    return 'D';
  case KEY_E:
    return 'E';
  case KEY_F:
    return 'F';
  case KEY_ENTER:
  case KEY_KPENTER:
    return '\n';
  default:
    return '\0';
  }
#else
  (void)code;
  return '\0';
#endif
}

} // namespace

bool phWedgeTakeIdentity(std::string &buffer, char key, std::string &identity) {
  if (key == '\n') {
    if (buffer.empty())
      return false; // a stray Enter is not a card
    identity = buffer;
    buffer.clear();
    return true;
  }
  if (std::isalnum(static_cast<unsigned char>(key)))
    buffer += static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
  return false;
}

bool phWedgeNameLooksLikeAReader(const std::string &name) {
  std::string lowered = name;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  // Narrow on purpose. "Keyboard" is not in here, and neither is a vendor that
  // also makes keyboards: the cost of a false positive is that somebody's
  // keyboard stops working while a scene is open.
  return lowered.find("rfid") != std::string::npos ||
         lowered.find("card reader") != std::string::npos ||
         lowered.find("id&ic") != std::string::npos ||
         lowered.find("ic reader") != std::string::npos;
}

std::vector<PhWedgeCandidate> phFindWedgeCandidates() {
  std::vector<PhWedgeCandidate> found;
#ifdef __linux__
  namespace fs = std::filesystem;
  std::error_code error;
  for (const auto &entry : fs::directory_iterator("/dev/input", error)) {
    const std::string path = entry.path().string();
    if (path.find("/event") == std::string::npos)
      continue;

    // The kernel's own name for the device, which is what the match is on.
    const fs::path nameFile = fs::path("/sys/class/input") /
                              entry.path().filename() / "device" / "name";
    std::error_code ignored;
    if (!fs::exists(nameFile, ignored))
      continue;
    FILE *file = std::fopen(nameFile.c_str(), "r");
    if (!file)
      continue;
    char text[256] = {};
    const bool read = std::fgets(text, sizeof(text), file) != nullptr;
    std::fclose(file);
    if (!read)
      continue;

    std::string name(text);
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r'))
      name.pop_back();
    if (!phWedgeNameLooksLikeAReader(name))
      continue;
    found.push_back({path, name});
  }
#endif
  return found;
}

// ── evdev source ─────────────────────────────────────────────────────────

struct PhEvdevWedgeSource::Impl {
  std::string path;
  int fd = -1;
  bool grabbed = false;
  std::string partial;
};

PhEvdevWedgeSource::PhEvdevWedgeSource(std::string devicePath)
    : _impl(std::make_unique<Impl>()) {
  _impl->path = std::move(devicePath);
}

PhEvdevWedgeSource::~PhEvdevWedgeSource() {
#ifdef __linux__
  if (_impl->fd >= 0) {
    if (_impl->grabbed)
      ioctl(_impl->fd, EVIOCGRAB, 0);
    ::close(_impl->fd);
  }
#endif
}

bool PhEvdevWedgeSource::open() {
#ifdef __linux__
  _impl->fd = ::open(_impl->path.c_str(), O_RDONLY | O_NONBLOCK);
  if (_impl->fd < 0) {
    PH_LOG_WARN("wedge: cannot open {}: {}. Input devices belong to the "
                "'input' group -- add this user to it, or install a udev rule "
                "for the reader.",
                _impl->path, std::strerror(errno));
    return false;
  }
  // ⚠️ Exclusive: without this the card's digits are also typed into whatever
  // window has focus. Losing the grab is worse than not reading the card, so a
  // failure here closes the device rather than carrying on.
  if (ioctl(_impl->fd, EVIOCGRAB, 1) < 0) {
    PH_LOG_WARN("wedge: cannot take {} exclusively: {}", _impl->path,
                std::strerror(errno));
    ::close(_impl->fd);
    _impl->fd = -1;
    return false;
  }
  _impl->grabbed = true;
  return true;
#else
  PH_LOG_WARN("wedge: keyboard readers are only supported on Linux");
  return false;
#endif
}

bool PhEvdevWedgeSource::drain(std::string &into) {
#ifdef __linux__
  if (_impl->fd < 0)
    return false;
  input_event events[32];
  for (;;) {
    const ssize_t got = ::read(_impl->fd, events, sizeof(events));
    if (got <= 0)
      return errno == EAGAIN || errno == EWOULDBLOCK;
    const size_t count = static_cast<size_t>(got) / sizeof(input_event);
    for (size_t i = 0; i < count; ++i) {
      // Key down only: a wedge sends down and up for every character, and
      // counting both would double every digit.
      if (events[i].type != EV_KEY || events[i].value != 1)
        continue;
      const char character = characterFor(events[i].code, false);
      if (character != '\0')
        into += character;
    }
  }
#else
  (void)into;
  return false;
#endif
}

// ── Reader ───────────────────────────────────────────────────────────────

struct PhWedgeReader::Impl {
  std::unique_ptr<PhWedgeSource> source;
  std::string keys;    // characters not yet consumed
  std::string partial; // the line being assembled
  bool cardPresent = false;
  std::string uid;
  std::chrono::steady_clock::time_point lastSeen;
};

PhWedgeReader::PhWedgeReader(std::unique_ptr<PhWedgeSource> source)
    : _impl(std::make_unique<Impl>()) {
  _impl->source = std::move(source);
}

PhWedgeReader::~PhWedgeReader() = default;

bool PhWedgeReader::waitInsertion(std::chrono::milliseconds timeout,
                                  PhRfidTag &tag) {
  if (!_impl->source || _impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    _impl->source->drain(_impl->keys);
    while (!_impl->keys.empty()) {
      const char key = _impl->keys.front();
      _impl->keys.erase(0, 1);
      std::string identity;
      if (!phWedgeTakeIdentity(_impl->partial, key, identity))
        continue;

      _impl->cardPresent = true;
      _impl->uid = identity;
      _impl->lastSeen = std::chrono::steady_clock::now();
      tag = PhRfidTag{};
      // Whatever the reader typed, as it typed it. These readers can be
      // configured to send decimal or hex, and re-encoding would only guess at
      // which -- what is printed on the card is what came down the wire.
      tag.uid = identity;
      tag.technology = PhRfidTechnology::Unknown;
      // ⚠️ Not "keyboard reader": that describes the reader, and this field
      // describes the card. Nothing in a stream of keystrokes says what kind
      // of card was presented -- no SAK, no ATQA, not even which frequency it
      // was read at -- and guessing from the number's length would be wrong
      // often enough to matter, since a 125 kHz identity and a Mifare UID both
      // land on ten decimal digits.
      tag.cardType = "Unknown";
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhWedgeReader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->source || !_impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    _impl->source->drain(_impl->keys);
    while (!_impl->keys.empty()) {
      const char key = _impl->keys.front();
      _impl->keys.erase(0, 1);
      std::string identity;
      // A reader that repeats while the card is held keeps it present; one
      // that reports once does not, and the silence below takes over.
      if (phWedgeTakeIdentity(_impl->partial, key, identity) &&
          identity == _impl->uid)
        _impl->lastSeen = std::chrono::steady_clock::now();
    }
    if (std::chrono::steady_clock::now() - _impl->lastSeen >
        kSilenceMeansGone) {
      _impl->cardPresent = false;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}
