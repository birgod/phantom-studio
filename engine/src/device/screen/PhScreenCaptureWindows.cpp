#ifdef _WIN32

// clang-format off: windows.h goes first, and COM before C++/WinRT, which then
// knows its interfaces
#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <shobjidl.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
// clang-format on

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "device/screen/PhScreenCapture.hpp"
#include "device/screen/PhScreenPacing.hpp"
#include "video/PhVideoFramePool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace capture = winrt::Windows::Graphics::Capture;
namespace direct3d = winrt::Windows::Graphics::DirectX::Direct3D11;
using winrt::Windows::Foundation::Metadata::ApiInformation;
constexpr auto kPixels = winrt::Windows::Graphics::DirectX::DirectXPixelFormat::
    B8G8R8A8UIntNormalized;

// Every thread that has no apartment of its own is in the shared one from here
// on. It never ends: what the picker gives is used after the thread it was
// asked on.
void enterRuntime() {
  static const HRESULT entered = [] {
    CO_MTA_USAGE_COOKIE forGood = nullptr;
    return CoIncrementMTAUsage(&forGood);
  }();
  winrt::check_hresult(entered);
}

std::string said(const winrt::hresult_error &error) {
  std::string text = winrt::to_string(error.message());
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' ||
                           text.back() == ' ' || text.back() == '.'))
    text.pop_back();
  return text.empty() ? std::format("error {:08x}",
                                    static_cast<uint32_t>(error.code().value))
                      : text;
}

// ── What there is to capture ─────────────────────────────────────────────

// A screen, or a window, by names it has again tomorrow.
struct Place {
  HMONITOR screen = nullptr;
  HWND window = nullptr;
  std::wstring device;               // of a screen: the device's own name
  DWORD process = 0;                 // of a window
  std::wstring program, kind, title; // of a window

  // A window goes by itself for as long as it is open, whatever its title
  // becomes, and by its names after that.
  std::string token() const {
    const std::wstring text =
        screen ? L"screen\n" + device
               : std::format(L"window {} {}\n{}\n{}\n{}",
                             reinterpret_cast<uintptr_t>(window), process,
                             program, kind, title);
    return winrt::to_string(text);
  }
  bool isThere() const;
  // Null when Windows will not have it captured.
  capture::GraphicsCaptureItem item() const {
    const auto factory =
        winrt::get_activation_factory<capture::GraphicsCaptureItem,
                                      IGraphicsCaptureItemInterop>();
    capture::GraphicsCaptureItem made{nullptr};
    const winrt::guid id = winrt::guid_of<capture::GraphicsCaptureItem>();
    const HRESULT result =
        screen ? factory->CreateForMonitor(screen, id, winrt::put_abi(made))
               : factory->CreateForWindow(window, id, winrt::put_abi(made));
    return SUCCEEDED(result) ? made : nullptr;
  }
};

std::vector<Place> screens() {
  std::vector<Place> found;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info))
          return TRUE;
        Place place;
        place.screen = monitor;
        // Which output it is on may be another one tomorrow; the device's
        // interface is the screen's.
        DISPLAY_DEVICEW device{};
        device.cb = sizeof(device);
        place.device = EnumDisplayDevicesW(info.szDevice, 0, &device,
                                           EDD_GET_DEVICE_INTERFACE_NAME) &&
                               device.DeviceID[0]
                           ? device.DeviceID
                           : info.szDevice;
        reinterpret_cast<std::vector<Place> *>(list)->push_back(
            std::move(place));
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  return found;
}

bool Place::isThere() const {
  if (window)
    return IsWindow(window);
  const std::vector<Place> now = screens();
  return std::any_of(now.begin(), now.end(), [&](const Place &place) {
    return place.device == device;
  });
}

std::wstring programOf(DWORD id) {
  const HANDLE process =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
  if (!process)
    return {};
  wchar_t path[1024];
  DWORD length = static_cast<DWORD>(std::size(path));
  const bool named = QueryFullProcessImageNameW(process, 0, path, &length);
  CloseHandle(process);
  const std::wstring whole(path, named ? length : 0);
  return whole.substr(whole.find_last_of(L'\\') + 1);
}

// The front one first.
std::vector<Place> windows() {
  std::vector<Place> found;
  EnumWindows(
      [](HWND window, LPARAM list) -> BOOL {
        if (!IsWindowVisible(window))
          return TRUE;
        // On another desktop, or an app's that is asleep.
        DWORD cloaked = 0;
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        // ⚠️ Not GetWindowText: of a window of ours it waits for the thread the
        // window is on, which may be waiting for this one.
        wchar_t title[512];
        const int length = InternalGetWindowText(
            window, title, static_cast<int>(std::size(title)));
        if (cloaked || length <= 0)
          return TRUE;
        wchar_t kind[256];
        const int kindLength =
            GetClassNameW(window, kind, static_cast<int>(std::size(kind)));
        Place place;
        place.window = window;
        place.title.assign(title, length);
        place.kind.assign(kind, std::max(kindLength, 0));
        GetWindowThreadProcessId(window, &place.process);
        place.program = programOf(place.process);
        reinterpret_cast<std::vector<Place> *>(list)->push_back(
            std::move(place));
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  return found;
}

// Which one the picker's is. It does not say, but the same made here is called
// the same and as large. Several are when windows are alike.
std::vector<Place> placesOf(const capture::GraphicsCaptureItem &picked) {
  const winrt::hstring name = picked.DisplayName();
  const auto size = picked.Size();
  const auto same = [&](const Place &place) {
    const auto item = place.item();
    return item && item.DisplayName() == name && item.Size() == size;
  };
  std::vector<Place> found;
  for (Place &place : windows())
    if (place.title == name && same(place))
      found.push_back(std::move(place));
  if (found.empty())
    for (Place &place : screens())
      if (same(place))
        found.push_back(std::move(place));
  return found;
}

// What a token stands for now, or why there is none.
std::optional<Place> placeOf(const std::string &token, std::string &why) {
  std::vector<std::wstring> parts(1);
  for (const wchar_t letter : std::wstring(winrt::to_hstring(token)))
    if (letter == L'\n' && parts.size() < 4)
      parts.emplace_back();
    else
      parts.back() += letter;
  parts.resize(4);
  if (parts[0] == L"screen") {
    for (Place &place : screens())
      if (place.device == parts[1])
        return std::move(place);
    why = "The screen that was chosen is not connected.";
    return std::nullopt;
  }
  // The very one; or one of that title; or, as a title changes with what is
  // open in it, the program's front window, which goes by the old title still.
  uintptr_t handle = 0;
  DWORD process = 0;
  std::wistringstream(parts[0].substr(parts[0].find(L' ') + 1)) >> handle >>
      process;
  std::optional<Place> titled, next;
  for (Place &place : windows()) {
    if (place.program != parts[1] || place.kind != parts[2])
      continue;
    if (reinterpret_cast<uintptr_t>(place.window) == handle &&
        place.process == process)
      return std::move(place);
    if (!titled && place.title == parts[3])
      titled = std::move(place);
    else if (!next)
      next = std::move(place);
  }
  if (titled)
    return titled;
  if (next)
    next->title = parts[3];
  else
    why = std::format("The window that was chosen is not open: {} ({}).",
                      winrt::to_string(parts[3]), winrt::to_string(parts[1]));
  return next;
}

// ── Asking ───────────────────────────────────────────────────────────────

class ItemGrant final : public PhScreenGrant {
public:
  ItemGrant(capture::GraphicsCaptureItem item, std::vector<Place> places)
      : _item(std::move(item)), _places(std::move(places)) {}
  // None when it may be any of several: another one would be captured the next
  // time.
  std::string token() const override {
    return _places.size() == 1 ? _places.front().token() : std::string();
  }
  const capture::GraphicsCaptureItem &item() const { return _item; }
  bool isScreen() const { return !_places.empty() && _places.front().screen; }
  // ⚠️ Looked up, as the item's Closed is no help: it comes to the thread that
  // made the item, when that takes its messages. The one that asked has ended.
  bool isGone() const {
    return !_places.empty() &&
           std::none_of(_places.begin(), _places.end(),
                        [](const Place &place) { return place.isThere(); });
  }

private:
  capture::GraphicsCaptureItem _item;
  std::vector<Place> _places; // what it is, or may be
};

// The window the picker belongs to: ours in front, or any of ours.
HWND ownWindow() {
  const auto isOurs = [](HWND window) {
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    return id == GetCurrentProcessId();
  };
  if (const HWND front = GetForegroundWindow(); front && isOurs(front))
    return front;
  for (const Place &place : windows())
    if (isOurs(place.window))
      return place.window;
  return GetDesktopWindow();
}

// The pickers that are open, of whatever program: each a frame of the shell's
// around a window of the picker's own.
std::vector<HWND> pickers() {
  std::vector<HWND> found;
  EnumWindows(
      [](HWND window, LPARAM list) -> BOOL {
        wchar_t kind[64];
        if (!IsWindowVisible(window) ||
            GetClassNameW(window, kind, static_cast<int>(std::size(kind))) <=
                0 ||
            std::wstring_view(kind) != L"ApplicationFrameWindow")
          return TRUE;
        DWORD id = 0;
        if (const HWND inner = FindWindowExW(
                window, nullptr, L"Windows.UI.Core.CoreWindow", nullptr))
          GetWindowThreadProcessId(inner, &id);
        if (id && programOf(id) == L"CapturePicker.exe")
          reinterpret_cast<std::vector<HWND> *>(list)->push_back(window);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  return found;
}

// Closes the picker that has come since there were `before`. Cancelling what
// was asked leaves it open, with nobody to hear what is picked. It may only be
// on its way yet.
void closePicker(const std::vector<HWND> &before) {
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  for (bool closed = false;
       !closed && std::chrono::steady_clock::now() < end;) {
    for (const HWND picker : pickers())
      if (std::find(before.begin(), before.end(), picker) == before.end())
        closed = PostMessageW(picker, WM_CLOSE, 0, 0) || closed;
    if (!closed)
      Sleep(20);
  }
}

// Null when nothing was picked, or `waiting` ended it. The picker wants a
// thread with an apartment and messages of its own.
capture::GraphicsCaptureItem pick(const std::function<bool()> &waiting) {
  struct Apartment {
    Apartment() {
      winrt::init_apartment(winrt::apartment_type::single_threaded);
    }
    ~Apartment() { winrt::uninit_apartment(); }
  } const apartment;
  const capture::GraphicsCapturePicker picker;
  winrt::check_hresult(
      picker.as<::IInitializeWithWindow>()->Initialize(ownWindow()));
  const std::vector<HWND> before = pickers();
  const auto picking = picker.PickSingleItemAsync();
  while (picking.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
    if (!waiting()) {
      picking.Cancel();
      closePicker(before);
      return nullptr;
    }
    MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT,
                                MWMO_INPUTAVAILABLE);
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  return picking.GetResults();
}

// ── Capturing ────────────────────────────────────────────────────────────

// Set from the system's threads, which may be at it while a capture goes.
struct Signal {
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  Signal() = default;
  ~Signal() { CloseHandle(event); }
  Signal(const Signal &) = delete;
  Signal &operator=(const Signal &) = delete;
};

class WindowsCapture final : public PhScreenCapture {
public:
  WindowsCapture(std::shared_ptr<ItemGrant> grant, bool cursor,
                 PictureListener listener)
      : _grant(std::move(grant)), _cursor(cursor),
        _listener(std::move(listener)) {}
  ~WindowsCapture() override {
    try {
      end();
    } catch (const winrt::hresult_error &error) {
      PH_LOG_WARN("Screen Capture: {}", said(error));
    }
  }

  void start() {
    makeDevice();
    _size = _grant->item().Size();
    begin();
  }

  State pump(std::chrono::milliseconds budget) override {
    WaitForSingleObject(_signal->event,
                        static_cast<DWORD>(_pacing.wait(budget).count()));
    if (const auto now = std::chrono::steady_clock::now(); now >= _look) {
      _look = now + kLookEvery;
      if (_grant->isGone()) {
        if (!_grant->isScreen())
          return State::Ended;
        // One comes back, unlike a window.
        _error = "The screen that was captured is not connected any more.";
        return State::Failed;
      }
    }
    try {
      collect();
      if (_owed && std::chrono::steady_clock::now() >= *_owed) {
        // It does not come by itself. The first of a new session always does.
        _owed.reset();
        end();
        begin();
      }
      if (_pacing.take())
        give();
    } catch (const winrt::hresult_error &error) {
      _error = std::format("Windows stopped the capture: {}.", said(error));
      return State::Failed;
    }
    return State::Running;
  }

  std::string error() const override { return _error; }
  int width() const override { return _width; }
  int height() const override { return _height; }
  void setCrop(const PhScreenCrop &crop) override { _pacing.setCrop(crop); }
  void setMaxRate(double perSecond) override { _pacing.setMaxRate(perSecond); }

private:
  // One is held here, and another is on its way.
  static constexpr int kFrames = 3;
  static constexpr std::chrono::milliseconds kLookEvery{500};
  static constexpr std::chrono::milliseconds kOwedWithin{100};

  void begin() {
    _frames = capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
        _wrapped, kPixels, kFrames, _size);
    _arrived = _frames.FrameArrived(
        winrt::auto_revoke, [signal = _signal](const auto &, const auto &) {
          SetEvent(signal->event);
        });
    _session = _frames.CreateCaptureSession(_grant->item());
    setUp(_session);
    _session.StartCapture();
  }
  void end() {
    _arrived.revoke();
    _frame = nullptr;
    if (_session)
      _session.Close();
    if (_frames)
      _frames.Close();
  }

  void makeDevice() {
    HRESULT result = E_FAIL;
    for (const auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
      result = D3D11CreateDevice(
          nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
          D3D11_SDK_VERSION, _device.put(), nullptr, _context.put());
      if (SUCCEEDED(result))
        break;
    }
    winrt::check_hresult(result);
    // The system draws with it from a thread of its own.
    if (const auto shared = _context.try_as<ID3D11Multithread>())
      shared->SetMultithreadProtected(TRUE);
    winrt::com_ptr<::IInspectable> wrapped;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(
        _device.as<IDXGIDevice>().get(), wrapped.put()));
    _wrapped = wrapped.as<direct3d::IDirect3DDevice>();
  }

  // What not every Windows has.
  void setUp(const capture::GraphicsCaptureSession &session) const {
    const auto has = [](const wchar_t *property) {
      return ApiInformation::IsPropertyPresent(
          winrt::name_of<capture::GraphicsCaptureSession>(), property);
    };
    try {
      if (has(L"IsCursorCaptureEnabled"))
        session.IsCursorCaptureEnabled(_cursor);
      if (has(L"IsBorderRequired")) {
        // The yellow frame around what is captured, where it may be left out.
        capture::GraphicsCaptureAccess::RequestAccessAsync(
            capture::GraphicsCaptureAccessKind::Borderless)
            .get();
        session.IsBorderRequired(false);
      }
    } catch (const winrt::hresult_error &error) {
      PH_LOG_INFO("Screen Capture: as Windows has it by itself: {}",
                  said(error));
    }
  }

  // The newest there is.
  void collect() {
    while (const auto frame = _frames.TryGetNextFrame()) {
      if (_frame)
        _frame.Close();
      _frame = frame;
      _pacing.holds();
    }
    if (!_frame)
      return;
    if (const auto size = _frame.ContentSize(); size != _size) {
      // The window is another size. The frames so far go with the change.
      fetch();
      if (size.Width > 0 && size.Height > 0) {
        // Of a larger one a part is missing until the next frame. ⚠️ Of a
        // window where nothing moves there may be none.
        if (_copied != size)
          _owed = std::chrono::steady_clock::now() + kOwedWithin;
        _size = size;
        _frames.Recreate(_wrapped, kPixels, kFrames, _size);
      }
    } else {
      _owed.reset();
    }
  }

  // Copies the frame that is held to where it can be read from, and lets go of
  // it. The copy stays: a screen where nothing moves sends no more.
  void fetch() {
    const auto access = _frame.Surface()
                            .as<::Windows::Graphics::DirectX::Direct3D11::
                                    IDirect3DDxgiInterfaceAccess>();
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC own{};
    if (_copy)
      _copy->GetDesc(&own);
    if (own.Width != desc.Width || own.Height != desc.Height) {
      own = desc;
      own.MipLevels = own.ArraySize = 1;
      own.Usage = D3D11_USAGE_STAGING;
      own.BindFlags = 0;
      own.MiscFlags = 0;
      own.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      _copy = nullptr;
      winrt::check_hresult(
          _device->CreateTexture2D(&own, nullptr, _copy.put()));
    }
    _context->CopyResource(_copy.get(), texture.get());
    const auto size = _frame.ContentSize();
    _copied = {std::min(size.Width, static_cast<int32_t>(desc.Width)),
               std::min(size.Height, static_cast<int32_t>(desc.Height))};
    _time = std::chrono::duration_cast<std::chrono::nanoseconds>(
                _frame.SystemRelativeTime())
                .count();
    _frame.Close();
    _frame = nullptr;
  }

  void give() {
    if (_frame)
      fetch();
    if (!_copy)
      return;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(
        _context->Map(_copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
    PhScreenPixels pixels;
    pixels.data = static_cast<const uint8_t *>(mapped.pData);
    pixels.width = _copied.Width;
    pixels.height = _copied.Height;
    pixels.stride = static_cast<int>(mapped.RowPitch);
    std::shared_ptr<PhImage> image =
        phScreenPicture(pixels, _pacing.crop(), _pool);
    _context->Unmap(_copy.get(), 0);
    if (!image)
      return;
    _width = pixels.width;
    _height = pixels.height;
    _listener(std::move(image), _time);
  }

  std::shared_ptr<ItemGrant> _grant;
  bool _cursor;
  PictureListener _listener;
  std::shared_ptr<Signal> _signal = std::make_shared<Signal>();

  winrt::com_ptr<ID3D11Device> _device;
  winrt::com_ptr<ID3D11DeviceContext> _context;
  direct3d::IDirect3DDevice _wrapped{nullptr};
  capture::Direct3D11CaptureFramePool _frames{nullptr};
  capture::GraphicsCaptureSession _session{nullptr};
  capture::Direct3D11CaptureFramePool::FrameArrived_revoker _arrived;
  winrt::Windows::Graphics::SizeInt32 _size{};

  capture::Direct3D11CaptureFrame _frame{nullptr}; // held, not yet copied
  winrt::com_ptr<ID3D11Texture2D> _copy;
  winrt::Windows::Graphics::SizeInt32 _copied{};
  int64_t _time = 0;
  std::chrono::steady_clock::time_point _look{}; // whether it is still there
  // When the rest of a window that grew is to be there.
  std::optional<std::chrono::steady_clock::time_point> _owed;
  PhScreenPacing _pacing;
  PhVideoFramePool _pool;
  std::string _error;
  int _width = 0, _height = 0;
};

} // namespace

std::shared_ptr<PhScreenGrant>
PhScreenCapture::ask(const Request &request,
                     const std::function<bool()> &waiting, std::string &why) {
  try {
    enterRuntime();
    if (!capture::GraphicsCaptureSession::IsSupported()) {
      why = "This Windows cannot capture screens: it needs Windows 10, version "
            "1903 or newer.";
      return nullptr;
    }
    if (!request.token.empty()) {
      auto place = placeOf(request.token, why);
      if (!place)
        return nullptr;
      auto item = place->item();
      if (!item) {
        why = "Windows does not let what was chosen be captured.";
        return nullptr;
      }
      return std::make_shared<ItemGrant>(std::move(item),
                                         std::vector<Place>{*std::move(place)});
    }
    auto item = pick(waiting);
    if (!item)
      return nullptr;
    std::vector<Place> places = placesOf(item);
    return std::make_shared<ItemGrant>(std::move(item), std::move(places));
  } catch (const winrt::hresult_error &error) {
    why = std::format("Windows does not let a screen be chosen: {}.",
                      said(error));
    return nullptr;
  }
}

std::unique_ptr<PhScreenCapture>
PhScreenCapture::open(std::shared_ptr<PhScreenGrant> grant, bool cursor,
                      PictureListener listener, std::string &why) {
  auto item = std::dynamic_pointer_cast<ItemGrant>(std::move(grant));
  if (!item) {
    why = "Nothing was chosen to be captured.";
    return nullptr;
  }
  try {
    enterRuntime();
    auto made = std::make_unique<WindowsCapture>(std::move(item), cursor,
                                                 std::move(listener));
    made->start();
    return made;
  } catch (const winrt::hresult_error &error) {
    why = std::format("Windows does not capture it: {}.", said(error));
    return nullptr;
  }
}

#endif
