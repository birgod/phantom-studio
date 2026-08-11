#include "PhSdlAudioBackend.hpp"
#include "PhLog.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <charconv>
#include <string>
#include <vector>

namespace {

// An SDL_AudioStream bound to a device, trampolining into a PhAudioCallback.
//
// Both directions run through one class because SDL gives them one callback
// shape: the byte count is what the device wants written (playback) or what it
// has captured (recording).
class PhSdlAudioDevice : public PhAudioDevice {
private:
  SDL_AudioStream *_stream = nullptr;
  PhAudioFormat _format;
  PhAudioDirection _direction = PhAudioDirection::Playback;
  PhAudioCallback *_callback = nullptr;
  std::vector<float> _scratch; // audio thread only

  static void SDLCALL trampoline(void *userdata, SDL_AudioStream *stream,
                                 int additionalAmount, int /*totalAmount*/) {
    static_cast<PhSdlAudioDevice *>(userdata)->run(stream, additionalAmount);
  }

  void run(SDL_AudioStream *stream, int additionalAmount) {
    if (additionalAmount <= 0 || !_callback)
      return;

    const int bytesPerFrame =
        static_cast<int>(sizeof(float)) * _format.channels;
    const int frames = additionalAmount / bytesPerFrame;
    if (frames <= 0)
      return;

    const size_t samples = static_cast<size_t>(frames) * _format.channels;
    if (_scratch.size() < samples)
      _scratch.resize(samples);

    if (_direction == PhAudioDirection::Playback) {
      std::fill_n(_scratch.begin(), samples, 0.0f);
      _callback->processAudio(nullptr, _scratch.data(), frames);
      SDL_PutAudioStreamData(stream, _scratch.data(), frames * bytesPerFrame);
      return;
    }

    const int got =
        SDL_GetAudioStreamData(stream, _scratch.data(), frames * bytesPerFrame);
    if (got <= 0)
      return;
    _callback->processAudio(_scratch.data(), nullptr, got / bytesPerFrame);
  }

public:
  PhSdlAudioDevice(SDL_AudioStream *stream, const PhAudioFormat &format,
                   PhAudioDirection direction, PhAudioCallback *callback)
      : _stream(stream), _format(format), _direction(direction),
        _callback(callback) {}

  ~PhSdlAudioDevice() override {
    if (_stream)
      SDL_DestroyAudioStream(_stream);
  }

  PhSdlAudioDevice(const PhSdlAudioDevice &) = delete;
  PhSdlAudioDevice &operator=(const PhSdlAudioDevice &) = delete;

  bool isOpen() const override { return _stream != nullptr; }
  const PhAudioFormat &format() const override { return _format; }

  // Binding the callback needs the object's address, so it happens after
  // construction rather than in SDL_OpenAudioDeviceStream. Playback pulls
  // (SDL asks for data), recording pushes (SDL reports data has arrived).
  bool start() {
    if (!_stream)
      return false;
    const bool bound =
        _direction == PhAudioDirection::Playback
            ? SDL_SetAudioStreamGetCallback(_stream, &trampoline, this)
            : SDL_SetAudioStreamPutCallback(_stream, &trampoline, this);
    return bound && SDL_ResumeAudioStreamDevice(_stream);
  }
};

SDL_AudioDeviceID resolveDeviceId(const std::string &id,
                                  PhAudioDirection direction) {
  if (id.empty())
    return direction == PhAudioDirection::Playback
               ? SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK
               : SDL_AUDIO_DEVICE_DEFAULT_RECORDING;

  unsigned parsed = 0;
  const char *end = id.data() + id.size();
  if (std::from_chars(id.data(), end, parsed).ec != std::errc{})
    return direction == PhAudioDirection::Playback
               ? SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK
               : SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
  return static_cast<SDL_AudioDeviceID>(parsed);
}

} // namespace

std::vector<PhAudioDeviceInfo>
PhSdlAudioBackend::enumerateDevices(PhAudioDirection direction) const {
  int count = 0;
  SDL_AudioDeviceID *ids = direction == PhAudioDirection::Playback
                               ? SDL_GetAudioPlaybackDevices(&count)
                               : SDL_GetAudioRecordingDevices(&count);
  if (!ids)
    return {};

  std::vector<PhAudioDeviceInfo> devices;
  devices.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    const char *name = SDL_GetAudioDeviceName(ids[i]);
    devices.push_back({std::to_string(ids[i]), name ? name : ""});
  }
  SDL_free(ids);
  return devices;
}

std::unique_ptr<PhAudioDevice>
PhSdlAudioBackend::openDevice(const PhAudioDeviceDesc &desc) {
  if (!desc.callback)
    return nullptr;

  // SDL takes the buffer size as a global hint read at open time -- it has no
  // per-device form, so this leaks onto the next open. Fine-grained latency
  // control is one of the things a plugin backend is for.
  if (desc.format.blockSize > 0)
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES,
                std::to_string(desc.format.blockSize).c_str());

  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_F32;
  spec.channels = desc.format.channels;
  spec.freq = desc.format.sampleRate;

  SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(
      resolveDeviceId(desc.deviceId, desc.direction), &spec, nullptr, nullptr);
  if (!stream) {
    PH_LOG_WARN("PhSdlAudioBackend: no {} device: {}",
                desc.direction == PhAudioDirection::Playback ? "playback"
                                                             : "recording",
                SDL_GetError());
    return nullptr;
  }

  auto device = std::make_unique<PhSdlAudioDevice>(
      stream, desc.format, desc.direction, desc.callback);
  if (!device->start()) {
    PH_LOG_WARN("PhSdlAudioBackend: could not start device: {}",
                SDL_GetError());
    return nullptr;
  }

  PH_LOG_INFO("PhSdlAudioBackend: opened {} {}Hz {}ch",
              desc.direction == PhAudioDirection::Playback ? "playback"
                                                           : "recording",
              desc.format.sampleRate, desc.format.channels);
  return device;
}
