#include "output/PhDrmVBlank.hpp"

#include <algorithm>

// The kernel's own headers, and no libdrm: what is used here is a handful of
// ioctls, and the library would be one more thing to find on every machine
// this is built on.
#if defined(__linux__) && __has_include(<drm/drm.h>)
#define PH_DRM_VBLANK 1
#else
#define PH_DRM_VBLANK 0
#endif

#if PH_DRM_VBLANK
#include "core/PhFrameStamp.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <thread>

#include <SDL3/SDL.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

int drmIoctl(int fd, unsigned long request, void *argument) {
  int result;
  do {
    result = ioctl(fd, request, argument);
  } while (result == -1 && (errno == EINTR || errno == EAGAIN));
  return result;
}

// drm_mode_get_connector::connection for a connector with a display on it.
// The kernel's header says the value and gives it no name.
constexpr uint32_t kConnected = 1;

// The device, opened to ask and to wait and for nothing else.
int openCard(const std::string &path) {
  const int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return -1;
  // ⚠️ Whoever opens a device nobody is master of becomes its master, asked
  // for or not, and a compositor starting later would find the display taken.
  // Refused when there is nothing to drop, which is the usual case.
  drmIoctl(fd, DRM_IOCTL_DROP_MASTER, nullptr);
  return fd;
}

// The kernel's names for the connector types, by DRM_MODE_CONNECTOR_*: what
// its own "HDMI-A-1" is made of, and with it the names compositors pass on.
std::string connectorName(uint32_t type, uint32_t typeId) {
  static constexpr const char *kTypes[] = {
      "Unknown",   "VGA",  "DVI-I",     "DVI-D",   "DVI-A", "Composite",
      "SVIDEO",    "LVDS", "Component", "DIN",     "DP",    "HDMI-A",
      "HDMI-B",    "TV",   "eDP",       "Virtual", "DSI",   "DPI",
      "Writeback", "SPI",  "USB"};
  const char *name = type < std::size(kTypes) ? kTypes[type] : kTypes[0];
  return std::string(name) + "-" + std::to_string(typeId);
}

void appendOutputs(const std::string &card, std::vector<PhDrmOutput> &outputs) {
  const int fd = openCard(card);
  if (fd < 0)
    return;

  // Asked twice, as every list is: once for how many, once for which.
  drm_mode_card_res counts{};
  std::vector<uint32_t> crtcs, connectors;
  if (drmIoctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &counts) == 0) {
    crtcs.resize(counts.count_crtcs);
    connectors.resize(counts.count_connectors);
    drm_mode_card_res resources{};
    resources.count_crtcs = counts.count_crtcs;
    resources.count_connectors = counts.count_connectors;
    resources.crtc_id_ptr = reinterpret_cast<uintptr_t>(crtcs.data());
    resources.connector_id_ptr = reinterpret_cast<uintptr_t>(connectors.data());
    if (drmIoctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &resources) != 0) {
      crtcs.clear();
      connectors.clear();
    } else {
      // A display may have been plugged in between the two.
      crtcs.resize(std::min(counts.count_crtcs, resources.count_crtcs));
      connectors.resize(
          std::min(counts.count_connectors, resources.count_connectors));
    }
  }

  for (uint32_t connectorId : connectors) {
    // ⚠️ Room for one mode, though none is wanted: asked for with room for
    // none, the kernel takes it as a request to probe the display again --
    // reading its EDID, which takes long and can blank the picture.
    drm_mode_modeinfo unusedMode{};
    drm_mode_get_connector connector{};
    connector.connector_id = connectorId;
    connector.count_modes = 1;
    connector.modes_ptr = reinterpret_cast<uintptr_t>(&unusedMode);
    if (drmIoctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &connector) != 0 ||
        connector.connection != kConnected || connector.encoder_id == 0)
      continue;
    drm_mode_get_encoder encoder{};
    encoder.encoder_id = connector.encoder_id;
    if (drmIoctl(fd, DRM_IOCTL_MODE_GETENCODER, &encoder) != 0 ||
        encoder.crtc_id == 0)
      continue;
    drm_mode_crtc crtc{};
    crtc.crtc_id = encoder.crtc_id;
    const auto pipe = std::find(crtcs.begin(), crtcs.end(), encoder.crtc_id);
    if (pipe == crtcs.end() ||
        drmIoctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) != 0 || !crtc.mode_valid)
      continue;

    PhDrmOutput output;
    output.card = card;
    output.connector =
        connectorName(connector.connector_type, connector.connector_type_id);
    output.crtcId = crtc.crtc_id;
    output.pipe = static_cast<uint32_t>(pipe - crtcs.begin());
    output.x = static_cast<int>(crtc.x);
    output.y = static_cast<int>(crtc.y);
    output.width = crtc.mode.hdisplay;
    output.height = crtc.mode.vdisplay;
    outputs.push_back(std::move(output));
  }
  close(fd);
}

} // namespace

struct PhDrmVBlank::Impl {
  int fd = -1;
  uint32_t pipe = 0;
  // The blank's time is in the clock PhFrameStamp counts in. It is on every
  // kernel in use; without it the time is taken on waking up instead.
  bool monotonic = false;
  // A blank has been asked for and not yet come.
  bool requested = false;

  ~Impl() {
    if (fd >= 0)
      close(fd);
  }
};

PhDrmVBlank::PhDrmVBlank() : _impl(std::make_unique<Impl>()) {}
PhDrmVBlank::~PhDrmVBlank() = default;

std::vector<PhDrmOutput> PhDrmVBlank::outputs() {
  std::vector<std::string> cards;
  std::error_code error;
  for (const auto &entry :
       std::filesystem::directory_iterator("/dev/dri", error))
    if (entry.path().filename().string().starts_with("card"))
      cards.push_back(entry.path().string());
  // In the order the kernel numbered them, whichever order the directory
  // gives them in.
  std::sort(cards.begin(), cards.end());

  std::vector<PhDrmOutput> outputs;
  for (const auto &card : cards)
    appendOutputs(card, outputs);
  return outputs;
}

std::optional<PhDrmOutput> PhDrmVBlank::outputForWindow(void *sdlWindow) {
  auto *window = static_cast<SDL_Window *>(sdlWindow);
  const SDL_DisplayID display = window ? SDL_GetDisplayForWindow(window) : 0;
  const char *driverName = SDL_GetCurrentVideoDriver();
  if (!display || !driverName)
    return std::nullopt;
  const std::string_view driver = driverName;

  // What each window system knows of a display that the kernel knows too.
  PhDrmDisplayHint hint;
  if (driver == "wayland") {
#if defined(SDL_PROP_DISPLAY_WAYLAND_WL_OUTPUT_NAME_STRING)
    // The display's name will not do: it is the output's description
    // ("Built-in Screen"). This one is from the engine's patch to SDL.
    hint.connector = SDL_GetStringProperty(
        SDL_GetDisplayProperties(display),
        SDL_PROP_DISPLAY_WAYLAND_WL_OUTPUT_NAME_STRING, "");
#endif
  } else if (driver == "kmsdrm") {
    // SDL drives the display itself here, and names it after the connector.
    if (const char *name = SDL_GetDisplayName(display))
      hint.connector = name;
  } else if (driver == "x11") {
    // An X output's name is the server's own, and need not be the kernel's
    // ("HDMI-1" for "HDMI-A-1"). The desktop is one framebuffer, though, and
    // each display a part of it.
    SDL_Rect bounds{};
    if (SDL_GetDisplayBounds(display, &bounds)) {
      hint.x = bounds.x;
      hint.y = bounds.y;
      hint.width = bounds.w;
      hint.height = bounds.h;
    }
  } else {
    // No display at all (offscreen, dummy), or none the kernel drives.
    return std::nullopt;
  }

  const auto all = outputs();
  const int index = match(all, hint);
  if (index < 0)
    return std::nullopt;
  return all[static_cast<size_t>(index)];
}

std::unique_ptr<PhDrmVBlank> PhDrmVBlank::open(const PhDrmOutput &output) {
  // The pipe travels in five bits of the request.
  if (output.pipe > (_DRM_VBLANK_HIGH_CRTC_MASK >> _DRM_VBLANK_HIGH_CRTC_SHIFT))
    return nullptr;
  const int fd = openCard(output.card);
  if (fd < 0)
    return nullptr;

  std::unique_ptr<PhDrmVBlank> blanks(new PhDrmVBlank);
  blanks->_impl->fd = fd;
  blanks->_impl->pipe = output.pipe;
  drm_get_cap capability{};
  capability.capability = DRM_CAP_TIMESTAMP_MONOTONIC;
  blanks->_impl->monotonic =
      drmIoctl(fd, DRM_IOCTL_GET_CAP, &capability) == 0 &&
      capability.value != 0;
  return blanks;
}

int64_t PhDrmVBlank::wait(int timeoutMs) {
  auto &d = *_impl;
  if (!d.requested) {
    // The next blank of this pipe, sent as an event: a wait for the event
    // can be given up on, where the ioctl's own wait cannot.
    drm_wait_vblank request{};
    request.request.type = static_cast<drm_vblank_seq_type>(
        _DRM_VBLANK_RELATIVE | _DRM_VBLANK_EVENT |
        ((d.pipe << _DRM_VBLANK_HIGH_CRTC_SHIFT) & _DRM_VBLANK_HIGH_CRTC_MASK));
    request.request.sequence = 1;
    if (drmIoctl(d.fd, DRM_IOCTL_WAIT_VBLANK, &request) != 0) {
      // The pipe is off: the display sleeps, or was unplugged.
      std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
      return 0;
    }
    d.requested = true;
  }

  pollfd waiting{d.fd, POLLIN, 0};
  if (poll(&waiting, 1, timeoutMs) <= 0 || !(waiting.revents & POLLIN))
    return 0;

  // Whole events, each saying how long it is.
  alignas(drm_event) char buffer[256];
  const ssize_t bytes = read(d.fd, buffer, sizeof(buffer));
  int64_t blankNs = 0;
  for (ssize_t offset = 0;
       offset + static_cast<ssize_t>(sizeof(drm_event)) <= bytes;) {
    drm_event header;
    std::memcpy(&header, buffer + offset, sizeof(header));
    if (header.length < sizeof(header) || offset + header.length > bytes)
      break;
    if (header.type == DRM_EVENT_VBLANK &&
        header.length >= sizeof(drm_event_vblank)) {
      drm_event_vblank event;
      std::memcpy(&event, buffer + offset, sizeof(event));
      d.requested = false;
      blankNs = d.monotonic ? int64_t(event.tv_sec) * 1'000'000'000 +
                                  int64_t(event.tv_usec) * 1'000
                            : PhFrameStamp::now();
    }
    offset += header.length;
  }
  return blankNs;
}

#else // !PH_DRM_VBLANK

struct PhDrmVBlank::Impl {};
PhDrmVBlank::PhDrmVBlank() = default;
PhDrmVBlank::~PhDrmVBlank() = default;
std::vector<PhDrmOutput> PhDrmVBlank::outputs() { return {}; }
std::optional<PhDrmOutput> PhDrmVBlank::outputForWindow(void *) {
  return std::nullopt;
}
std::unique_ptr<PhDrmVBlank> PhDrmVBlank::open(const PhDrmOutput &) {
  return nullptr;
}
int64_t PhDrmVBlank::wait(int) { return 0; }

#endif

int PhDrmVBlank::match(std::span<const PhDrmOutput> outputs,
                       const PhDrmDisplayHint &hint) {
  const auto only = [&](auto &&is) {
    int found = -1;
    for (size_t i = 0; i < outputs.size(); ++i) {
      if (!is(outputs[i]))
        continue;
      if (found >= 0)
        return -1; // two it could be: not known
      found = static_cast<int>(i);
    }
    return found;
  };

  // Two cards may each have an "HDMI-A-1": a name is only an answer while one
  // output has it.
  if (!hint.connector.empty())
    return only([&](const PhDrmOutput &output) {
      return output.connector == hint.connector;
    });
  const auto atHint = [&](const PhDrmOutput &output) {
    return output.x == hint.x && output.y == hint.y &&
           output.width == hint.width && output.height == hint.height;
  };
  // A place nothing is at says nothing -- a rotated display is scanned out of
  // a framebuffer of its own -- where a name nothing has says it is none.
  if (hint.width > 0 && hint.height > 0 &&
      std::any_of(outputs.begin(), outputs.end(), atHint))
    return only(atHint);
  return only([](const PhDrmOutput &) { return true; });
}
