#include "PhAudioServer.hpp"
#include "PhAudioBus.hpp"
#include "PhAudioChain.hpp"
#include "PhAudioHandover.hpp"
#include "PhAudioSource.hpp"
#include "PhLog.hpp"
#include "PhMiniaudioBackend.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <memory>
#include <vector>

namespace {

// What the audio thread mixes: every bus, flattened. Immutable once published,
// which is why nothing here needs a lock -- editing means the control thread
// builds a whole new one.
//
// The snapshot owns the chains (shared_ptr) so that replacing a bus's chain
// cannot destroy the one the audio thread is running; the old snapshot is
// released on the control thread when it is handed back.
struct PhAudioMixGraph {
  struct BusNode {
    float gain = 1.0f;
    bool toMaster = true;
    bool isMaster = false;
    std::shared_ptr<PhAudioChain> chain;
    std::vector<PhAudioSource *> sources;
    std::vector<PhAudioTap *> taps;
    std::vector<float> mix; // this bus's own sum, interleaved
  };
  // Master last: everything that reaches it has been rendered by then.
  std::vector<BusNode> buses;
  // Where one source is read before it is summed. Published with the buses
  // rather than kept beside them, so that resizing it for a new format is a
  // handover like any other edit and never a reallocation under the audio
  // thread.
  std::vector<float> scratch;
};

// Headroom for one callback. Sized once so the mix never allocates; no device
// asks for a second of audio in a single block.
constexpr double kScratchSeconds = 1.0;

// Split "backend:local" at the first colon. Backend names carry no colon; a
// device's own id may (ALSA spells one "hw:0,0", Core Audio's are full of
// them). An id with no colon names no backend at all.
std::pair<std::string, std::string> splitDeviceId(const std::string &id) {
  const size_t colon = id.find(':');
  if (colon == std::string::npos)
    return {};
  return {id.substr(0, colon), id.substr(colon + 1)};
}

const char *directionName(PhAudioDirection direction) {
  return direction == PhAudioDirection::Playback ? "playback" : "recording";
}

} // namespace

struct PhAudioServer::Impl : public PhAudioCallback {
  // Every one of them is live at once: an interface on a driver model only a
  // plugin speaks and the laptop's own output are both in use during a show.
  // In registration order, which is the order an unnamed device is looked for.
  std::vector<std::shared_ptr<PhAudioBackend>> backends;

  // What was asked for, and what is running. They differ whenever the device
  // had its own opinion, and the request has to be remembered apart from the
  // answer: comparing a new request with what the device settled on would see
  // a change every time and reopen the device for nothing.
  PhAudioFormat requested;
  PhAudioFormat format;
  std::string outputDeviceId; // "backend:local"; empty = system default
  std::unique_ptr<PhAudioDevice> device;
  std::string outputBackend; // the one that opened `device`

  // Control thread owns these; the audio thread sees only what is published.
  std::vector<PhAudioSource *> borrowed;             // caller-owned
  std::vector<std::shared_ptr<PhAudioSource>> owned; // one-shots

  // Buses in creation order; master is created first and always exists.
  std::vector<std::unique_ptr<PhAudioBus>> buses;
  PhAudioHandover<PhAudioMixGraph> graph;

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
  PhAudioBus *findBus(const std::string &name) const {
    for (const auto &bus : buses)
      if (bus->name() == name)
        return bus.get();
    return nullptr;
  }

  PhAudioBus *master() const {
    return buses.empty() ? nullptr : buses[0].get();
  }

  // A one-shot stops being mixed the moment it reports finished; this is where
  // the memory actually goes, on whichever control call comes next. The audio
  // thread never frees anything.
  void reapAndRepublish() {
    graph.collect();
    std::vector<PhAudioSource *> finished;
    for (const auto &voice : owned)
      if (voice->isFinished())
        finished.push_back(voice.get());
    for (PhAudioSource *voice : finished)
      for (const auto &bus : buses)
        bus->removeSource(voice);
    std::erase_if(owned, [](const std::shared_ptr<PhAudioSource> &voice) {
      return voice->isFinished();
    });

    // Room for one block of every bus, allocated here so the audio thread never
    // does. No device asks for a second of audio at a time.
    const size_t blockSamples =
        static_cast<size_t>(kScratchSeconds * format.sampleRate) *
        static_cast<size_t>(std::max(1, format.channels));

    auto next = std::make_unique<PhAudioMixGraph>();
    next->buses.reserve(buses.size());
    // Master last: by the time it is reached every bus feeding it is rendered.
    for (size_t i = 1; i < buses.size(); ++i)
      next->buses.push_back(makeNode(*buses[i], false, blockSamples));
    if (PhAudioBus *m = master())
      next->buses.push_back(makeNode(*m, true, blockSamples));
    next->scratch.assign(blockSamples, 0.0f);
    graph.publish(std::move(next));
  }

  static PhAudioMixGraph::BusNode makeNode(const PhAudioBus &bus, bool isMaster,
                                           size_t blockSamples) {
    PhAudioMixGraph::BusNode node;
    node.gain = bus.gain();
    node.toMaster = bus.toMaster();
    node.isMaster = isMaster;
    node.chain = bus.chain();
    node.sources = bus.sources();
    node.taps = bus.taps();
    node.mix.assign(blockSamples, 0.0f);
    return node;
  }

  // Open what `desc` names, on the backend it names.
  //
  // The one place a device id is taken apart, and the one place that decides
  // what happens when the named device cannot be had: the default, with a line
  // saying so. That covers a device that is not attached, one that is attached
  // and refuses, and one whose backend is a plugin this machine does not have
  // -- from the desk they are the same event, and silence explains none of
  // them. A backend only ever opens exactly what it was asked for or fails.
  std::unique_ptr<PhAudioDevice> open(const PhAudioDeviceDesc &desc,
                                      std::string *openedBy = nullptr) const {
    if (!desc.deviceId.empty()) {
      const auto [name, local] = splitDeviceId(desc.deviceId);
      if (PhAudioBackend *backend = find(name)) {
        PhAudioDeviceDesc named = desc;
        named.deviceId = local;
        if (auto opened = backend->openDevice(named)) {
          if (openedBy)
            *openedBy = name;
          return opened;
        }
        PH_LOG_WARN("PhAudioServer: {} device \"{}\" could not be opened, "
                    "using the default",
                    directionName(desc.direction), desc.deviceId);
      } else {
        PH_LOG_WARN("PhAudioServer: {} device \"{}\" names a backend that is "
                    "not loaded, using the default",
                    directionName(desc.direction), desc.deviceId);
      }
    }

    PhAudioDeviceDesc unnamed = desc;
    unnamed.deviceId.clear();
    for (const auto &backend : backends)
      if (auto opened = backend->openDevice(unnamed)) {
        if (openedBy)
          *openedBy = backend->name();
        return opened;
      }
    return nullptr;
  }

  void openOutput() {
    PhAudioDeviceDesc desc;
    desc.direction = PhAudioDirection::Playback;
    desc.format = requested;
    desc.deviceId = outputDeviceId;
    desc.callback = this;
    outputBackend.clear();
    device = open(desc, &outputBackend);

    // With no device the request stands, so sources still get a coherent
    // answer to "what should I produce" while running silent.
    format = device ? device->format() : requested;
    if (format.channels <= 0)
      format.channels = PhAudioFormat{}.channels;
    if (format.sampleRate <= 0)
      format.sampleRate = PhAudioFormat{}.sampleRate;

    // The mix buffers are sized for a format, and it may just have changed.
    reapAndRepublish();
  }

  // ── Audio thread ──────────────────────────────────────────────────────────

  static void accumulate(PhAudioSource *src, float *scratch, float *out,
                         int frames, int channels) {
    const size_t samples = static_cast<size_t>(frames) * channels;
    std::fill_n(scratch, samples, 0.0f);

    const int produced = src->read(scratch, frames, channels);
    const float gain = src->gain();
    const int validSamples = std::clamp(produced, 0, frames) * channels;
    for (int i = 0; i < validSamples; ++i)
      out[i] += scratch[i] * gain;
  }

  // Render one block of every bus and leave the master mix in `output`.
  //
  // This is the mixer, and it deliberately does not belong to the device
  // callback: a card-clocked output (SDI) asks for audio on its own clock, and
  // a headless render has no callback at all. The device is one caller of this,
  // not its owner.
  //
  // Audio thread (or whichever single thread drives the mix). Realtime-safe:
  // no allocation, no locks.
  int renderMix(float *output, int frames, int channels) {
    if (!output || frames <= 0 || channels <= 0)
      return 0;
    PhAudioMixGraph *mix = graph.acquire();
    if (!mix || mix->buses.empty())
      return 0;

    // The buffers are fixed, so an absurd block gets what fits and the rest
    // stays the silence the device already put there.
    frames =
        std::min<int>(frames, static_cast<int>(mix->scratch.size() / channels));
    for (const auto &node : mix->buses)
      frames = std::min<int>(
          frames,
          static_cast<int>(node.mix.size() / static_cast<size_t>(channels)));
    if (frames <= 0)
      return 0;

    const size_t samples = static_cast<size_t>(frames) * channels;
    float *master = nullptr;
    for (auto &node : mix->buses) {
      float *busMix = node.mix.data();
      std::fill_n(busMix, samples, 0.0f);
      // A submix that has already been rendered goes in before this bus's own
      // sources, so a master effect sees the whole mix.
      if (node.isMaster) {
        master = busMix;
        for (auto &other : mix->buses)
          if (!other.isMaster && other.toMaster)
            for (size_t i = 0; i < samples; ++i)
              busMix[i] += other.mix[i];
      }

      for (PhAudioSource *src : node.sources) {
        if (src->isFinished())
          continue;
        accumulate(src, mix->scratch.data(), busMix, frames, channels);
      }

      if (node.chain)
        node.chain->processInterleaved(busMix, channels, frames);
      if (node.gain != 1.0f)
        for (size_t i = 0; i < samples; ++i)
          busMix[i] *= node.gain;

      // Taps see what the bus actually produced, after its chain and gain --
      // what a listener of this bus would hear.
      for (PhAudioTap *tap : node.taps)
        tap->write(busMix, frames);
    }

    if (!master)
      return 0;
    // The clamp is last: an effect wants the headroom the mix has, not a signal
    // already squared off at the edges.
    for (size_t i = 0; i < samples; ++i)
      output[i] += std::clamp(master[i], -1.0f, 1.0f);
    return frames;
  }

  void processAudio(const float * /*input*/, float *output, int frames,
                    int channels) override {
    renderMix(output, frames, channels);
  }
};

PhAudioServer::PhAudioServer() : _impl(std::make_unique<Impl>()) {
  // The master mix always exists: it is what reaches the speakers, and every
  // source lands on it unless told otherwise.
  _impl->buses.push_back(std::make_unique<PhAudioBus>("Master"));
  // Published here, not only when a device opens: a mix can be rendered with
  // no device at all (headless, or driven by an output's own clock).
  _impl->reapAndRepublish();
}

PhAudioServer::~PhAudioServer() { finalize(); }

bool PhAudioServer::initialize() {
  // finalize() drops the buses, so a server that is started again gets its
  // master mix back here rather than only in the constructor.
  if (_impl->buses.empty())
    _impl->buses.push_back(std::make_unique<PhAudioBus>("Master"));
  registerBackend(std::make_shared<PhMiniaudioBackend>());
  _impl->reapAndRepublish();
  _impl->openOutput();

  if (!_impl->device) {
    // Headless / no audio device: run silent (not a fatal error).
    PH_LOG_WARN("PhAudioServer: no output device, running silent");
    return true;
  }
  PH_LOG_INFO("PhAudioServer: output on \"{}\" {}Hz {}ch",
              _impl->device->name(), _impl->format.sampleRate,
              _impl->format.channels);
  return true;
}

void PhAudioServer::finalize() {
  // The device calls into Impl from the audio thread, so it goes first. Only
  // then is it safe for this thread to touch what the audio thread was reading.
  _impl->device.reset();
  _impl->borrowed.clear();
  _impl->owned.clear();
  // Buses hold the chains and the source lists the published mix points at, so
  // the mix goes back before they do.
  _impl->graph.collect();
  _impl->buses.clear();
  _impl->backends.clear();
  _impl->outputBackend.clear();
}

void PhAudioServer::registerBackend(
    const std::shared_ptr<PhAudioBackend> &backend) {
  if (!backend || _impl->find(backend->name()))
    return;
  _impl->backends.push_back(backend);

  // A backend that arrives after the settings named one of its devices -- a
  // plugin loads later than the engine starts -- takes the output over now.
  // Nothing else reopens: a backend that merely exists is not a reason to move
  // the sound, and one that opens anything (the null one) would otherwise turn
  // a machine with no sound card into one that reports a device.
  if (splitDeviceId(_impl->outputDeviceId).first == backend->name() &&
      _impl->outputBackend != backend->name()) {
    _impl->device.reset();
    _impl->openOutput();
  }
}

void PhAudioServer::unregisterBackend(const std::string &name) {
  // The open device is that backend's object, so it goes before the backend
  // does. Devices other callers opened on it are theirs to close first.
  const bool inUse = _impl->outputBackend == name;
  if (inUse)
    _impl->device.reset();

  std::erase_if(_impl->backends, [&](const std::shared_ptr<PhAudioBackend> &b) {
    return b->name() == name;
  });

  if (inUse)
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

std::string PhAudioServer::makeDeviceId(const std::string &backend,
                                        const std::string &local) {
  return backend + ":" + local;
}

std::unique_ptr<PhAudioDevice>
PhAudioServer::openDevice(const PhAudioDeviceDesc &desc) const {
  return _impl->open(desc);
}

void PhAudioServer::addSource(PhAudioSource *source) { addSource(source, {}); }

void PhAudioServer::addSource(PhAudioSource *source,
                              const std::string &busName) {
  if (!source)
    return;
  PhAudioBus *bus = busName.empty() ? _impl->master() : getBus(busName);
  if (!bus)
    return;
  if (std::find(_impl->borrowed.begin(), _impl->borrowed.end(), source) ==
      _impl->borrowed.end())
    _impl->borrowed.push_back(source);
  // One bus at a time: a source is pull-based, so being on two would consume it
  // twice and neither would hear all of it.
  for (const auto &other : _impl->buses)
    if (other.get() != bus)
      other->removeSource(source);
  bus->addSource(source);
  _impl->reapAndRepublish();
}

void PhAudioServer::removeSource(PhAudioSource *source) {
  std::erase(_impl->borrowed, source);
  for (const auto &bus : _impl->buses)
    bus->removeSource(source);
  _impl->reapAndRepublish();
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice) {
  playOneShot(std::move(voice), {});
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice,
                                const std::string &busName) {
  if (!voice)
    return;
  PhAudioBus *bus = busName.empty() ? _impl->master() : getBus(busName);
  if (!bus)
    return;
  bus->addSource(voice.get());
  _impl->owned.push_back(std::move(voice));
  _impl->reapAndRepublish();
}

PhAudioBus *PhAudioServer::masterBus() const { return _impl->master(); }

PhAudioBus *PhAudioServer::getBus(const std::string &name) const {
  return _impl->findBus(name);
}

PhAudioBus *PhAudioServer::bus(const std::string &name) {
  if (name.empty())
    return _impl->master();
  if (PhAudioBus *existing = _impl->findBus(name))
    return existing;
  _impl->buses.push_back(std::make_unique<PhAudioBus>(name));
  PhAudioBus *added = _impl->buses.back().get();
  _impl->reapAndRepublish();
  return added;
}

std::vector<std::string> PhAudioServer::getBusNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->buses.size());
  for (const auto &bus : _impl->buses)
    names.push_back(bus->name());
  return names;
}

void PhAudioServer::removeBus(const std::string &name) {
  PhAudioBus *bus = _impl->findBus(name);
  if (!bus || bus == _impl->master())
    return; // the master mix is not optional
  // Its sources go back to the master rather than falling silent unexplained.
  for (PhAudioSource *source : bus->sources())
    _impl->master()->addSource(source);
  std::erase_if(_impl->buses, [&](const std::unique_ptr<PhAudioBus> &b) {
    return b.get() == bus;
  });
  _impl->reapAndRepublish();
}

void PhAudioServer::busChanged() { _impl->reapAndRepublish(); }

int PhAudioServer::renderMix(float *output, int frames, int channels) {
  return _impl->renderMix(output, frames, channels);
}

void PhAudioServer::setChain(std::unique_ptr<PhAudioChain> chain) {
  // Publishing nothing would leave the running chain in place, so removing the
  // chain is installing an empty one.
  if (!chain)
    chain = std::make_unique<PhAudioChain>();
  if (PhAudioBus *m = _impl->master())
    m->setChain(std::move(chain));
  _impl->reapAndRepublish();
}

bool PhAudioServer::hasChain() const {
  PhAudioBus *m = _impl->master();
  return m && m->chain() != nullptr;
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
  if (_impl->requested == format)
    return;
  _impl->device.reset();
  _impl->requested = format;
  _impl->openOutput();
}

std::vector<PhAudioDeviceInfo>
PhAudioServer::getDevices(PhAudioDirection direction) const {
  std::vector<PhAudioDeviceInfo> devices;
  for (const auto &backend : _impl->backends)
    for (PhAudioDeviceInfo &device : backend->enumerateDevices(direction)) {
      device.id = makeDeviceId(backend->name(), device.id);
      device.host = backend->displayName();
      devices.push_back(std::move(device));
    }
  return devices;
}

std::vector<PhAudioDeviceInfo> PhAudioServer::getOutputDevices() const {
  return getDevices(PhAudioDirection::Playback);
}

std::vector<PhAudioDeviceInfo> PhAudioServer::getInputDevices() const {
  return getDevices(PhAudioDirection::Capture);
}

std::string PhAudioServer::getOutputDeviceName() const {
  return _impl->device ? _impl->device->name() : std::string();
}

PH_REGISTRATION {
  PhType<PhAudioDeviceInfo>("AudioDeviceInfo")
      .module("Audio")
      .constructor<>()
      .property("id", &PhAudioDeviceInfo::id)
      .property("name", &PhAudioDeviceInfo::name)
      .property("channels", &PhAudioDeviceInfo::channels)
      .property("sampleRate", &PhAudioDeviceInfo::sampleRate)
      .property("isDefault", &PhAudioDeviceInfo::isDefault)
      .property("host", &PhAudioDeviceInfo::host);

  PhType<PhAudioServer>("AudioServer")
      .module("Audio")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("isDeviceOpen", &PhAudioServer::isDeviceOpen)
      .meta(PhMeta::ReadOnly, true)
      .method("getBackendNames", &PhAudioServer::getBackendNames)
      .meta(PhMeta::ReadOnly, true)
      .method("getOutputDevices", &PhAudioServer::getOutputDevices)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Devices sound can be sent to. An entry's id is what "
            "AudioSettings.outputDevice takes; an empty id there follows the "
            "system default.")
      .method("getInputDevices", &PhAudioServer::getInputDevices)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "Devices sound can be recorded from.")
      .readonly_property("outputDeviceName",
                         &PhAudioServer::getOutputDeviceName)
      .meta(PhMeta::Description,
            "The device the mix is going to right now. Not necessarily the "
            "one the settings name: a device that is not attached falls back "
            "to the default. Empty when running silent.")
      .readonly_property("sampleRate", &PhAudioServer::sampleRate)
      .readonly_property("channels", &PhAudioServer::channels);
}
