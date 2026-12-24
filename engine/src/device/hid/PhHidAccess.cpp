#include "device/hid/PhHidAccess.hpp"

#include <algorithm>
#include <format>
#include <mutex>
#include <optional>
#include <tuple>
#include <utility>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hidapi.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_stdinc.h>

namespace {

constexpr uint16_t kDesktop = 0x01, kMouse = 0x02, kKeyboard = 0x06,
                   kKeypad = 0x07;

// SDL's gamepads are read through the same library, which lists, opens and
// closes on one thread at a time; they do it holding this lock.
class Turn {
public:
  Turn() : _held(mutex()) { SDL_LockJoysticks(); }
  ~Turn() { SDL_UnlockJoysticks(); }
  Turn(const Turn &) = delete;
  Turn &operator=(const Turn &) = delete;

private:
  static std::mutex &mutex() {
    static std::mutex one;
    return one;
  }
  std::lock_guard<std::mutex> _held;
};

std::string textOf(const wchar_t *text) {
  if (!text || !*text)
    return {};
  char *converted = SDL_iconv_wchar_utf8(text);
  std::string out = converted ? converted : "";
  SDL_free(converted);
  std::erase_if(out, [](char c) {
    return c == '\t' || c == '\n' || c == '\r' || c == '#';
  });
  return out;
}

struct Found {
  uint16_t vendor, product, page, usage;
  std::string name, serial, path;
};

// With the turn held.
std::vector<Found> everything() {
  // Gamepads are all SDL lists by itself.
  const char *before = SDL_GetHint(SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS);
  const std::optional<std::string> held =
      before ? std::optional<std::string>(before) : std::nullopt;
  SDL_SetHintWithPriority(SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS, "0",
                          SDL_HINT_OVERRIDE);
  SDL_hid_device_info *all = SDL_hid_enumerate(0, 0);
  if (held)
    SDL_SetHintWithPriority(SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS,
                            held->c_str(), SDL_HINT_OVERRIDE);
  else
    SDL_ResetHint(SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS);
  std::vector<Found> found;
  for (const SDL_hid_device_info *each = all; each; each = each->next) {
    Found one{each->vendor_id,
              each->product_id,
              each->usage_page,
              each->usage,
              textOf(each->product_string),
              textOf(each->serial_number),
              each->path ? each->path : ""};
    const std::string maker = textOf(each->manufacturer_string);
    if (one.name.empty())
      one.name = maker.empty() ? "Unnamed" : maker;
    else if (!maker.empty() && !one.name.starts_with(maker))
      one.name = maker + " " + one.name;
    found.push_back(std::move(one));
  }
  SDL_hid_free_enumeration(all);

  // What is typed is not for others to read.
  std::vector<std::string> keyboards;
  for (const Found &one : found)
    if (one.page == kDesktop &&
        (one.usage == kKeyboard || one.usage == kKeypad))
      keyboards.push_back(one.path);
  std::erase_if(found, [&](const Found &one) {
#ifdef PH_PLATFORM_WINDOWS
    // Windows keeps the mice to itself.
    if (one.page == kDesktop && one.usage == kMouse)
      return true;
#endif
    return one.path.empty() ||
           std::ranges::find(keyboards, one.path) != keyboards.end();
  });
  std::ranges::stable_sort(found, {}, [](const Found &one) {
    return std::tie(one.name, one.path, one.page, one.usage);
  });
  // Windows has a path for each thing a device is; elsewhere they are one.
  const auto twice = std::ranges::unique(found, {}, &Found::path);
  found.erase(twice.begin(), twice.end());
  return found;
}

std::vector<PhHidAccess::Info> listed() {
  const std::vector<Found> found = everything();
  std::vector<PhHidAccess::Info> out;
  const auto idOf = [](const Found &one) {
    return std::format("{:04x}:{:04x}/{:04x}.{:04x}", one.vendor, one.product,
                       one.page, one.usage);
  };
  for (const Found &one : found) {
    PhHidAccess::Info info{idOf(one), one.name, one.path};
    const bool isAlone = std::ranges::count(found, info.id, idOf) == 1;
    if (!isAlone && !one.serial.empty())
      info.id += "#" + one.serial;
    out.push_back(std::move(info));
  }
  return out;
}

class SystemLink final : public PhHidAccess::Link {
public:
  // With the turn held.
  SystemLink(SDL_hid_device *device, std::string name)
      : _device(device), _name(std::move(name)) {
    SDL_hid_init();
  }
  ~SystemLink() override {
    const Turn turn;
    SDL_hid_close(_device);
    SDL_hid_exit();
  }

  std::string name() const override { return _name; }
  std::vector<uint8_t> descriptor() override {
    std::vector<uint8_t> bytes(4096);
    const int got =
        SDL_hid_get_report_descriptor(_device, bytes.data(), bytes.size());
    bytes.resize(static_cast<size_t>(std::max(got, 0)));
    return bytes;
  }
  int read(std::span<uint8_t> out, std::chrono::milliseconds timeout) override {
    return SDL_hid_read_timeout(_device, out.data(), out.size(),
                                static_cast<int>(timeout.count()));
  }

private:
  SDL_hid_device *_device;
  std::string _name;
};

} // namespace

namespace PhHidAccess {

std::vector<Info> list() {
  const Turn turn;
  return listed();
}

const Info *find(std::span<const Info> all, std::string_view id) {
  const auto isIt = [&](size_t length) -> const Info * {
    const std::string_view wanted = id.substr(0, length);
    for (const Info &info : all)
      if (std::string_view(info.id).substr(0, length) == wanted)
        return &info;
    return nullptr;
  };
  if (id.empty())
    return nullptr;
  if (const Info *exact = isIt(std::string_view::npos))
    return exact;
  // One with a serial number is that one or none, while others like it are
  // here.
  const size_t serial = id.find('#');
  const std::string_view kind = id.substr(0, serial);
  for (const Info &info : all)
    if (info.id == kind || (serial == std::string_view::npos &&
                            info.id.starts_with(std::string(kind) + "#")))
      return &info;
  if (serial != std::string_view::npos &&
      std::ranges::any_of(
          all, [&](const Info &info) { return info.id.starts_with(kind); }))
    return nullptr;
  // What is built in often has no numbers, and shares that with others.
  constexpr size_t kMakerAndProduct = 9;
  return id.size() >= kMakerAndProduct && !id.starts_with("0000:0000")
             ? isIt(kMakerAndProduct)
             : nullptr;
}

std::unique_ptr<Link> open(const std::string &id, std::string &why) {
  const Turn turn;
  const std::vector<Info> all = listed();
  const Info *info = find(all, id);
  if (!info) {
    why = "The device is not plugged in.";
    return nullptr;
  }
  SDL_ClearError();
  if (SDL_hid_device *device = SDL_hid_open_path(info->path.c_str()))
    return std::make_unique<SystemLink>(device, info->name);
  const std::string reason = SDL_GetError();
  why = std::format("{} will not open{}{}.", info->name,
                    reason.empty() ? "" : ": ", reason);
#ifdef PH_PLATFORM_LINUX
  why += " On Linux a udev rule has to allow it.";
#endif
  return nullptr;
}

} // namespace PhHidAccess
