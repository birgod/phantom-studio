#include "PhSoundServer.hpp"
#include "PhAudioChain.hpp"
#include "PhAudioHandover.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSdlSoundBackend.hpp"
#include "PhSoundSource.hpp"
#include <algorithm>
#include <memory>
#include <vector>

namespace {

// What the audio thread mixes. Immutable once published: editing means the
// control thread builds a new one, which is why nothing here needs a lock.
struct PhSoundSourceList {
  std::vector<PhSoundSource *> sources;
};

// Headroom for one callback. Sized once so the mix never allocates; no device
// asks for a second of audio in a single block.
constexpr double kScratchSeconds = 1.0;

} // namespace

struct PhSoundServer::Impl : public PhSoundCallback {
  std::vector<std::shared_ptr<PhSoundBackend>> backends;
  std::string defaultBackend;

  PhSoundFormat format;
  std::string outputDeviceId; // empty = system default
  std::unique_ptr<PhSoundDevice> device;

  // Control thread owns these; the audio thread sees only what is published.
  std::vector<PhSoundSource *> borrowed;             // caller-owned
  std::vector<std::shared_ptr<PhSoundSource>> owned; // one-shots

  PhAudioHandover<PhSoundSourceList> sources;
  PhAudioHandover<PhAudioChain> chain;

  std::vector<float> scratch; // audio thread only

  PhSoundBackend *find(const std::string &name) const {
    for (const auto &backend : backends)
      if (backend->name() == name)
        return backend.get();
    return nullptr;
  }

  // ── Control thread ────────────────────────────────────────────────────────

  // A one-shot stops being mixed the moment it reports finished; this is where
  // the memory actually goes, on whichever control call comes next. The audio
  // thread never frees anything.
  void reapAndRepublish() {
    sources.collect();
    chain.collect();
    std::erase_if(owned, [](const std::shared_ptr<PhSoundSource> &voice) {
      return voice->isFinished();
    });

    auto list = std::make_unique<PhSoundSourceList>();
    list->sources = borrowed;
    list->sources.reserve(borrowed.size() + owned.size());
    for (const auto &voice : owned)
      list->sources.push_back(voice.get());
    sources.publish(std::move(list));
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

    scratch.assign(static_cast<size_t>(kScratchSeconds * format.sampleRate) *
                       static_cast<size_t>(std::max(1, format.channels)),
                   0.0f);
  }

  // ── Audio thread ──────────────────────────────────────────────────────────

  void accumulate(PhSoundSource *src, float *out, int frames, int channels) {
    const size_t samples = static_cast<size_t>(frames) * channels;
    std::fill_n(scratch.begin(), samples, 0.0f);

    const int produced = src->read(scratch.data(), frames, channels);
    const float gain = src->gain();
    const int validSamples = std::clamp(produced, 0, frames) * channels;
    for (int i = 0; i < validSamples; ++i)
      out[i] += scratch[i] * gain;
  }

  void processAudio(const float * /*input*/, float *output,
                    int frames) override {
    if (!output || frames <= 0)
      return;
    const int channels = format.channels;
    if (channels <= 0)
      return;

    // The scratch is fixed, so an absurd block gets what fits and the rest
    // stays the silence the device already put there.
    frames = std::min<int>(frames, static_cast<int>(scratch.size() / channels));
    if (frames <= 0)
      return;

    if (PhSoundSourceList *list = sources.acquire()) {
      for (PhSoundSource *src : list->sources) {
        if (src->isFinished())
          continue;
        accumulate(src, output, frames, channels);
      }
    }

    // The chain runs before the clamp: a master effect wants the headroom the
    // mix has, not a signal already squared off at the edges.
    if (PhAudioChain *effects = chain.acquire())
      effects->processInterleaved(output, channels, frames);

    const size_t samples = static_cast<size_t>(frames) * channels;
    for (size_t i = 0; i < samples; ++i)
      output[i] = std::clamp(output[i], -1.0f, 1.0f);
  }
};

PhSoundServer::PhSoundServer() : _impl(std::make_unique<Impl>()) {}

PhSoundServer::~PhSoundServer() { finalize(); }

bool PhSoundServer::initialize() {
  registerBackend(std::make_shared<PhSdlSoundBackend>());
  _impl->reapAndRepublish();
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
  // The device calls into Impl from the audio thread, so it goes first. Only
  // then is it safe for this thread to touch what the audio thread was reading.
  _impl->device.reset();
  _impl->borrowed.clear();
  _impl->owned.clear();
  _impl->sources.collect();
  _impl->chain.collect();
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
  if (std::find(_impl->borrowed.begin(), _impl->borrowed.end(), source) ==
      _impl->borrowed.end())
    _impl->borrowed.push_back(source);
  _impl->reapAndRepublish();
}

void PhSoundServer::removeSource(PhSoundSource *source) {
  std::erase(_impl->borrowed, source);
  _impl->reapAndRepublish();
}

void PhSoundServer::playOneShot(std::shared_ptr<PhSoundSource> voice) {
  if (!voice)
    return;
  _impl->owned.push_back(std::move(voice));
  _impl->reapAndRepublish();
}

void PhSoundServer::setChain(std::unique_ptr<PhAudioChain> chain) {
  // Publishing nothing would leave the running chain in place -- the handover
  // reads a null pending slot as "no new value", which is exactly what it means
  // everywhere else. Removing the chain is publishing an empty one.
  if (!chain)
    chain = std::make_unique<PhAudioChain>();
  _impl->chain.publish(std::move(chain));
}

bool PhSoundServer::hasChain() const {
  return _impl->chain.current() != nullptr || _impl->chain.hasPending();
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
