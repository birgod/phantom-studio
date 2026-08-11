#include "PhAudioServer.hpp"
#include "PhAudioChain.hpp"
#include "PhAudioHandover.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSdlAudioBackend.hpp"
#include "PhAudioSource.hpp"
#include <algorithm>
#include <memory>
#include <vector>

namespace {

// What the audio thread mixes. Immutable once published: editing means the
// control thread builds a new one, which is why nothing here needs a lock.
struct PhAudioSourceList {
  std::vector<PhAudioSource *> sources;
};

// Headroom for one callback. Sized once so the mix never allocates; no device
// asks for a second of audio in a single block.
constexpr double kScratchSeconds = 1.0;

} // namespace

struct PhAudioServer::Impl : public PhAudioCallback {
  std::vector<std::shared_ptr<PhAudioBackend>> backends;
  std::string defaultBackend;

  PhAudioFormat format;
  std::string outputDeviceId; // empty = system default
  std::unique_ptr<PhAudioDevice> device;

  // Control thread owns these; the audio thread sees only what is published.
  std::vector<PhAudioSource *> borrowed;             // caller-owned
  std::vector<std::shared_ptr<PhAudioSource>> owned; // one-shots

  PhAudioHandover<PhAudioSourceList> sources;
  PhAudioHandover<PhAudioChain> chain;

  std::vector<float> scratch; // audio thread only

  PhAudioBackend *find(const std::string &name) const {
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
    std::erase_if(owned, [](const std::shared_ptr<PhAudioSource> &voice) {
      return voice->isFinished();
    });

    auto list = std::make_unique<PhAudioSourceList>();
    list->sources = borrowed;
    list->sources.reserve(borrowed.size() + owned.size());
    for (const auto &voice : owned)
      list->sources.push_back(voice.get());
    sources.publish(std::move(list));
  }

  void openOutput() {
    PhAudioBackend *backend = find(defaultBackend);
    if (!backend)
      return;

    PhAudioDeviceDesc desc;
    desc.direction = PhAudioDirection::Playback;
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

  void accumulate(PhAudioSource *src, float *out, int frames, int channels) {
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

    if (PhAudioSourceList *list = sources.acquire()) {
      for (PhAudioSource *src : list->sources) {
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

PhAudioServer::PhAudioServer() : _impl(std::make_unique<Impl>()) {}

PhAudioServer::~PhAudioServer() { finalize(); }

bool PhAudioServer::initialize() {
  registerBackend(std::make_shared<PhSdlAudioBackend>());
  _impl->reapAndRepublish();
  _impl->openOutput();

  if (!_impl->device) {
    // Headless / no audio device: run silent (not a fatal error).
    PH_LOG_WARN("PhAudioServer: no output device, running silent");
    return true;
  }
  PH_LOG_INFO("PhAudioServer: output on backend \"{}\" {}Hz {}ch",
              _impl->defaultBackend, _impl->format.sampleRate,
              _impl->format.channels);
  return true;
}

void PhAudioServer::finalize() {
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

void PhAudioServer::registerBackend(
    const std::shared_ptr<PhAudioBackend> &backend) {
  if (!backend || _impl->find(backend->name()))
    return;
  _impl->backends.push_back(backend);
  if (_impl->defaultBackend.empty())
    _impl->defaultBackend = backend->name();
}

void PhAudioServer::unregisterBackend(const std::string &name) {
  if (_impl->defaultBackend == name)
    _impl->device.reset();

  std::erase_if(_impl->backends, [&](const std::shared_ptr<PhAudioBackend> &b) {
    return b->name() == name;
  });

  if (_impl->defaultBackend != name)
    return;
  _impl->defaultBackend =
      _impl->backends.empty() ? std::string() : _impl->backends.front()->name();
  _impl->openOutput();
}

bool PhAudioServer::hasBackend(const std::string &name) const {
  return _impl->find(name) != nullptr;
}

PhAudioBackend *PhAudioServer::getBackend(const std::string &name) const {
  return _impl->find(name);
}

std::vector<std::string> PhAudioServer::getBackendNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->backends.size());
  for (const auto &backend : _impl->backends)
    names.push_back(backend->name());
  return names;
}

void PhAudioServer::setDefaultBackend(const std::string &name) {
  if (_impl->defaultBackend == name || !_impl->find(name))
    return;
  _impl->device.reset();
  _impl->defaultBackend = name;
  _impl->openOutput();
}

PhAudioBackend *PhAudioServer::getDefaultBackend() const {
  return _impl->find(_impl->defaultBackend);
}

std::unique_ptr<PhAudioDevice>
PhAudioServer::openDevice(const PhAudioDeviceDesc &desc) const {
  PhAudioBackend *backend = getDefaultBackend();
  return backend ? backend->openDevice(desc) : nullptr;
}

void PhAudioServer::addSource(PhAudioSource *source) {
  if (!source)
    return;
  if (std::find(_impl->borrowed.begin(), _impl->borrowed.end(), source) ==
      _impl->borrowed.end())
    _impl->borrowed.push_back(source);
  _impl->reapAndRepublish();
}

void PhAudioServer::removeSource(PhAudioSource *source) {
  std::erase(_impl->borrowed, source);
  _impl->reapAndRepublish();
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice) {
  if (!voice)
    return;
  _impl->owned.push_back(std::move(voice));
  _impl->reapAndRepublish();
}

void PhAudioServer::setChain(std::unique_ptr<PhAudioChain> chain) {
  // Publishing nothing would leave the running chain in place -- the handover
  // reads a null pending slot as "no new value", which is exactly what it means
  // everywhere else. Removing the chain is publishing an empty one.
  if (!chain)
    chain = std::make_unique<PhAudioChain>();
  _impl->chain.publish(std::move(chain));
}

bool PhAudioServer::hasChain() const {
  return _impl->chain.current() != nullptr || _impl->chain.hasPending();
}

bool PhAudioServer::isDeviceOpen() const {
  return _impl->device && _impl->device->isOpen();
}

PhAudioDevice *PhAudioServer::getOutputDevice() const {
  return _impl->device.get();
}

const PhAudioFormat &PhAudioServer::format() const { return _impl->format; }

void PhAudioServer::setOutputDeviceId(const std::string &deviceId) {
  if (_impl->outputDeviceId == deviceId)
    return;
  _impl->device.reset();
  _impl->outputDeviceId = deviceId;
  _impl->openOutput();
}

const std::string &PhAudioServer::getOutputDeviceId() const {
  return _impl->outputDeviceId;
}

void PhAudioServer::setFormat(const PhAudioFormat &format) {
  if (_impl->format == format)
    return;
  _impl->device.reset();
  _impl->format = format;
  // On failure the request stands, so sources still get a coherent answer to
  // "what should I produce" while running silent.
  _impl->openOutput();
}

PH_REGISTRATION {
  PhType<PhAudioServer>("AudioServer")
      .module("Audio")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("isDeviceOpen", &PhAudioServer::isDeviceOpen)
      .method("getBackendNames", &PhAudioServer::getBackendNames)
      .method("setDefaultBackend", &PhAudioServer::setDefaultBackend)
      .params({"name"})
      .readonly_property("sampleRate", &PhAudioServer::sampleRate)
      .readonly_property("channels", &PhAudioServer::channels);
}
