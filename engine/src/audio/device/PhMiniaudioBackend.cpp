#include "PhMiniaudioBackend.hpp"
#include "PhLog.hpp"
#include <algorithm>
#include <cctype>
#include <iterator>
#include <mutex>
#include <string>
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
  default:
    return info.name;
  }
}

ma_device_type deviceTypeOf(PhAudioDirection direction) {
  return direction == PhAudioDirection::Playback ? ma_device_type_playback
                                                 : ma_device_type_capture;
}

const char *directionName(PhAudioDirection direction) {
  return direction == PhAudioDirection::Playback ? "playback" : "recording";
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
  std::string _name;
  PhAudioDirection _direction = PhAudioDirection::Playback;
  PhAudioCallback *_callback = nullptr;
  int _deviceChannels = 0;
  // Audio thread only, sized at open. Used when the mix is narrower than the
  // hardware, which is the ordinary case of stereo on a larger interface.
  std::vector<float> _scratch;
  int _scratchFrames = 0;

  static void trampoline(ma_device *device, void *output, const void *input,
                         ma_uint32 frames) {
    static_cast<PhMiniaudioDevice *>(device->pUserData)
        ->run(static_cast<float *>(output), static_cast<const float *>(input),
              static_cast<int>(frames));
  }

  void run(float *output, const float *input, int frames) {
    const int channels = _format.channels;
    if (_direction == PhAudioDirection::Playback) {
      // The library hands over silence, which is what the mixer adds to and
      // what the channels past the mix keep.
      if (channels == _deviceChannels) {
        _callback->processAudio(nullptr, output, frames, channels);
        return;
      }
      for (int done = 0; done < frames;) {
        const int n = std::min(frames - done, _scratchFrames);
        std::fill_n(_scratch.begin(), static_cast<size_t>(n) * channels, 0.0f);
        _callback->processAudio(nullptr, _scratch.data(), n, channels);
        phCopyAudioChannels(_scratch.data(), channels,
                            output +
                                static_cast<size_t>(done) * _deviceChannels,
                            _deviceChannels, n);
        done += n;
      }
      return;
    }

    if (channels == _deviceChannels) {
      _callback->processAudio(input, nullptr, frames, channels);
      return;
    }
    for (int done = 0; done < frames;) {
      const int n = std::min(frames - done, _scratchFrames);
      phCopyAudioChannels(input + static_cast<size_t>(done) * _deviceChannels,
                          _deviceChannels, _scratch.data(), channels, n);
      _callback->processAudio(_scratch.data(), nullptr, n, channels);
      done += n;
    }
  }

public:
  PhMiniaudioDevice(std::shared_ptr<void> backend, ma_context *context,
                    const PhAudioDeviceDesc &desc, const ma_device_id *id)
      : _backend(std::move(backend)), _direction(desc.direction),
        _callback(desc.callback) {
    const bool playback = _direction == PhAudioDirection::Playback;

    ma_device_config config = ma_device_config_init(deviceTypeOf(_direction));
    // The two halves of the config are separate unnamed types, so the same
    // three fields are set through a generic lambda rather than a reference.
    const auto describe = [id](auto &side) {
      side.pDeviceID = id;
      side.format = ma_format_f32;
      // The hardware's own count, always. See the class comment in the header.
      side.channels = 0;
    };
    if (playback)
      describe(config.playback);
    else
      describe(config.capture);
    config.sampleRate =
        static_cast<ma_uint32>(std::max(0, desc.format.sampleRate));
    config.periodSizeInFrames =
        static_cast<ma_uint32>(std::max(0, desc.format.blockSize));
    config.dataCallback = &trampoline;
    config.pUserData = this;
    config.pulse.pStreamNamePlayback = kClientName;
    config.pulse.pStreamNameCapture = kClientName;

    _result = ma_device_init(context, &config, &_device);
    if (_result != MA_SUCCESS)
      return;
    _open = true;

    int period = 0;
    const auto read = [this, &period](const auto &opened) {
      _deviceChannels = static_cast<int>(opened.channels);
      _name = opened.name;
      period = static_cast<int>(opened.internalPeriodSizeInFrames);
    };
    if (playback)
      read(_device.playback);
    else
      read(_device.capture);
    _format.sampleRate = static_cast<int>(_device.sampleRate);
    // Never wider than the hardware: a channel with nowhere to go would be
    // mixed and then thrown away, and format() would be reporting outputs the
    // device does not have.
    _format.channels = desc.format.channels > 0
                           ? std::min(desc.format.channels, _deviceChannels)
                           : _deviceChannels;
    _format.blockSize = period;

    _scratchFrames = std::max(_format.sampleRate / 4, 1);
    _scratch.assign(static_cast<size_t>(_scratchFrames) *
                        static_cast<size_t>(std::max(1, _format.channels)),
                    0.0f);
  }

  ~PhMiniaudioDevice() override {
    // Joins the audio thread, so the callback has returned for the last time
    // before anything it reads goes away.
    if (_open)
      ma_device_uninit(&_device);
  }

  PhMiniaudioDevice(const PhMiniaudioDevice &) = delete;
  PhMiniaudioDevice &operator=(const PhMiniaudioDevice &) = delete;

  bool isOpen() const override { return _open; }
  const PhAudioFormat &format() const override { return _format; }
  std::string name() const override { return _name; }
  int deviceChannels() const { return _deviceChannels; }
  // Why it did not open, in the library's words.
  const char *failure() const { return ma_result_description(_result); }

  // After construction, because the callback reads members set there.
  bool start() { return _open && ma_device_start(&_device) == MA_SUCCESS; }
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

  const ma_device_type type = deviceTypeOf(direction);
  std::vector<PhAudioDeviceInfo> devices;
  for (const Impl::Found &found : _impl->list(type)) {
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

  // An id that matches nothing opens the default rather than nothing: the
  // interface the settings name may simply not be plugged in today, and a
  // machine that stays silent gives no hint why. The log says which it was.
  ma_device_id id{};
  bool named = false;
  if (!desc.deviceId.empty()) {
    for (const Impl::Found &found : _impl->list(deviceTypeOf(desc.direction)))
      if (found.id == desc.deviceId) {
        id = found.info.id;
        named = true;
        break;
      }
    if (!named)
      PH_LOG_WARN("PhMiniaudioBackend: {} device \"{}\" is not attached, "
                  "using the default",
                  directionName(desc.direction), desc.deviceId);
  }

  const auto open = [&](const ma_device_id *which) {
    return std::make_unique<PhMiniaudioDevice>(_impl, &_impl->context, desc,
                                               which);
  };
  auto device = open(named ? &id : nullptr);
  // Attached but unusable ends the same way as not attached, for the same
  // reason: the default with a line in the log beats silence without one.
  if (!device->isOpen() && named) {
    PH_LOG_WARN("PhMiniaudioBackend: {} device \"{}\" could not be opened "
                "({}), using the default",
                directionName(desc.direction), desc.deviceId,
                device->failure());
    device = open(nullptr);
  }
  if (!device->isOpen()) {
    PH_LOG_WARN("PhMiniaudioBackend: no {} device ({})",
                directionName(desc.direction), device->failure());
    return nullptr;
  }
  if (!device->start()) {
    PH_LOG_WARN("PhMiniaudioBackend: could not start {} device \"{}\"",
                directionName(desc.direction), device->name());
    return nullptr;
  }

  PH_LOG_INFO("PhMiniaudioBackend: {} on \"{}\" ({}) {}Hz, {} of {} channels, "
              "{} frames",
              directionName(desc.direction), device->name(),
              ma_get_backend_name(_impl->context.backend),
              device->format().sampleRate, device->format().channels,
              device->deviceChannels(), device->format().blockSize);
  return device;
}
