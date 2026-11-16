#include "resource/audio/PhMicrophoneResource.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "audio/device/PhAudioOutputLink.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSettings.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <vector>

namespace {
// How much of a device's block is picked apart at a time.
constexpr int kPickFrames = 1024;
} // namespace

struct PhMicrophoneResource::Impl : public PhAudioCallback {
  PhAudioServer *server = nullptr;
  int channel = 0;
  int channels = 1;

  // What was captured, waiting for the graph thread. As wide as the input, so
  // its shape does not depend on the device. Half a second: a stalled graph
  // loses the oldest audio instead of holding the capture thread up.
  std::unique_ptr<PhAudioTap> tap;
  std::vector<float> picked; // capture thread only

  // Capture thread.
  void processAudio(const PhAudioBlock &block) override {
    const int deviceChannels = block.inputChannels;
    if (!block.input || !tap || deviceChannels <= 0)
      return;
    for (int done = 0; done < block.frames;) {
      const int n = std::min(block.frames - done, kPickFrames);
      phPickAudioChannels(block.input +
                              static_cast<size_t>(done) * deviceChannels,
                          deviceChannels, channel, picked.data(), channels, n);
      tap->write(picked.data(), n, channels);
      done += n;
    }
  }
};

PhMicrophoneResource::PhMicrophoneResource()
    : _impl(std::make_unique<Impl>()) {}

PhMicrophoneResource::~PhMicrophoneResource() { onDisable(); }

void PhMicrophoneResource::setChannel(int channel) {
  channel = std::max(0, channel);
  if (_impl->channel == channel)
    return;
  // Not listening while the shape changes: the capture thread reads both.
  const bool listening = _impl->server != nullptr;
  if (listening)
    onDisable();
  _impl->channel = channel;
  if (listening)
    onEnable();
  incrementVersion();
  notifyPropertyChanged("channel");
}
int PhMicrophoneResource::getChannel() const { return _impl->channel; }

void PhMicrophoneResource::setChannels(int channels) {
  channels = std::max(1, channels);
  if (_impl->channels == channels)
    return;
  const bool listening = _impl->server != nullptr;
  if (listening)
    onDisable();
  _impl->channels = channels;
  if (listening)
    onEnable();
  incrementVersion();
  notifyPropertyChanged("channels");
}
int PhMicrophoneResource::getChannels() const { return _impl->channels; }

std::string PhMicrophoneResource::getDevice() const {
  return PhAudioSettings::inputDevice(getId());
}

void PhMicrophoneResource::setDevice(const std::string &device) {
  if (getDevice() == device)
    return;
  // The server moves the listener to the new device by itself.
  PhAudioSettings::setInputDevice(getId(), device);
  notifyPropertyChanged("device");
}

void PhMicrophoneResource::onEnable() {
  if (_impl->server)
    return;
  auto *server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  if (!server)
    return;
  _impl->tap =
      std::make_unique<PhAudioTap>(server->sampleRate(), _impl->channels, 0.5);
  _impl->picked.assign(static_cast<size_t>(kPickFrames) * _impl->channels,
                       0.0f);
  _impl->server = server;
  // The input's name is this asset's id: what the machine's settings know it
  // by, so it finds the same device after being renamed or moved.
  server->addInputListener(_impl.get(), getId());
}

void PhMicrophoneResource::onDisable() {
  if (!_impl->server)
    return;
  // Returns once the capture thread is not in here, so the tap can go.
  _impl->server->removeInputListener(_impl.get());
  _impl->server = nullptr;
  _impl->tap.reset();
}

bool PhMicrophoneResource::isCapturing() const {
  return _impl->server && _impl->server->getInput(getId()).open;
}

std::string PhMicrophoneResource::deviceName() const {
  return _impl->server ? _impl->server->getInput(getId()).device
                       : std::string();
}

int PhMicrophoneResource::deviceChannels() const {
  return _impl->server ? _impl->server->getInput(getId()).channels : 0;
}

std::shared_ptr<PhAudioBuffer> PhMicrophoneResource::acquireAudioBuffer() {
  if (!_impl->tap)
    return nullptr;
  const int frames = _impl->tap->available();
  if (frames <= 0)
    return nullptr;
  std::vector<float> samples(static_cast<size_t>(frames) * _impl->channels);
  const int got = _impl->tap->read(samples.data(), frames);
  if (got <= 0)
    return nullptr;
  samples.resize(static_cast<size_t>(got) * _impl->channels);
  return std::make_shared<PhAudioBuffer>(std::move(samples), _impl->channels,
                                         _impl->tap->sampleRate());
}

PH_REGISTRATION {
  PhType<PhMicrophoneResource>("MicrophoneResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .property("device", &PhMicrophoneResource::getDevice,
                &PhMicrophoneResource::setDevice)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Widget, "audioInputDevice")
      .meta(PhMeta::Description,
            "Which recording device this input is on this computer. Kept with "
            "this computer's settings rather than the project, so the same "
            "project picks its own interface on each machine. Empty is the "
            "default recording device.")
      .property("channel", &PhMicrophoneResource::getChannel,
                &PhMicrophoneResource::setChannel)
      .meta(PhMeta::Description,
            "The first of the device's channels this input is, counted from "
            "0.")
      .property("channels", &PhMicrophoneResource::getChannels,
                &PhMicrophoneResource::setChannels)
      .meta(PhMeta::Description,
            "How many channels the input is: 1 for a microphone, 2 for a "
            "stereo line.")
      .readonly_property("isCapturing", &PhMicrophoneResource::isCapturing)
      .readonly_property("deviceName", &PhMicrophoneResource::deviceName)
      .readonly_property("deviceChannels",
                         &PhMicrophoneResource::deviceChannels);
}
