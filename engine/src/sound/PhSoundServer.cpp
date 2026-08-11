#include "PhSoundServer.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSdlSoundBackend.hpp"
#include "PhSoundSource.hpp"
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

struct PhSoundServer::Impl : public PhSoundCallback {
  std::vector<std::shared_ptr<PhSoundBackend>> backends;
  std::string defaultBackend;

  PhSoundFormat format;
  std::string outputDeviceId; // empty = system default
  std::unique_ptr<PhSoundDevice> device;

  std::mutex sourcesMutex;
  std::vector<PhSoundSource *> sources;                 // caller-owned
  std::vector<std::shared_ptr<PhSoundSource>> oneShots; // server-owned

  std::vector<float> scratch; // audio thread only

  PhSoundBackend *find(const std::string &name) const {
    for (const auto &backend : backends)
      if (backend->name() == name)
        return backend.get();
    return nullptr;
  }

  void accumulate(PhSoundSource *src, float *out, int frames, int channels) {
    const size_t samples = static_cast<size_t>(frames) * channels;
    if (scratch.size() < samples)
      scratch.resize(samples);
    std::fill_n(scratch.begin(), samples, 0.0f);

    const int produced = src->read(scratch.data(), frames, channels);
    const float gain = src->gain();
    const int validSamples = std::clamp(produced, 0, frames) * channels;
    for (int i = 0; i < validSamples; ++i)
      out[i] += scratch[i] * gain;
  }

  // Audio thread. Sources are pulled straight into the device's buffer.
  void processAudio(const float * /*input*/, float *output,
                    int frames) override {
    if (!output || frames <= 0)
      return;
    const int channels = format.channels;

    // Holding a mutex here breaks the realtime contract PhSoundCallback states:
    // addSource() from another thread can make the device wait. It is the shape
    // the flat source list forces, and what the DSP chain's atomic swap
    // replaces -- a new chain is built off-thread and published as one pointer,
    // so the audio thread never waits for anyone.
    std::lock_guard lock(sourcesMutex);
    for (auto it = sources.begin(); it != sources.end();) {
      accumulate(*it, output, frames, channels);
      if ((*it)->isFinished())
        it = sources.erase(it);
      else
        ++it;
    }
    for (auto it = oneShots.begin(); it != oneShots.end();) {
      accumulate(it->get(), output, frames, channels);
      if ((*it)->isFinished())
        it = oneShots.erase(it);
      else
        ++it;
    }

    const size_t samples = static_cast<size_t>(frames) * channels;
    for (size_t i = 0; i < samples; ++i)
      output[i] = std::clamp(output[i], -1.0f, 1.0f);
  }

  void openOutput() {
    PhSoundBackend *backend = find(defaultBackend);
    if (!backend)
      return;

    PhSoundDeviceDesc desc;
    desc.direction = PhSoundDirection::Playback;
    desc.format = format;
    desc.deviceId = outputDeviceId;
    desc.callback = this;
    device = backend->openDevice(desc);
    if (device)
      format = device->format();
  }
};

PhSoundServer::PhSoundServer() : _impl(std::make_unique<Impl>()) {}

PhSoundServer::~PhSoundServer() { finalize(); }

bool PhSoundServer::initialize() {
  registerBackend(std::make_shared<PhSdlSoundBackend>());
  _impl->openOutput();

  if (!_impl->device) {
    // Headless / no audio device: run silent (not a fatal error).
    PH_LOG_WARN("PhSoundServer: no output device, running silent");
    return true;
  }
  PH_LOG_INFO("PhSoundServer: output on backend \"{}\" {}Hz {}ch",
              _impl->defaultBackend, _impl->format.sampleRate,
              _impl->format.channels);
  return true;
}

void PhSoundServer::finalize() {
  // The device calls into Impl from the audio thread, so it goes first.
  _impl->device.reset();
  {
    std::lock_guard lock(_impl->sourcesMutex);
    _impl->sources.clear();
    _impl->oneShots.clear();
  }
  _impl->backends.clear();
  _impl->defaultBackend.clear();
}

void PhSoundServer::registerBackend(
    const std::shared_ptr<PhSoundBackend> &backend) {
  if (!backend || _impl->find(backend->name()))
    return;
  _impl->backends.push_back(backend);
  if (_impl->defaultBackend.empty())
    _impl->defaultBackend = backend->name();
}

void PhSoundServer::unregisterBackend(const std::string &name) {
  if (_impl->defaultBackend == name)
    _impl->device.reset();

  std::erase_if(_impl->backends, [&](const std::shared_ptr<PhSoundBackend> &b) {
    return b->name() == name;
  });

  if (_impl->defaultBackend != name)
    return;
  _impl->defaultBackend =
      _impl->backends.empty() ? std::string() : _impl->backends.front()->name();
  _impl->openOutput();
}

bool PhSoundServer::hasBackend(const std::string &name) const {
  return _impl->find(name) != nullptr;
}

PhSoundBackend *PhSoundServer::getBackend(const std::string &name) const {
  return _impl->find(name);
}

std::vector<std::string> PhSoundServer::getBackendNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->backends.size());
  for (const auto &backend : _impl->backends)
    names.push_back(backend->name());
  return names;
}

void PhSoundServer::setDefaultBackend(const std::string &name) {
  if (_impl->defaultBackend == name || !_impl->find(name))
    return;
  _impl->device.reset();
  _impl->defaultBackend = name;
  _impl->openOutput();
}

PhSoundBackend *PhSoundServer::getDefaultBackend() const {
  return _impl->find(_impl->defaultBackend);
}

std::unique_ptr<PhSoundDevice>
PhSoundServer::openDevice(const PhSoundDeviceDesc &desc) const {
  PhSoundBackend *backend = getDefaultBackend();
  return backend ? backend->openDevice(desc) : nullptr;
}

void PhSoundServer::addSource(PhSoundSource *source) {
  if (!source)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  if (std::find(_impl->sources.begin(), _impl->sources.end(), source) ==
      _impl->sources.end())
    _impl->sources.push_back(source);
}

void PhSoundServer::removeSource(PhSoundSource *source) {
  std::lock_guard lock(_impl->sourcesMutex);
  std::erase(_impl->sources, source);
}

void PhSoundServer::playOneShot(std::shared_ptr<PhSoundSource> voice) {
  if (!voice)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->oneShots.push_back(std::move(voice));
}

bool PhSoundServer::isDeviceOpen() const {
  return _impl->device && _impl->device->isOpen();
}

PhSoundDevice *PhSoundServer::getOutputDevice() const {
  return _impl->device.get();
}

const PhSoundFormat &PhSoundServer::format() const { return _impl->format; }

void PhSoundServer::setOutputDeviceId(const std::string &deviceId) {
  if (_impl->outputDeviceId == deviceId)
    return;
  _impl->device.reset();
  _impl->outputDeviceId = deviceId;
  _impl->openOutput();
}

const std::string &PhSoundServer::getOutputDeviceId() const {
  return _impl->outputDeviceId;
}

void PhSoundServer::setFormat(const PhSoundFormat &format) {
  if (_impl->format == format)
    return;
  _impl->device.reset();
  _impl->format = format;
  // On failure the request stands, so sources still get a coherent answer to
  // "what should I produce" while running silent.
  _impl->openOutput();
}

PH_REGISTRATION {
  PhType<PhSoundServer>("SoundServer")
      .module("Sound")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("isDeviceOpen", &PhSoundServer::isDeviceOpen)
      .method("getBackendNames", &PhSoundServer::getBackendNames)
      .method("setDefaultBackend", &PhSoundServer::setDefaultBackend)
      .params({"name"})
      .readonly_property("sampleRate", &PhSoundServer::sampleRate)
      .readonly_property("channels", &PhSoundServer::channels);
}
