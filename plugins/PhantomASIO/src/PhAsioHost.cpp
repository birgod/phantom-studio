#include "PhAsioHost.hpp"

#include <core/PhLog.hpp>
#include <os/PhThread.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <thread>

#include <windows.h>
#include <objbase.h>

// Last, and here only: the SDK's headers define short all-caps names (MAC,
// PPC, WINDOWS, SUN) as macros.
#include <iasiodrv.h>

namespace {

std::string narrow(const wchar_t *wide) {
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1)
    return {};
  std::string out(static_cast<size_t>(size - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring widen(const std::string &text, UINT codePage = CP_UTF8) {
  const int size =
      MultiByteToWideChar(codePage, 0, text.c_str(), -1, nullptr, 0);
  if (size <= 1)
    return {};
  std::wstring out(static_cast<size_t>(size - 1), L'\0');
  MultiByteToWideChar(codePage, 0, text.c_str(), -1, out.data(), size);
  return out;
}

// A driver writes its messages in the machine's own code page, or in this
// process's (UTF-8) when Windows made the text for it.
std::string fromDriver(const char *text) {
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0))
    return text;
  DWORD codePage = CP_ACP;
  GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT,
                  LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                  reinterpret_cast<LPWSTR>(&codePage),
                  sizeof(codePage) / sizeof(wchar_t));
  return narrow(widen(text, codePage).c_str());
}

constexpr const wchar_t *kDriversKey = L"SOFTWARE\\ASIO";

// Each installed driver is a key under HKLM\SOFTWARE\ASIO named after it,
// holding the class id it is created by.
struct Installed {
  std::string name;
  CLSID classId;
};

std::vector<Installed> installedDrivers() {
  std::vector<Installed> found;
  HKEY root = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kDriversKey, 0, KEY_READ, &root) !=
      ERROR_SUCCESS)
    return found;
  for (DWORD index = 0;; ++index) {
    wchar_t name[256];
    DWORD length = static_cast<DWORD>(std::size(name));
    if (RegEnumKeyExW(root, index, name, &length, nullptr, nullptr, nullptr,
                      nullptr) != ERROR_SUCCESS)
      break;
    wchar_t text[64];
    DWORD size = sizeof(text);
    if (RegGetValueW(root, name, L"CLSID", RRF_RT_REG_SZ, nullptr, text,
                     &size) != ERROR_SUCCESS)
      continue;
    Installed driver;
    if (CLSIDFromString(text, &driver.classId) != NOERROR)
      continue;
    driver.name = narrow(name);
    found.push_back(std::move(driver));
  }
  RegCloseKey(root);
  return found;
}

PhAsioSampleType sampleTypeOf(ASIOSampleType type) {
  switch (type) {
  case ASIOSTInt16LSB:
    return PhAsioSampleType::Int16;
  case ASIOSTInt24LSB:
    return PhAsioSampleType::Int24;
  case ASIOSTInt32LSB:
    return PhAsioSampleType::Int32;
  case ASIOSTFloat32LSB:
    return PhAsioSampleType::Float32;
  case ASIOSTFloat64LSB:
    return PhAsioSampleType::Float64;
  case ASIOSTInt32LSB16:
    return PhAsioSampleType::Int32_16;
  case ASIOSTInt32LSB18:
    return PhAsioSampleType::Int32_18;
  case ASIOSTInt32LSB20:
    return PhAsioSampleType::Int32_20;
  case ASIOSTInt32LSB24:
    return PhAsioSampleType::Int32_24;
  default:
    return PhAsioSampleType::Unsupported;
  }
}

// The driver's callbacks are plain functions with no pointer back to whoever
// they are for, which is half of why one driver is loaded at a time. This is
// who they are for.
std::atomic<PhAsioDriverSink *> gSink{nullptr};

void onBufferSwitch(long half, ASIOBool /*directProcess*/) {
  if (PhAsioDriverSink *sink = gSink.load())
    sink->bufferSwitch(static_cast<int>(half));
}

ASIOTime *onBufferSwitchTimeInfo(ASIOTime * /*time*/, long half,
                                 ASIOBool directProcess) {
  onBufferSwitch(half, directProcess);
  return nullptr;
}

void onSampleRateDidChange(ASIOSampleRate rate) {
  if (PhAsioDriverSink *sink = gSink.load())
    sink->sampleRateChanged(rate);
}

long onAsioMessage(long selector, long value, void * /*message*/,
                   double * /*opt*/) {
  switch (selector) {
  case kAsioSelectorSupported:
    return value == kAsioEngineVersion || value == kAsioResetRequest ||
                   value == kAsioResyncRequest || value == kAsioLatenciesChanged
               ? 1
               : 0;
  case kAsioEngineVersion:
    return 2;
  // The driver's settings changed under the stream, or it was unplugged. It
  // has to be closed and opened again, and not from inside its own call: the
  // stream reports itself lost, and whoever holds it does the rest.
  case kAsioResetRequest:
    if (PhAsioDriverSink *sink = gSink.load())
      sink->resetRequested();
    return 1;
  case kAsioResyncRequest:
  case kAsioLatenciesChanged:
    return 1;
  // A new buffer size is not taken in place (kAsioBufferSizeChange), so the
  // driver asks for a reset instead; and blocks carry no timestamps here.
  default:
    return 0;
  }
}

ASIOCallbacks gCallbacks = {&onBufferSwitch, &onSampleRateDidChange,
                            &onAsioMessage, &onBufferSwitchTimeInfo};

} // namespace

struct PhAsioHost::Impl {
  // ── The driver's thread ───────────────────────────────────────────────────
  std::thread thread;
  std::atomic<DWORD> threadId{0};
  HANDLE wake = nullptr;
  std::mutex mutex;
  std::deque<std::function<void()>> tasks;
  bool stopping = false;
  std::atomic<bool> finished{false};
  // Its own window, which is what a driver is handed as the application's:
  // some will not start without one, and it parents their settings window.
  HWND window = nullptr;
  // The loaded driver. Touched on that thread only.
  IASIO *current = nullptr;

  // ── Which driver is loaded ────────────────────────────────────────────────
  std::mutex slotMutex;
  std::condition_variable slotChanged;
  bool taken = false;
  // The stream on it has stopped and is closing, so the slot is about to be
  // free: worth waiting for, where a driver in use is not.
  bool retiring = false;
  std::string loaded;

  class Driver;

  void loop() {
    PhThread::setCurrentThreadName("PhAsio");
    threadId.store(GetCurrentThreadId());
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    window = CreateWindowExW(0, L"STATIC", L"Phantom Studio", WS_OVERLAPPED, 0,
                             0, 0, 0, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    for (;;) {
      MsgWaitForMultipleObjects(1, &wake, FALSE, INFINITE, QS_ALLINPUT);
      std::deque<std::function<void()>> ready;
      bool stop = false;
      {
        std::lock_guard lock(mutex);
        ready.swap(tasks);
        stop = stopping;
      }
      for (const auto &task : ready)
        task();
      MSG message;
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
      if (stop)
        break;
    }
    if (window)
      DestroyWindow(window);
    if (SUCCEEDED(com))
      CoUninitialize();
    finished.store(true);
  }

  // Queue a task for the driver's thread. False once that thread is going.
  bool post(std::function<void()> task) {
    {
      std::lock_guard lock(mutex);
      if (stopping)
        return false;
      tasks.push_back(std::move(task));
    }
    SetEvent(wake);
    return true;
  }

  // Run a task on the driver's thread and wait for it. A driver that never
  // returns from a call keeps the caller: there is no taking a call back.
  void run(const std::function<void()> &task) {
    if (GetCurrentThreadId() == threadId.load()) {
      task();
      return;
    }
    struct Done {
      std::mutex mutex;
      std::condition_variable changed;
      bool done = false;
    };
    auto done = std::make_shared<Done>();
    const bool queued = post([&task, done] {
      task();
      {
        std::lock_guard lock(done->mutex);
        done->done = true;
      }
      done->changed.notify_one();
    });
    if (!queued)
      return;
    std::unique_lock lock(done->mutex);
    done->changed.wait(lock, [&] { return done->done; });
  }

  void release() {
    {
      std::lock_guard lock(slotMutex);
      taken = false;
      retiring = false;
      loaded.clear();
    }
    slotChanged.notify_all();
  }
};

// One loaded driver. Every call goes to the driver's thread, except the one
// the driver model says is made from inside its own callback.
class PhAsioHost::Impl::Driver : public PhAsioDriver {
private:
  std::shared_ptr<Impl> _host;
  IASIO *_driver;
  std::string _name;

  bool call(const std::function<ASIOError()> &what) {
    ASIOError result = ASE_NotPresent;
    _host->run([&] { result = what(); });
    return result == ASE_OK;
  }

public:
  Driver(std::shared_ptr<Impl> host, IASIO *driver, std::string name)
      : _host(std::move(host)), _driver(driver), _name(std::move(name)) {}

  ~Driver() override {
    _host->run([this] {
      _host->current = nullptr;
      _driver->Release();
    });
    _host->release();
  }

  std::string name() const override { return _name; }

  bool channelCounts(int *inputs, int *outputs) override {
    long in = 0;
    long out = 0;
    const bool ok = call([&] { return _driver->getChannels(&in, &out); });
    *inputs = static_cast<int>(in);
    *outputs = static_cast<int>(out);
    return ok;
  }

  bool bufferSizes(BufferSizes *sizes) override {
    long minimum = 0;
    long maximum = 0;
    long preferred = 0;
    long granularity = 0;
    const bool ok = call([&] {
      return _driver->getBufferSize(&minimum, &maximum, &preferred,
                                    &granularity);
    });
    *sizes = {static_cast<int>(minimum), static_cast<int>(maximum),
              static_cast<int>(preferred), static_cast<int>(granularity)};
    return ok;
  }

  bool canSampleRate(double rate) override {
    return call([&] { return _driver->canSampleRate(rate); });
  }

  double sampleRate() override {
    ASIOSampleRate rate = 0;
    return call([&] { return _driver->getSampleRate(&rate); }) ? rate : 0.0;
  }

  bool setSampleRate(double rate) override {
    return call([&] { return _driver->setSampleRate(rate); });
  }

  bool createBuffers(std::vector<Channel> &channels, int frames,
                     PhAsioDriverSink *sink) override {
    std::vector<ASIOBufferInfo> infos(channels.size());
    for (size_t i = 0; i < channels.size(); ++i) {
      infos[i].isInput = channels[i].input ? ASIOTrue : ASIOFalse;
      infos[i].channelNum = channels[i].index;
      infos[i].buffers[0] = nullptr;
      infos[i].buffers[1] = nullptr;
    }
    // Before the call: a driver may call back as soon as its buffers exist.
    gSink.store(sink);
    const bool ok = call([&] {
      return _driver->createBuffers(infos.data(),
                                    static_cast<long>(infos.size()),
                                    static_cast<long>(frames), &gCallbacks);
    });
    if (!ok) {
      gSink.store(nullptr);
      return false;
    }
    for (size_t i = 0; i < channels.size(); ++i) {
      channels[i].halves[0] = infos[i].buffers[0];
      channels[i].halves[1] = infos[i].buffers[1];
    }
    return true;
  }

  void disposeBuffers() override {
    call([&] { return _driver->disposeBuffers(); });
    gSink.store(nullptr);
  }

  PhAsioSampleType sampleType(bool input, int index) override {
    ASIOChannelInfo info{};
    info.channel = index;
    info.isInput = input ? ASIOTrue : ASIOFalse;
    return call([&] { return _driver->getChannelInfo(&info); })
               ? sampleTypeOf(info.type)
               : PhAsioSampleType::Unsupported;
  }

  bool start() override {
    return call([&] { return _driver->start(); });
  }

  void stop() override {
    call([&] { return _driver->stop(); });
  }

  // The driver's own thread, from inside its callback: not taken anywhere.
  bool outputReady() override { return _driver->outputReady() == ASE_OK; }

  std::string errorMessage() override {
    char text[256] = {};
    _host->run([&] { _driver->getErrorMessage(text); });
    text[sizeof(text) - 1] = '\0';
    return text[0] ? fromDriver(text)
                   : std::string("the driver gave no reason");
  }

  void retire() override {
    std::lock_guard lock(_host->slotMutex);
    _host->retiring = true;
  }
};

PhAsioHost::PhAsioHost() : _impl(std::make_shared<Impl>()) {
  _impl->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  // The thread keeps what it runs on alive, so it can be left behind if a
  // driver never lets it finish.
  _impl->thread = std::thread([impl = _impl] { impl->loop(); });
}

PhAsioHost::~PhAsioHost() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->stopping = true;
  }
  SetEvent(_impl->wake);
  // A driver stuck inside a call would keep this waiting for good. It is
  // given a moment and then left: the alternative is an application that
  // cannot quit.
  const auto patience =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!_impl->finished.load() && std::chrono::steady_clock::now() < patience)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (_impl->finished.load()) {
    _impl->thread.join();
    CloseHandle(_impl->wake);
  } else {
    PH_LOG_WARN("PhantomASIO: the driver's thread did not finish; leaving it");
    _impl->thread.detach();
  }
}

std::vector<std::string> PhAsioHost::drivers() {
  std::vector<std::string> names;
  for (const Installed &driver : installedDrivers())
    names.push_back(driver.name);
  return names;
}

std::unique_ptr<PhAsioDriver> PhAsioHost::load(const std::string &name,
                                               std::string *error) {
  const auto fail = [&](std::string why) {
    if (error)
      *error = std::move(why);
    return nullptr;
  };

  CLSID classId{};
  bool installed = false;
  for (const Installed &driver : installedDrivers())
    if (driver.name == name) {
      classId = driver.classId;
      installed = true;
    }
  if (!installed)
    return fail("no driver of that name is installed");

  {
    std::unique_lock lock(_impl->slotMutex);
    if (_impl->taken && !_impl->retiring)
      return fail("\"" + _impl->loaded +
                  "\" is open, and these drivers are loaded one at a time");
    if (!_impl->slotChanged.wait_for(lock, std::chrono::seconds(5),
                                     [&] { return !_impl->taken; }))
      return fail("the driver that was open has not finished closing");
    _impl->taken = true;
    _impl->retiring = false;
    _impl->loaded = name;
  }

  IASIO *driver = nullptr;
  std::string why = "the driver's thread is not running";
  _impl->run([&] {
    // A driver is its own interface: it is asked for by its class id.
    const HRESULT created =
        CoCreateInstance(classId, nullptr, CLSCTX_INPROC_SERVER, classId,
                         reinterpret_cast<void **>(&driver));
    if (FAILED(created) || !driver) {
      driver = nullptr;
      why = "the driver could not be loaded";
      return;
    }
    if (driver->init(_impl->window) != ASIOTrue) {
      char text[256] = {};
      driver->getErrorMessage(text);
      text[sizeof(text) - 1] = '\0';
      why = text[0] ? fromDriver(text)
                    : std::string("the driver would not start (is the "
                                  "interface connected?)");
      driver->Release();
      driver = nullptr;
      return;
    }
    _impl->current = driver;
  });
  if (!driver) {
    _impl->release();
    return fail(why);
  }
  return std::make_unique<Impl::Driver>(_impl, driver, name);
}

bool PhAsioHost::showControlPanel(const std::string &name) {
  {
    std::lock_guard lock(_impl->slotMutex);
    if (!_impl->taken || _impl->retiring || _impl->loaded != name)
      return false;
  }
  // Not waited for: some drivers do not return from this until their window
  // is closed. Asked again on the driver's thread whether one is loaded -- it
  // may have gone by the time this runs.
  return _impl->post([impl = _impl] {
    if (impl->current)
      impl->current->controlPanel();
  });
}
