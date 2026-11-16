#ifdef __linux__

#include "core/PhLog.hpp"
#include "input/PhGlobalInput.hpp"
#include "input/PhInputServer.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>

#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

constexpr const char *kInputDir = "/dev/input";

template <size_t Bits>
bool testBit(const std::array<uint8_t, Bits / 8 + 1> &bits, size_t bit) {
  return bit < Bits && (bits[bit / 8] >> (bit % 8)) & 1;
}

// evdev: reads every keyboard and pointer under /dev/input directly. The one
// way that works the same under X11, Wayland and a bare console -- and the
// only one under Wayland, which gives a client no view of other clients'
// input by design. Needs read access to the device nodes ("input" group).
class PhEvdevGlobalInput final : public PhGlobalInput {
public:
  explicit PhEvdevGlobalInput(PhInputServer &server) : _server(server) {}
  ~PhEvdevGlobalInput() override { stop(); }

  bool start(std::string &whyNot) override {
    _wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    _inotify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (_wake < 0 || _inotify < 0) {
      whyNot = std::string("could not set up: ") + std::strerror(errno);
      closeFds();
      return false;
    }
    // ATTRIB as well as CREATE: udev sets a node's group a moment after the
    // kernel makes it, and opening before then is refused.
    inotify_add_watch(_inotify, kInputDir, IN_CREATE | IN_ATTRIB | IN_DELETE);
    int denied = 0;
    scan(denied);
    if (_devices.empty()) {
      whyNot = denied > 0 ? "no keyboard or pointer under /dev/input can be "
                            "read: add this user to the 'input' group and "
                            "log in again"
                          : "no keyboard or pointer was found under /dev/input";
      closeFds();
      return false;
    }
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
    return true;
  }

  void stop() override {
    if (_thread.joinable()) {
      _thread.request_stop();
      const uint64_t one = 1;
      (void)!write(_wake, &one, sizeof one);
      _thread.join();
    }
    std::lock_guard lock(_mutex);
    for (auto &device : _devices)
      closeDevice(device);
    _devices.clear();
    closeFds();
  }

  std::vector<std::string> deviceNames() const override {
    std::lock_guard lock(_mutex);
    std::vector<std::string> names;
    for (const auto &device : _devices)
      names.push_back(device.name);
    return names;
  }

  void setGrabbed(std::vector<std::string> names) override {
    std::lock_guard lock(_mutex);
    _grabbed = std::move(names);
    for (auto &device : _devices)
      applyGrab(device);
  }

private:
  struct Device {
    std::string path;
    std::string name;
    int fd = -1;
    bool grabbed = false;
    std::bitset<kPhKeyCount> keysDown; // released if the device goes away
    uint8_t buttonsDown = 0;
    float dx = 0.0f, dy = 0.0f; // relative motion since the last report
  };

  void closeFds() {
    if (_wake >= 0)
      close(_wake);
    if (_inotify >= 0)
      close(_inotify);
    _wake = _inotify = -1;
  }

  // A device gone (or no longer wanted): what it held down goes up, or it
  // would stay down for good.
  void closeDevice(Device &device) {
    for (size_t k = 0; k < kPhKeyCount; ++k)
      if (device.keysDown.test(k))
        _server.submitKey(PhInputScope::System, static_cast<PhKey>(k),
                          PhKeyRecord::Action::Release, device.name);
    for (uint8_t b = 0; b < 8; ++b)
      if (device.buttonsDown & (1u << b)) {
        PhPointerRecord record;
        record.kind = PhPointerRecord::Kind::Release;
        record.button = static_cast<PhMouseButton>(b);
        _server.submitPointer(PhInputScope::System, record, {}, device.name);
      }
    if (device.fd >= 0) {
      if (device.grabbed)
        ioctl(device.fd, EVIOCGRAB, 0);
      close(device.fd);
    }
    device.fd = -1;
  }

  void applyGrab(Device &device) {
    const bool want =
        std::ranges::find(_grabbed, device.name) != _grabbed.end();
    if (want == device.grabbed)
      return;
    if (ioctl(device.fd, EVIOCGRAB, want ? 1 : 0) == 0) {
      device.grabbed = want;
      PH_LOG_INFO("Global input: {} '{}'", want ? "grabbed" : "released",
                  device.name);
    } else if (want) {
      PH_LOG_WARN("Global input: '{}' could not be grabbed: {}", device.name,
                  std::strerror(errno));
    }
  }

  // Whether the device is a keyboard or a pointer -- and not a gamepad, which
  // also sends key events (SDL reads those).
  static bool wanted(int fd) {
    std::array<uint8_t, EV_MAX / 8 + 1> types{};
    std::array<uint8_t, KEY_MAX / 8 + 1> keys{};
    std::array<uint8_t, REL_MAX / 8 + 1> rels{};
    if (ioctl(fd, EVIOCGBIT(0, sizeof types), types.data()) < 0)
      return false;
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys.data());
    ioctl(fd, EVIOCGBIT(EV_REL, sizeof rels), rels.data());
    if (testBit<KEY_MAX>(keys, BTN_GAMEPAD) ||
        testBit<KEY_MAX>(keys, BTN_JOYSTICK))
      return false;
    for (size_t code = KEY_ESC; code < BTN_MISC; ++code)
      if (testBit<KEY_MAX>(keys, code) &&
          phKeyFromEvdev(static_cast<uint32_t>(code)) != PhKey::None)
        return true;
    return testBit<REL_MAX>(rels, REL_X) || testBit<KEY_MAX>(keys, BTN_LEFT);
  }

  // Open what is new under /dev/input. Called at start and when inotify says
  // something changed.
  void scan(int &denied) {
    std::error_code error;
    for (const auto &entry :
         std::filesystem::directory_iterator(kInputDir, error)) {
      const std::string path = entry.path().string();
      if (entry.path().filename().string().rfind("event", 0) != 0)
        continue;
      {
        std::lock_guard lock(_mutex);
        if (std::ranges::any_of(
                _devices, [&](const Device &d) { return d.path == path; }))
          continue;
      }
      const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd < 0) {
        if (errno == EACCES || errno == EPERM)
          ++denied;
        continue;
      }
      if (!wanted(fd)) {
        close(fd);
        continue;
      }
      char name[256] = {};
      ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
      Device device;
      device.path = path;
      device.fd = fd;
      device.name = uniqueName(name[0] ? name : path);
      std::lock_guard lock(_mutex);
      applyGrab(device);
      _devices.push_back(std::move(device));
    }
  }

  // Two of the same keyboard get "Name" and "Name #2", so each can be told
  // apart (and grabbed on its own).
  std::string uniqueName(const std::string &name) const {
    std::lock_guard lock(_mutex);
    std::string candidate = name;
    for (int n = 2; std::ranges::any_of(
             _devices, [&](const Device &d) { return d.name == candidate; });
         ++n)
      candidate = name + " #" + std::to_string(n);
    return candidate;
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhGlobalInput");
    std::vector<pollfd> fds;
    std::vector<std::string> paths;
    while (!stop.stop_requested()) {
      fds.clear();
      paths.clear();
      fds.push_back({_wake, POLLIN, 0});
      fds.push_back({_inotify, POLLIN, 0});
      {
        std::lock_guard lock(_mutex);
        for (const auto &device : _devices) {
          fds.push_back({device.fd, POLLIN, 0});
          paths.push_back(device.path);
        }
      }
      if (poll(fds.data(), fds.size(), -1) < 0) {
        if (errno == EINTR)
          continue;
        PH_LOG_ERROR("Global input stopped: {}", std::strerror(errno));
        return;
      }
      if (stop.stop_requested())
        break;
      if (fds[1].revents & POLLIN) {
        char buffer[4096];
        while (read(_inotify, buffer, sizeof buffer) > 0) {
        }
        int denied = 0;
        scan(denied);
      }
      for (size_t i = 2; i < fds.size(); ++i)
        if (fds[i].revents & (POLLIN | POLLERR | POLLHUP))
          readDevice(paths[i - 2]);
    }
  }

  void readDevice(const std::string &path) {
    std::unique_lock lock(_mutex);
    auto it = std::ranges::find_if(
        _devices, [&](const Device &d) { return d.path == path; });
    if (it == _devices.end())
      return;
    Device &device = *it;
    input_event events[64];
    for (;;) {
      const ssize_t n = read(device.fd, events, sizeof events);
      if (n < 0) {
        if (errno == EAGAIN || errno == EINTR)
          return;
        // Unplugged.
        closeDevice(device);
        _devices.erase(it);
        return;
      }
      if (n == 0)
        return;
      for (ssize_t i = 0; i < n / static_cast<ssize_t>(sizeof(input_event));
           ++i)
        handle(device, events[i]);
    }
  }

  static std::optional<PhMouseButton> button(uint16_t code) {
    switch (code) {
    case BTN_LEFT:
      return PhMouseButton::Left;
    case BTN_RIGHT:
      return PhMouseButton::Right;
    case BTN_MIDDLE:
      return PhMouseButton::Middle;
    case BTN_SIDE:
    case BTN_BACK:
      return PhMouseButton::Back;
    case BTN_EXTRA:
    case BTN_FORWARD:
      return PhMouseButton::Forward;
    default:
      return std::nullopt;
    }
  }

  void handle(Device &device, const input_event &event) {
    switch (event.type) {
    case EV_KEY: {
      if (auto b = button(event.code)) {
        const unsigned bit = 1u << static_cast<unsigned>(*b);
        const bool down = event.value != 0;
        if (down == bool(device.buttonsDown & bit))
          return;
        device.buttonsDown = static_cast<uint8_t>(
            down ? device.buttonsDown | bit : device.buttonsDown & ~bit);
        PhPointerRecord record;
        record.kind = down ? PhPointerRecord::Kind::Press
                           : PhPointerRecord::Kind::Release;
        record.button = *b;
        _server.submitPointer(PhInputScope::System, record, {}, device.name);
        return;
      }
      const PhKey key = phKeyFromEvdev(event.code);
      if (key == PhKey::None)
        return;
      const auto k = static_cast<size_t>(key);
      if (event.value == 0)
        device.keysDown.reset(k);
      else
        device.keysDown.set(k);
      _server.submitKey(PhInputScope::System, key,
                        event.value == 0   ? PhKeyRecord::Action::Release
                        : event.value == 2 ? PhKeyRecord::Action::Repeat
                                           : PhKeyRecord::Action::Press,
                        device.name);
      return;
    }
    case EV_REL: {
      PhPointerRecord record;
      switch (event.code) {
      case REL_X:
        device.dx += static_cast<float>(event.value);
        return;
      case REL_Y:
        device.dy += static_cast<float>(event.value);
        return;
      case REL_WHEEL:
        record.kind = PhPointerRecord::Kind::Wheel;
        record.dy = static_cast<float>(event.value);
        break;
      case REL_HWHEEL:
        record.kind = PhPointerRecord::Kind::Wheel;
        record.dx = static_cast<float>(event.value);
        break;
      default:
        return;
      }
      _server.submitPointer(PhInputScope::System, record, {}, device.name);
      return;
    }
    case EV_SYN:
      // One report's motion as one move, as the device measured it.
      if (event.code == SYN_REPORT &&
          (device.dx != 0.0f || device.dy != 0.0f)) {
        PhPointerRecord record;
        record.kind = PhPointerRecord::Kind::Move;
        record.dx = device.dx;
        record.dy = device.dy;
        device.dx = device.dy = 0.0f;
        _server.submitPointer(PhInputScope::System, record, {}, device.name);
      }
      return;
    default:
      return;
    }
  }

  PhInputServer &_server;
  int _wake = -1;
  int _inotify = -1;
  mutable std::mutex _mutex; // _devices, _grabbed
  std::vector<Device> _devices;
  std::vector<std::string> _grabbed;
  std::jthread _thread;
};

} // namespace

std::unique_ptr<PhGlobalInput> phCreateEvdevGlobalInput(PhInputServer &server) {
  return std::make_unique<PhEvdevGlobalInput>(server);
}

#endif
