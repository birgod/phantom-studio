#ifdef _WIN32

#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "input/PhGlobalInput.hpp"
#include "input/PhInputServer.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <bitset>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <windows.h>
#include <hidsdi.h>
#include <shellscalingapi.h>

namespace {

constexpr const wchar_t *kWindowClass = L"PhGlobalInputRawInput";
constexpr UINT kQuitMessage = WM_APP;
constexpr UINT_PTR kSettleTimer = 1;
constexpr UINT kSettleMs = 15;

std::string toUtf8(const wchar_t *text) {
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1)
    return {};
  std::string out(static_cast<size_t>(size - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring devicePath(HANDLE handle) {
  UINT length = 0; // in characters
  GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, nullptr, &length);
  std::wstring path(length, L'\0');
  if (length == 0 ||
      GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, path.data(), &length) ==
          static_cast<UINT>(-1))
    return {};
  path.resize(wcslen(path.c_str()));
  return path;
}

// What the device calls itself, and what it is: a wireless receiver is a
// keyboard and a mouse under one product name. One that is not HID (a laptop's
// own keyboard) has no name to give.
std::string describe(const std::wstring &path, const char *kind) {
  std::string name;
  // No access asked for: the system keeps keyboards and mice open for itself.
  HANDLE file = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    // A USB string is 126 characters at most.
    wchar_t text[128] = {};
    if (HidD_GetProductString(file, text, sizeof text - sizeof(wchar_t)))
      name = PhString::trim(toUtf8(text));
    wchar_t maker[128] = {};
    if (!name.empty() && HidD_GetManufacturerString(
                             file, maker, sizeof maker - sizeof(wchar_t))) {
      const std::string by(PhString::trim(toUtf8(maker)));
      if (!by.empty() &&
          !PhString::toLower(name).starts_with(PhString::toLower(by)))
        name = by + " " + name;
    }
    CloseHandle(file);
  }
  if (name.empty())
    return kind;
  if (PhString::toLower(name).find(PhString::toLower(kind)) ==
      std::string::npos)
    name += std::string(" ") + kind;
  return name;
}

// Where the system's pointer is, in physical pixels.
std::optional<POINT> cursorPosition() {
  POINT point;
  if (!GetCursorPos(&point))
    return std::nullopt; // another desktop is in front (locked, UAC)
  return point;
}

// The same place as Application input says it: Qt's desktop, where each screen
// starts at its physical corner and is scaled from there.
std::pair<float, float> toDesktop(POINT point) {
  HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = sizeof info;
  UINT dpiX = 96, dpiY = 96;
  if (!GetMonitorInfoW(monitor, &info) ||
      FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)))
    return {static_cast<float>(point.x), static_cast<float>(point.y)};
  const auto scaled = [](LONG at, LONG origin, UINT dpi) {
    return static_cast<float>(origin) +
           static_cast<float>(at - origin) * 96.0f / static_cast<float>(dpi);
  };
  return {scaled(point.x, info.rcMonitor.left, dpiX),
          scaled(point.y, info.rcMonitor.top, dpiY)};
}

// Raw Input, sent to a message-only window whichever application is in front
// (RIDEV_INPUTSINK). It tells devices apart, which a low-level hook does not,
// and nothing typed waits for it, as it would for a hook. It cannot take a
// device away from the others.
//
// A process has one raw keyboard and one raw mouse registration, and the last
// one made wins: nothing else in the engine may register them. (SDL does for
// relative mouse mode, which the engine does not use.)
class PhRawInputGlobalInput final : public PhGlobalInput {
public:
  explicit PhRawInputGlobalInput(PhInputServer &server) : _server(server) {}
  ~PhRawInputGlobalInput() override { stop(); }

  bool start(std::string &whyNot) override {
    std::promise<std::string> ready;
    std::future<std::string> failure = ready.get_future();
    // The window, the registration and the messages belong to one thread.
    _thread = std::jthread(
        [this, ready = std::move(ready)]() mutable { run(std::move(ready)); });
    whyNot = failure.get();
    if (whyNot.empty())
      return true;
    _thread.join();
    return false;
  }

  void stop() override {
    if (!_thread.joinable())
      return;
    PostMessageW(_window, kQuitMessage, 0, 0);
    _thread.join();
  }

  std::vector<std::string> deviceNames() const override {
    std::lock_guard lock(_mutex);
    std::vector<std::string> names;
    for (const auto &device : _devices)
      names.push_back(device.name);
    return names;
  }

  void setGrabbed(std::vector<std::string> names) override {
    if (names == _grabbed)
      return;
    _grabbed = std::move(names);
    if (!_grabbed.empty())
      PH_LOG_WARN("Global input: Windows cannot take a device away from other "
                  "programs; the devices to grab are only observed");
  }

private:
  struct Device {
    HANDLE handle = nullptr;
    std::string name;
    std::bitset<kPhKeyCount> keysDown; // released if the device goes away
    uint8_t buttonsDown = 0;
    // Where a device that says where rather than how far (a remote desktop, a
    // tablet) last was, in pixels.
    std::optional<std::pair<float, float>> absolute;
  };

  // ── The thread ───────────────────────────────────────────────────────────

  void run(std::promise<std::string> ready) {
    PhThread::setCurrentThreadName("PhGlobalInput");
    // Physical pixels, whatever the process has declared.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HINSTANCE module = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = &PhRawInputGlobalInput::windowProc;
    windowClass.hInstance = module;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassExW(&windowClass);
    _window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                              nullptr, module, nullptr);
    if (!_window) {
      const DWORD error = GetLastError();
      UnregisterClassW(kWindowClass, module);
      ready.set_value("could not make a window to listen at: error " +
                      std::to_string(error));
      return;
    }
    SetWindowLongPtrW(_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    scan();
    constexpr DWORD kFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    RAWINPUTDEVICE kinds[] = {
        {HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_MOUSE, kFlags, _window},
        {HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_KEYBOARD, kFlags, _window},
    };
    if (!RegisterRawInputDevices(kinds, ARRAYSIZE(kinds), sizeof kinds[0])) {
      const DWORD error = GetLastError();
      DestroyWindow(_window);
      UnregisterClassW(kWindowClass, module);
      ready.set_value("Raw Input refused: error " + std::to_string(error));
      return;
    }
    // Locking the machine, Ctrl+Alt+Del and a UAC prompt go to a desktop of
    // their own, and the keys that led there are let go of on it, unheard.
    tlsSelf = this;
    HWINEVENTHOOK desktopHook = SetWinEventHook(
        EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH, nullptr,
        &PhRawInputGlobalInput::onDesktopSwitch, 0, 0, WINEVENT_OUTOFCONTEXT);
    ready.set_value({});

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
      DispatchMessageW(&message);

    if (desktopHook)
      UnhookWinEvent(desktopHook);
    tlsSelf = nullptr;
    for (auto &kind : kinds) {
      kind.dwFlags = RIDEV_REMOVE;
      kind.hwndTarget = nullptr;
    }
    RegisterRawInputDevices(kinds, ARRAYSIZE(kinds), sizeof kinds[0]);
    {
      std::lock_guard lock(_mutex);
      letGoOfAll();
      _devices.clear();
    }
    DestroyWindow(_window);
    UnregisterClassW(kWindowClass, module);
  }

  static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam,
                                     LPARAM lParam) {
    auto *self = reinterpret_cast<PhRawInputGlobalInput *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self)
      switch (message) {
      case WM_INPUT:
        self->read(reinterpret_cast<HRAWINPUT>(lParam));
        break; // DefWindowProc frees it
      case WM_INPUT_DEVICE_CHANGE: {
        std::lock_guard lock(self->_mutex);
        const auto handle = reinterpret_cast<HANDLE>(lParam);
        if (wParam == GIDC_ARRIVAL)
          self->add(handle);
        else if (wParam == GIDC_REMOVAL)
          self->remove(handle);
        return 0;
      }
      case WM_TIMER:
        if (wParam == kSettleTimer) {
          KillTimer(window, kSettleTimer);
          self->settle();
        }
        return 0;
      case kQuitMessage:
        PostQuitMessage(0);
        return 0;
      default:
        break;
      }
    return DefWindowProcW(window, message, wParam, lParam);
  }

  static void CALLBACK onDesktopSwitch(HWINEVENTHOOK, DWORD, HWND, LONG, LONG,
                                       DWORD, DWORD) {
    if (!tlsSelf)
      return;
    std::lock_guard lock(tlsSelf->_mutex);
    tlsSelf->letGoOfAll();
  }

  // ── Devices ──────────────────────────────────────────────────────────────
  // With _mutex held, but for scan().

  void scan() {
    UINT count = 0;
    GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    // Room for one plugged in between the two calls; a later one is told of.
    std::vector<RAWINPUTDEVICELIST> list(count + 8);
    count = static_cast<UINT>(list.size());
    const UINT got =
        GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (got == static_cast<UINT>(-1))
      return;
    // By path, so that which of two alike is "#2" does not change from one
    // start to the next.
    std::vector<std::pair<std::wstring, HANDLE>> found;
    for (UINT i = 0; i < got; ++i)
      found.emplace_back(devicePath(list[i].hDevice), list[i].hDevice);
    std::ranges::sort(found);
    std::lock_guard lock(_mutex);
    for (const auto &[path, handle] : found)
      add(handle);
  }

  // Null for what is neither a keyboard nor a mouse.
  Device *add(HANDLE handle) {
    if (Device *known = find(handle))
      return known;
    RID_DEVICE_INFO info{};
    info.cbSize = sizeof info;
    UINT size = sizeof info;
    const UINT got =
        GetRawInputDeviceInfoW(handle, RIDI_DEVICEINFO, &info, &size);
    if (got == 0 || got == static_cast<UINT>(-1) || info.dwType == RIM_TYPEHID)
      return nullptr;
    Device device;
    device.handle = handle;
    device.name = uniqueName(
        describe(devicePath(handle),
                 info.dwType == RIM_TYPEKEYBOARD ? "Keyboard" : "Mouse"));
    _devices.push_back(std::move(device));
    return &_devices.back();
  }

  void remove(HANDLE handle) {
    if (Device *device = find(handle)) {
      letGo(*device);
      std::erase_if(_devices,
                    [&](const Device &d) { return d.handle == handle; });
    }
  }

  Device *find(HANDLE handle) {
    const auto it = std::ranges::find(_devices, handle, &Device::handle);
    return it == _devices.end() ? nullptr : &*it;
  }

  // Two of the same keyboard get "Name" and "Name #2", so each can be told
  // apart.
  std::string uniqueName(const std::string &name) const {
    std::string candidate = name;
    for (int n = 2; std::ranges::find(_devices, candidate, &Device::name) !=
                    _devices.end();
         ++n)
      candidate = name + " #" + std::to_string(n);
    return candidate;
  }

  // What the device held down goes up: its releases will not be heard.
  void letGo(Device &device) {
    for (size_t k = 0; k < kPhKeyCount; ++k)
      if (device.keysDown.test(k))
        _server.submitKey(PhInputScope::System, static_cast<PhKey>(k),
                          PhKeyRecord::Action::Release, device.name);
    device.keysDown.reset();
    for (uint8_t b = 0; b < 8; ++b)
      if (device.buttonsDown & (1u << b)) {
        PhPointerRecord record;
        record.kind = PhPointerRecord::Kind::Release;
        record.button = static_cast<PhMouseButton>(b);
        _server.submitPointer(PhInputScope::System, record, {}, device.name);
      }
    device.buttonsDown = 0;
  }

  void letGoOfAll() {
    for (auto &device : _devices)
      letGo(device);
    letGo(_unnamed);
  }

  // ── Input ────────────────────────────────────────────────────────────────

  void read(HRAWINPUT handle) {
    RAWINPUT input;
    UINT size = sizeof input;
    if (GetRawInputData(handle, RID_INPUT, &input, &size,
                        sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
      return;
    std::lock_guard lock(_mutex);
    // What another program made up (SendInput, a remote desktop tool) comes
    // from no device.
    Device *known = input.header.hDevice ? add(input.header.hDevice) : nullptr;
    Device &device = known ? *known : _unnamed;
    if (input.header.dwType == RIM_TYPEKEYBOARD)
      handleKey(device, input.data.keyboard);
    else if (input.header.dwType == RIM_TYPEMOUSE)
      handleMouse(device, input.data.mouse);
  }

  void handleKey(Device &device, const RAWKEYBOARD &event) {
    // VK_PACKET is a character sent as if typed: its code is not a key's.
    if (event.MakeCode == KEYBOARD_OVERRUN_MAKE_CODE || event.VKey == VK_PACKET)
      return;
    uint32_t code = event.MakeCode;
    bool e0 = event.Flags & RI_KEY_E0;
    bool e1 = event.Flags & RI_KEY_E1;
    if (code == 0) {
      // Made up by a program that named only the virtual key.
      const UINT mapped = MapVirtualKeyW(event.VKey, MAPVK_VK_TO_VSC_EX);
      code = mapped & 0xFF;
      e0 = e0 || (mapped >> 8) == 0xE0;
      e1 = e1 || (mapped >> 8) == 0xE1;
    }
    const PhKey key = phKeyFromRawInput(code, e0, e1, event.VKey);
    if (key == PhKey::None)
      return;
    const auto k = static_cast<size_t>(key);
    PhKeyRecord::Action action = PhKeyRecord::Action::Release;
    if (!(event.Flags & RI_KEY_BREAK))
      action = device.keysDown.test(k) ? PhKeyRecord::Action::Repeat
                                       : PhKeyRecord::Action::Press;
    device.keysDown.set(k, action != PhKeyRecord::Action::Release);
    _server.submitKey(PhInputScope::System, key, action, device.name);
  }

  void handleMouse(Device &device, const RAWMOUSE &event) {
    move(device, event);

    // The buttons come as they are on the mouse; which is the main one is a
    // setting, and applications get them with it applied.
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const PhMouseButton left =
        swapped ? PhMouseButton::Right : PhMouseButton::Left;
    const PhMouseButton right =
        swapped ? PhMouseButton::Left : PhMouseButton::Right;
    const struct {
      USHORT down, up;
      PhMouseButton button;
    } buttons[] = {
        {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP, left},
        {RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP, right},
        {RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP,
         PhMouseButton::Middle},
        {RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP, PhMouseButton::Back},
        {RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP, PhMouseButton::Forward},
    };
    for (const auto &[down, up, which] : buttons) {
      if (event.usButtonFlags & down)
        button(device, which, true);
      if (event.usButtonFlags & up)
        button(device, which, false);
    }

    if (event.usButtonFlags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) {
      const float notches =
          static_cast<float>(static_cast<SHORT>(event.usButtonData)) /
          static_cast<float>(WHEEL_DELTA);
      PhPointerRecord record;
      record.kind = PhPointerRecord::Kind::Wheel;
      (event.usButtonFlags & RI_MOUSE_WHEEL ? record.dy : record.dx) = notches;
      _server.submitPointer(PhInputScope::System, record, {}, device.name);
    }
  }

  void move(Device &device, const RAWMOUSE &event) {
    PhPointerRecord record;
    record.kind = PhPointerRecord::Kind::Move;
    if (event.usFlags & MOUSE_MOVE_ABSOLUTE) {
      // 0..65535 across the main screen, or all of them.
      const bool all = event.usFlags & MOUSE_VIRTUAL_DESKTOP;
      const std::pair<float, float> at{
          static_cast<float>(event.lLastX) / 65535.0f *
              static_cast<float>(
                  GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN)),
          static_cast<float>(event.lLastY) / 65535.0f *
              static_cast<float>(
                  GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN))};
      if (device.absolute == at)
        return;
      if (device.absolute) {
        record.dx = at.first - device.absolute->first;
        record.dy = at.second - device.absolute->second;
      }
      device.absolute = at;
    } else {
      // As the device measured it, before the system's acceleration.
      record.dx = static_cast<float>(event.lLastX);
      record.dy = static_cast<float>(event.lLastY);
      if (record.dx == 0.0f && record.dy == 0.0f)
        return;
    }
    place(record);
    _server.submitPointer(PhInputScope::System, record, {}, device.name);
    _lastMoved = device.name;
    SetTimer(_window, kSettleTimer, kSettleMs, nullptr);
  }

  void button(Device &device, PhMouseButton which, bool down) {
    const unsigned bit = 1u << static_cast<unsigned>(which);
    device.buttonsDown = static_cast<uint8_t>(down ? device.buttonsDown | bit
                                                   : device.buttonsDown & ~bit);
    PhPointerRecord record;
    record.kind =
        down ? PhPointerRecord::Kind::Press : PhPointerRecord::Kind::Release;
    record.button = which;
    place(record);
    _server.submitPointer(PhInputScope::System, record, {}, device.name);
  }

  void place(PhPointerRecord &record) {
    const std::optional<POINT> at = cursorPosition();
    if (!at)
      return;
    record.hasPosition = true;
    std::tie(record.x, record.y) = toDesktop(*at);
    _told = *at;
  }

  // The report of a movement can be read before the system has moved the
  // pointer by it: once the mouse rests, where it came to is told.
  void settle() {
    std::lock_guard lock(_mutex);
    const std::optional<POINT> at = cursorPosition();
    if (!at || (at->x == _told.x && at->y == _told.y))
      return;
    PhPointerRecord record;
    record.kind = PhPointerRecord::Kind::Move;
    place(record);
    _server.submitPointer(PhInputScope::System, record, {}, _lastMoved);
  }

  static thread_local PhRawInputGlobalInput *tlsSelf; // for onDesktopSwitch

  PhInputServer &_server;
  HWND _window = nullptr; // set before start() returns
  std::vector<std::string> _grabbed;
  mutable std::mutex _mutex; // everything below
  std::vector<Device> _devices;
  Device _unnamed;
  std::string _lastMoved;
  POINT _told{};
  std::jthread _thread;
};

thread_local PhRawInputGlobalInput *PhRawInputGlobalInput::tlsSelf = nullptr;

} // namespace

std::unique_ptr<PhGlobalInput>
phCreateRawInputGlobalInput(PhInputServer &server) {
  return std::make_unique<PhRawInputGlobalInput>(server);
}

#endif
