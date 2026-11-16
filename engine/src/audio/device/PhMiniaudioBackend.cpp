#include "audio/device/PhMiniaudioBackend.hpp"

#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Device I/O only. This is the one translation unit that sees the library, so
// nothing else in the engine can come to depend on its types.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace {

// Shown by the system's own mixer next to the stream this process opens.
constexpr const char *kClientName = "Phantom Studio";

// Every host API the library knows, in its own order of preference, without
// its null device: a machine with no sound card has to end up with no device,
// not with a timer that reports itself as one.
constexpr ma_backend kHosts[] = {
    ma_backend_wasapi,    ma_backend_dsound,     ma_backend_winmm,
    ma_backend_coreaudio, ma_backend_sndio,      ma_backend_audio4,
    ma_backend_oss,       ma_backend_pulseaudio, ma_backend_alsa,
    ma_backend_jack,      ma_backend_aaudio,     ma_backend_opensl,
    ma_backend_webaudio,
};

std::string narrow(const ma_wchar_win32 *wide) {
  std::string out;
  for (; wide && *wide; ++wide) {
    const unsigned c = static_cast<unsigned>(*wide);
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

// The string a settings file keeps for a device.
//
// Each host API that has a persistent identifier spells it as text, and that
// text is used as is. The ones that only number their devices (JACK, WinMM,
// DirectSound's GUIDs) fall back to the name, which is the most stable thing
// they offer. Nothing ever turns this string back into the library's id: a
// device is found by enumerating and comparing, so the two cannot drift.
std::string stableId(ma_backend host, const ma_device_info &info) {
  switch (host) {
  case ma_backend_wasapi:
    return narrow(info.id.wasapi);
  case ma_backend_coreaudio:
    return info.id.coreaudio;
  case ma_backend_pulseaudio:
    return info.id.pulse;
  case ma_backend_alsa:
    return info.id.alsa;
  case ma_backend_sndio:
    return info.id.sndio;
  case ma_backend_audio4:
    return info.id.audio4;
  case ma_backend_oss:
    return info.id.oss;
  // One server, reached as one client: the same device whichever way it is
  // asked for, where the names the library gives the two directions differ.
  case ma_backend_jack:
    return "jack";
  case ma_backend_null:
    return "null";
  default:
    return info.name;
  }
}

ma_device_type deviceTypeOf(PhAudioDirection direction) {
  switch (direction) {
  case PhAudioDirection::Capture:
    return ma_device_type_capture;
  case PhAudioDirection::Duplex:
    return ma_device_type_duplex;
  default:
    return ma_device_type_playback;
  }
}

const char *directionName(PhAudioDirection direction) {
  switch (direction) {
  case PhAudioDirection::Capture:
    return "recording";
  case PhAudioDirection::Duplex:
    return "duplex";
  default:
    return "playback";
  }
}

// The library matches its own spelling exactly ("PulseAudio"); a name typed
// into a setting or a test should not have to.
bool hostNamed(const std::string &name, ma_backend *host) {
  const auto lower = [](std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return text;
  };
  for (int i = 0; i <= static_cast<int>(ma_backend_null); ++i) {
    const auto candidate = static_cast<ma_backend>(i);
    if (lower(ma_get_backend_name(candidate)) == lower(name)) {
      *host = candidate;
      return true;
    }
  }
  return false;
}

} // namespace

struct PhMiniaudioBackend::Impl {
  ma_context context{};
  bool ready = false;
  // Enumeration and opening both talk to the host's server, from whichever
  // thread asks: a panel listing devices, a runtime enabling a microphone.
  std::mutex mutex;

  ~Impl() {
    if (ready)
      ma_context_uninit(&context);
  }

  struct Found {
    ma_device_info info;
    std::string id;
  };

  std::vector<Found> list(ma_device_type type) {
    struct Collect {
      ma_device_type type;
      ma_backend host;
      std::vector<Found> found;
    } collect{type, context.backend, {}};

    ma_context_enumerate_devices(
        &context,
        [](ma_context *, ma_device_type deviceType, const ma_device_info *info,
           void *user) -> ma_bool32 {
          auto *c = static_cast<Collect *>(user);
          if (deviceType == c->type)
            c->found.push_back({*info, stableId(c->host, *info)});
          return MA_TRUE;
        },
        &collect);
    return std::move(collect.found);
  }
};

namespace {

// One open stream. Holds the context it was opened on, so a device somebody
// still has (a microphone resource) cannot outlive what it runs on.
class PhMiniaudioDevice : public PhAudioDevice {
private:
  std::shared_ptr<void> _backend;
  ma_device _device{};
  ma_result _result = MA_ERROR;
  bool _open = false;
  PhAudioFormat _format;
  int _inputChannels = 0;
  std::string _name;
  PhAudioDirection _direction = PhAudioDirection::Playback;
  // Null once silenced, and `_calling` counts the callbacks under way, so
  // that silencing can wait out one that has already begun.
  std::atomic<PhAudioCallback *> _callback{nullptr};
  std::atomic<int> _calling{0};

  // Straight through: the buffer is the hardware's, as wide as the hardware
  // is, and what goes on which channel is decided above this layer.
  // When the device last asked for a block, and whether the host said it
  // stopped. Between them they are how a device that was unplugged is told
  // from one that is merely quiet: hosts differ in whether they say anything,
  // but none of them keeps calling back.
  std::atomic<int64_t> _lastBlock{0};
  std::atomic<bool> _stopped{false};
  std::atomic<bool> _closing{false};

  static int64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  static void notified(const ma_device_notification *notification) {
    auto *self =
        static_cast<PhMiniaudioDevice *>(notification->pDevice->pUserData);
    if (notification->type == ma_device_notification_type_stopped &&
        !self->_closing.load())
      self->_stopped.store(true);
  }

  static void trampoline(ma_device *device, void *output, const void *input,
                         ma_uint32 frames) {
    auto *self = static_cast<PhMiniaudioDevice *>(device->pUserData);
    self->_lastBlock.store(now(), std::memory_order_relaxed);
    self->_calling.fetch_add(1);
    if (PhAudioCallback *callback = self->_callback.load()) {
      PhAudioBlock block;
      block.frames = static_cast<int>(frames);
      if (input) {
        block.input = static_cast<const float *>(input);
        block.inputChannels = self->_inputChannels;
      }
      if (output) {
        block.output = static_cast<float *>(output);
        block.outputChannels = self->_format.channels;
      }
      callback->processAudio(block);
    }
    self->_calling.fetch_sub(1);
  }

public:
  // `playbackId` and `captureId` are the library's ids for the two directions
  // of the one device being opened; null is that direction's default.
  PhMiniaudioDevice(std::shared_ptr<void> backend, ma_context *context,
                    const PhAudioDeviceDesc &desc,
                    const ma_device_id *playbackId,
                    const ma_device_id *captureId)
      : _backend(std::move(backend)), _direction(desc.direction),
        _callback(desc.callback) {
    const bool plays = _direction != PhAudioDirection::Capture;
    const bool records = _direction != PhAudioDirection::Playback;

    ma_device_config config = ma_device_config_init(deviceTypeOf(_direction));
    // The two halves of the config are separate unnamed types, so the same
    // three fields are set through a generic lambda rather than a reference.
    const auto describe = [](auto &side, const ma_device_id *id) {
      side.pDeviceID = id;
      side.format = ma_format_f32;
      // The hardware's own count, always. See the class comment in the header.
      side.channels = 0;
    };
    if (plays)
      describe(config.playback, playbackId);
    if (records)
      describe(config.capture, captureId);
    config.sampleRate =
        static_cast<ma_uint32>(std::max(0, desc.format.sampleRate));
    config.periodSizeInFrames =
        static_cast<ma_uint32>(std::max(0, desc.format.blockSize));
    config.dataCallback = &trampoline;
    config.notificationCallback = &notified;
    config.pUserData = this;
    config.pulse.pStreamNamePlayback = kClientName;
    config.pulse.pStreamNameCapture = kClientName;

    _result = ma_device_init(context, &config, &_device);
    if (_result != MA_SUCCESS)
      return;
    _open = true;

    // What it plays describes a device that does both: that side is the one
    // the mix is laid out on.
    const auto read = [this](const auto &opened) {
      _format.channels = static_cast<int>(opened.channels);
      _format.blockSize = static_cast<int>(opened.internalPeriodSizeInFrames);
      _name = opened.name;
    };
    if (plays)
      read(_device.playback);
    else
      read(_device.capture);
    if (records)
      _inputChannels = static_cast<int>(_device.capture.channels);
    _format.sampleRate = static_cast<int>(_device.sampleRate);
  }

  ~PhMiniaudioDevice() override {
    // Joins the audio thread, so the callback has returned for the last time
    // before anything it reads goes away.
    _closing.store(true);
    if (_open)
      ma_device_uninit(&_device);
  }

  PhMiniaudioDevice(const PhMiniaudioDevice &) = delete;
  PhMiniaudioDevice &operator=(const PhMiniaudioDevice &) = delete;

  bool isOpen() const override { return _open; }
  const PhAudioFormat &format() const override { return _format; }
  int inputChannels() const override { return _inputChannels; }
  std::string name() const override { return _name; }
  // Why it did not open, in the library's words.
  const char *failure() const { return ma_result_description(_result); }

  // After construction, because the callback reads members set there.
  bool start() {
    _lastBlock.store(now());
    return _open && ma_device_start(&_device) == MA_SUCCESS;
  }

  void silence() override {
    _callback.store(nullptr);
    while (_calling.load() > 0)
      std::this_thread::yield();
  }

  // Two seconds without a block is not a slow device. A host's largest period
  // is a fraction of that.
  bool isLost() const override {
    return _open && (_stopped.load() || now() - _lastBlock.load() > 2000);
  }
};

} // namespace

PhMiniaudioBackend::PhMiniaudioBackend(const std::string &host)
    : _impl(std::make_shared<Impl>()) {
  ma_context_config config = ma_context_config_init();
  config.pulse.pApplicationName = kClientName;
  config.jack.pClientName = kClientName;

  if (host.empty()) {
    _impl->ready =
        ma_context_init(kHosts, static_cast<ma_uint32>(std::size(kHosts)),
                        &config, &_impl->context) == MA_SUCCESS;
  } else {
    ma_backend named = ma_backend_null;
    _impl->ready =
        hostNamed(host, &named) &&
        ma_context_init(&named, 1, &config, &_impl->context) == MA_SUCCESS;
  }

  if (!_impl->ready)
    PH_LOG_WARN("PhMiniaudioBackend: no audio host answered{}",
                host.empty() ? std::string() : " (asked for \"" + host + "\")");
}

PhMiniaudioBackend::~PhMiniaudioBackend() = default;

std::string PhMiniaudioBackend::displayName() const {
  return _impl->ready ? ma_get_backend_name(_impl->context.backend)
                      : std::string();
}

std::vector<PhAudioDeviceInfo>
PhMiniaudioBackend::enumerateDevices(PhAudioDirection direction) const {
  if (!_impl->ready)
    return {};
  std::lock_guard lock(_impl->mutex);

  // Both ways: the devices that play, less the ones that do not also record
  // under the same id.
  const bool both = direction == PhAudioDirection::Duplex;
  const ma_device_type type =
      both ? ma_device_type_playback : deviceTypeOf(direction);
  const std::vector<Impl::Found> recording =
      both ? _impl->list(ma_device_type_capture) : std::vector<Impl::Found>();
  std::vector<PhAudioDeviceInfo> devices;
  for (const Impl::Found &found : _impl->list(type)) {
    if (both && std::none_of(recording.begin(), recording.end(),
                             [&](const Impl::Found &other) {
                               return other.id == found.id;
                             }))
      continue;
    PhAudioDeviceInfo device;
    device.id = found.id;
    device.name = found.info.name;
    device.isDefault = found.info.isDefault != MA_FALSE;

    // Enumeration only promises a name and an id; what the hardware runs at
    // is a second question, and one a device may decline to answer.
    ma_device_info detail{};
    if (ma_context_get_device_info(&_impl->context, type, &found.info.id,
                                   &detail) == MA_SUCCESS) {
      for (ma_uint32 i = 0; i < detail.nativeDataFormatCount; ++i) {
        const auto &native = detail.nativeDataFormats[i];
        device.channels =
            std::max(device.channels, static_cast<int>(native.channels));
        if (device.sampleRate == 0)
          device.sampleRate = static_cast<int>(native.sampleRate);
      }
    }
    devices.push_back(std::move(device));
  }
  return devices;
}

std::unique_ptr<PhAudioDevice>
PhMiniaudioBackend::openDevice(const PhAudioDeviceDesc &desc) {
  if (!desc.callback || !_impl->ready)
    return nullptr;
  std::lock_guard lock(_impl->mutex);

  const bool plays = desc.direction != PhAudioDirection::Capture;
  const bool records = desc.direction != PhAudioDirection::Playback;
  std::string wanted = desc.deviceId;

  // The default device, both ways, is whichever one plays by default -- and
  // only if that same device records as well, which is checked below like any
  // named one.
  if (wanted.empty() && plays && records) {
    for (const Impl::Found &candidate : _impl->list(ma_device_type_playback))
      if (candidate.info.isDefault != MA_FALSE)
        wanted = candidate.id;
    if (wanted.empty())
      return nullptr;
  }

  // A named device is found by enumerating and comparing ids, never by
  // turning the string back into the library's id. Open both ways, it has to
  // be listed both ways under the one id: that is what makes it one device.
  ma_device_id playbackId{};
  ma_device_id captureId{};
  const bool named = !wanted.empty();
  if (named) {
    const auto find = [&](ma_device_type type, ma_device_id *id) {
      for (const Impl::Found &candidate : _impl->list(type))
        if (candidate.id == wanted) {
          *id = candidate.info.id;
          return true;
        }
      return false;
    };
    const bool found = (!plays || find(ma_device_type_playback, &playbackId)) &&
                       (!records || find(ma_device_type_capture, &captureId));
    if (!found) {
      PH_LOG_WARN("PhMiniaudioBackend: {} device \"{}\" is not attached",
                  directionName(desc.direction), wanted);
      return nullptr;
    }
  }

  auto device = std::make_unique<PhMiniaudioDevice>(
      _impl, &_impl->context, desc, named ? &playbackId : nullptr,
      named ? &captureId : nullptr);
  if (!device->isOpen()) {
    PH_LOG_WARN("PhMiniaudioBackend: {} device \"{}\" did not open ({})",
                directionName(desc.direction),
                named ? wanted : std::string("default"), device->failure());
    return nullptr;
  }
  if (!device->start()) {
    PH_LOG_WARN("PhMiniaudioBackend: could not start {} device \"{}\"",
                directionName(desc.direction), device->name());
    return nullptr;
  }

  PH_LOG_INFO("PhMiniaudioBackend: {} on \"{}\" ({}) {}Hz, {} channels{}, {} "
              "frames",
              directionName(desc.direction), device->name(),
              ma_get_backend_name(_impl->context.backend),
              device->format().sampleRate, device->format().channels,
              plays && records
                  ? " out, " + std::to_string(device->inputChannels()) + " in"
                  : std::string(),
              device->format().blockSize);
  return device;
}
