#include "os/PhDisplay.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

#include <SDL3/SDL.h>

#if defined(_WIN32)
#include <unordered_map>

#include <windows.h>
#endif

namespace {

struct Port {
  std::string key;
  std::string label;
  std::optional<bool> hdr;
};

#if defined(_WIN32)

std::string toUtf8(const wchar_t *text) {
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1)
    return {};
  std::string out(static_cast<size_t>(size - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  return out;
}

std::string connectorLabel(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology,
                           UINT32 instance) {
  const char *kind = nullptr;
  switch (technology) {
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15:
    kind = "VGA";
    break;
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
    kind = "DVI";
    break;
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
    kind = "HDMI";
    break;
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
    kind = "DisplayPort";
    break;
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SDI:
    kind = "SDI";
    break;
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
  case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
    kind = "Built-in";
    break;
  default:
    return {};
  }
  // Numbered only where the card has more than one connector of the kind;
  // zero says this is its only one.
  return instance ? std::string(kind) + " " + std::to_string(instance)
                  : std::string(kind);
}

// Each active screen's connector, by the GDI name of the desktop it shows
// ("\\.\DISPLAY1") -- the one thing SDL's HMONITOR and DisplayConfig share.
using Ports = std::unordered_map<std::wstring, Port>;

Ports activePorts() {
  Ports ports;
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG rc = ERROR_SUCCESS;
  do {
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount,
                                    &modeCount) != ERROR_SUCCESS)
      return ports;
    paths.resize(pathCount);
    modes.resize(modeCount);
    rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                            &modeCount, modes.data(), nullptr);
    paths.resize(pathCount);
  } while (rc == ERROR_INSUFFICIENT_BUFFER);
  if (rc != ERROR_SUCCESS)
    return ports;

  for (const DISPLAYCONFIG_PATH_INFO &path : paths) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
    source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    source.header.size = sizeof(source);
    source.header.adapterId = path.sourceInfo.adapterId;
    source.header.id = path.sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
      continue;

    DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
    target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    target.header.size = sizeof(target);
    target.header.adapterId = path.targetInfo.adapterId;
    target.header.id = path.targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS)
      continue;

    // Windows' HDR switch for the screen. Advanced colour is also on for an
    // SDR screen under automatic colour management, which enforces wide colour
    // instead; HDR is advanced colour without that.
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color{};
    color.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    color.header.size = sizeof(color);
    color.header.adapterId = path.targetInfo.adapterId;
    color.header.id = path.targetInfo.id;
    std::optional<bool> hdr;
    if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS)
      hdr = color.advancedColorEnabled && !color.wideColorEnforced;

    // The monitor's device path: its hardware id, and a UID the connector it
    // hangs off decides -- so it stays put across reboots and tells two of one
    // model apart. A mirrored desktop has several targets to its one source;
    // SDL lists it as one display, and the first target stands for it.
    ports.try_emplace(
        source.viewGdiDeviceName,
        Port{toUtf8(target.monitorDevicePath),
             connectorLabel(target.outputTechnology, target.connectorInstance),
             hdr});
  }
  return ports;
}

Port portOf(SDL_DisplayID id, const Ports &ports) {
  auto *monitor = static_cast<HMONITOR>(SDL_GetPointerProperty(
      SDL_GetDisplayProperties(id), SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER,
      nullptr));
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (!monitor || !GetMonitorInfoW(monitor, &info))
    return {};
  const auto found = ports.find(info.szDevice);
  return found != ports.end() ? found->second : Port{};
}

#else

struct Ports {};

Ports activePorts() { return {}; }

Port portOf(SDL_DisplayID id, const Ports &) {
  const char *driverName = SDL_GetCurrentVideoDriver();
  const std::string_view driver = driverName ? driverName : "";
  std::string connector;
  if (driver == "wayland") {
#if defined(SDL_PROP_DISPLAY_WAYLAND_WL_OUTPUT_NAME_STRING)
    // The display's name is the output's description; this one is the
    // connector's, from the engine's patch to SDL.
    connector = SDL_GetStringProperty(
        SDL_GetDisplayProperties(id),
        SDL_PROP_DISPLAY_WAYLAND_WL_OUTPUT_NAME_STRING, "");
#endif
  } else if (driver == "kmsdrm") {
    // SDL drives the display itself here, and names it after the connector.
    if (const char *name = SDL_GetDisplayName(id))
      connector = name;
  }
  return {connector, connector, std::nullopt};
}

#endif

PhDisplayInfo describe(SDL_DisplayID id, SDL_DisplayID primaryId,
                       const Ports &ports) {
  PhDisplayInfo info;
  info.id = id;
  if (const char *name = SDL_GetDisplayName(id))
    info.name = name;
  SDL_Rect bounds{};
  if (SDL_GetDisplayBounds(id, &bounds)) {
    info.x = bounds.x;
    info.y = bounds.y;
    info.width = bounds.w;
    info.height = bounds.h;
  }
  if (const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(id))
    info.refreshRate = mode->refresh_rate;
  info.primary = (id == primaryId);

  Port port = portOf(id, ports);
  info.port = std::move(port.key);
  info.portLabel = std::move(port.label);
  info.hdr = port.hdr;
  // Nothing said which connector. Where on the desktop it sits is the next
  // thing that stays put between runs.
  if (info.port.empty())
    info.port =
        "desktop:" + std::to_string(info.x) + "," + std::to_string(info.y);
  return info;
}

} // namespace

std::vector<PhDisplayInfo> PhDisplay::list() {
  std::vector<PhDisplayInfo> displays;
  if (!SDL_WasInit(SDL_INIT_VIDEO))
    return displays;

  int count = 0;
  SDL_DisplayID *ids = SDL_GetDisplays(&count);
  if (!ids)
    return displays;

  const SDL_DisplayID primaryId = SDL_GetPrimaryDisplay();
  const Ports ports = activePorts();
  displays.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
    displays.push_back(describe(ids[i], primaryId, ports));
  SDL_free(ids);
  assignLabels(displays);
  return displays;
}

PhDisplayInfo PhDisplay::primary() {
  // From the whole list, as a label only means something among the others.
  for (PhDisplayInfo &display : list())
    if (display.primary)
      return std::move(display);
  return {};
}

const PhDisplayInfo *PhDisplay::find(const std::vector<PhDisplayInfo> &displays,
                                     const std::string &name,
                                     const std::string &port) {
  if (name.empty())
    return nullptr;
  if (!port.empty())
    for (const PhDisplayInfo &display : displays)
      if (display.name == name && display.port == port)
        return &display;
  for (const PhDisplayInfo &display : displays)
    if (display.name == name)
      return &display;
  return nullptr;
}

void PhDisplay::assignLabels(std::vector<PhDisplayInfo> &displays) {
  for (PhDisplayInfo &display : displays) {
    const auto sameName = [&](const PhDisplayInfo &other) {
      return other.name == display.name;
    };
    if (std::count_if(displays.begin(), displays.end(), sameName) < 2) {
      display.label = display.name;
      continue;
    }
    // One model more than once. The connector says which -- unless another of
    // them is on a connector called the same, as two cards each have their
    // "DisplayPort 1". Then where it sits on the desktop, which no two share.
    const bool connectorTells =
        !display.portLabel.empty() &&
        std::count_if(
            displays.begin(), displays.end(), [&](const PhDisplayInfo &other) {
              return sameName(other) && other.portLabel == display.portLabel;
            }) == 1;
    display.label = display.name + " (" +
                    (connectorTells ? display.portLabel
                                    : "at " + std::to_string(display.x) + ", " +
                                          std::to_string(display.y)) +
                    ")";
  }
}
