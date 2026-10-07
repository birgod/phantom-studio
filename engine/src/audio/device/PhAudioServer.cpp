#include "PhAudioServer.hpp"
#include "PhAudioBus.hpp"
#include "PhAudioChain.hpp"
#include "PhAudioHandover.hpp"
#include "PhAudioMixSettings.hpp"
#include "PhAudioSettings.hpp"
#include "PhAudioSource.hpp"
#include "PhLog.hpp"
#include "PhMiniaudioBackend.hpp"
#include "PhReflection.hpp"
#include "PhSettingsServer.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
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
    // The bus's own width, or 0 to take the width the mix is rendered at.
    int channels = 0;
    // What `channels` came to for the block being rendered. Audio thread.
    int width = 0;
    std::shared_ptr<PhAudioChain> chain;
    std::shared_ptr<PhAudioMeter> meter;
    std::vector<PhAudioSource *> sources;
    std::vector<PhAudioTap *> taps;
    std::vector<float> mix; // this bus's own sum, interleaved
  };
  // One bus placed on the output device, by index into `buses`.
  struct Route {
    size_t bus = 0;
    int channel = 0;
    float gain = 1.0f;
  };
  // Master last: everything that reaches it has been rendered by then.
  std::vector<BusNode> buses;
  // Where one source, or one bus on its way into the master, is read before
  // it is summed. Published with the buses rather than kept beside them, so
  // that resizing it for a new format is a handover like any other edit and
  // never a reallocation under the audio thread.
  std::vector<float> scratch;
  // What reaches the device, and where on it.
  std::vector<Route> routes;
  // How wide the master mix is when the device asks for a block. A device asks
  // at its own width, which says nothing about the mix's.
  int masterChannels = 2;
  int sampleRate = 48000;
  // Frames every buffer above has room for, at the widths they were sized for.
  int blockFrames = 0;
  // One-shots this mix reads. Held here so that a voice dropped from the next
  // mix stays alive until this one has come back from the audio thread --
  // the same reason a bus's chain is held by the node that runs it.
  std::vector<std::shared_ptr<PhAudioSource>> owned;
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

// The server whose mix this thread is in the middle of rendering, if any.
thread_local const void *tlsRenderingMix = nullptr;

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
  // How many channels the open device has. Not the mix's width: the master
  // mix is `format.channels` wide and a route says which of these carry it.
  int deviceChannels = 0;
  PhAudioMeter outputMeter;

  // The project's patch: which bus goes to which of the device's channels.
  std::vector<PhAudioRoute> routes;

  // A burst of tone on one device channel, to find out which speaker it is.
  // Written by the control side, counted down by whatever renders the device.
  std::atomic<int> toneChannel{-1};
  std::atomic<int64_t> toneFramesLeft{0};
  std::atomic<uint32_t> toneGeneration{0};
  // Audio thread only.
  uint32_t toneSeen = 0;
  int64_t toneElapsed = 0;
  double tonePhase = 0.0;

  // Control thread owns these; the audio thread sees only what is published.
  //
  // A source and a tap name the bus they want, and the name is resolved every
  // time the mix is published. Nothing is ever moved from one bus to another:
  // a bus that appears after its sources asked for it gets them at the next
  // publish, and one that goes away leaves them on the master mix.
  struct Voice {
    PhAudioSource *source = nullptr;
    std::string bus;
    std::shared_ptr<PhAudioSource> owned; // set for a one-shot
  };
  struct Listener {
    PhAudioTap *tap = nullptr;
    std::string bus;
  };
  std::vector<Voice> voices;
  std::vector<Listener> listeners;

  // Buses in creation order; master is created first and always exists.
  std::vector<std::unique_ptr<PhAudioBus>> buses;
  // The names setBusLayout() created, so the next layout knows which to drop.
  std::vector<std::string> declared;
  // Names already reported as naming no bus, so a typo is one line in the log
  // rather than one per publish.
  mutable std::vector<std::string> unknownReported;
  uint64_t layoutVersion = 0;
  PhAudioHandover<PhAudioMixGraph> graph;

  // Pulls the mix when no device does. See startIdleClock().
  bool running = false;
  std::jthread idleClock;

  // Everything above is the control side's, and the control side is many
  // threads: every scene runtime adds and removes its own sources, the editor
  // lists devices, a settings edit reopens the output. This is what makes them
  // take turns. Whatever renders the mix never takes it -- it sees only what
  // was published -- so holding it can never make a device wait.
  mutable std::recursive_mutex control;

  // Odd while a block is being rendered. What lets a caller that just took
  // something out of the mix know when the audio thread has stopped reading
  // it: see awaitRender().
  mutable std::atomic<uint64_t> renderEpoch{0};

  PhAudioBackend *find(const std::string &name) const {
    for (const auto &backend : backends)
      if (backend->name() == name)
        return backend.get();
    return nullptr;
  }

  // ── Control thread ────────────────────────────────────────────────────────

  PhAudioBus *findBus(const std::string &name) const {
    for (const auto &bus : buses)
      if (bus->name() == name)
        return bus.get();
    return nullptr;
  }

  PhAudioBus *master() const {
    return buses.empty() ? nullptr : buses[0].get();
  }

  // The bus a name means. Empty is the master mix, and so is a name nobody
  // declared -- said once in the log, because a source that named a bus and
  // landed somewhere else is audible but not explained.
  PhAudioBus *resolveBus(const std::string &name) const {
    if (name.empty())
      return master();
    if (PhAudioBus *bus = findBus(name))
      return bus;
    if (std::find(unknownReported.begin(), unknownReported.end(), name) ==
        unknownReported.end()) {
      unknownReported.push_back(name);
      PH_LOG_WARN("PhAudioServer: no bus is named \"{}\", using the master mix",
                  name);
    }
    return master();
  }

  // Which buses exist and how wide each is -- what a consumer that sized
  // something from a bus depends on. Gain and routing to the master are not in
  // it: turning a bus down must not make a stream reopen.
  std::string layoutSignature() const {
    std::string signature;
    for (const auto &bus : buses)
      signature += bus->name() + '\n' + std::to_string(bus->channels()) + '\n';
    return signature;
  }
  std::string publishedLayout;

  void layoutChanged() {
    const std::string signature = layoutSignature();
    if (signature != publishedLayout) {
      publishedLayout = signature;
      ++layoutVersion;
      unknownReported.clear();
    }
    reapAndRepublish();
  }

  // Return once no block that could still be reading the previous mix is in
  // progress.
  //
  // Publishing a mix without a source does not stop the audio thread reading
  // it: a block already under way finishes on the mix it started with. The
  // caller is about to destroy the source, so it has to outwait that block --
  // a few milliseconds, and only when one is actually running. A block that
  // starts after the publish takes the new mix first, so there is nothing to
  // wait for then, which is also why a mix nobody is pulling never blocks.
  void awaitRender() const {
    // Asked from inside the mix (a source that removes itself): the block in
    // progress is this thread's own, and waiting for it would wait forever.
    if (tlsRenderingMix == this)
      return;
    const uint64_t epoch = renderEpoch.load();
    if ((epoch & 1) == 0)
      return;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (renderEpoch.load() == epoch) {
      if (std::chrono::steady_clock::now() > deadline) {
        PH_LOG_WARN("PhAudioServer: a block has been rendering for a second; "
                    "not waiting for it any longer");
        return;
      }
      std::this_thread::yield();
    }
  }

  // A one-shot stops being mixed the moment it reports finished; this is where
  // the memory actually goes, on whichever control call comes next. The audio
  // thread never frees anything.
  void reapAndRepublish() {
    graph.collect();
    std::erase_if(voices, [](const Voice &voice) {
      return voice.owned && voice.owned->isFinished();
    });

    // Room for one block of every bus, allocated here so the audio thread never
    // does. No device asks for a second of audio at a time.
    const int blockFrames =
        static_cast<int>(kScratchSeconds * std::max(1, format.sampleRate));
    const int masterWidth = std::max(1, format.channels);
    int widest = masterWidth;

    auto next = std::make_unique<PhAudioMixGraph>();
    next->blockFrames = blockFrames;
    next->masterChannels = masterWidth;
    next->sampleRate = std::max(1, format.sampleRate);
    next->buses.reserve(buses.size());
    // Master last: by the time it is reached every bus feeding it is rendered.
    std::vector<const PhAudioBus *> order;
    for (size_t i = 1; i < buses.size(); ++i)
      order.push_back(buses[i].get());
    if (const PhAudioBus *m = master())
      order.push_back(m);

    for (const PhAudioBus *bus : order) {
      const bool isMaster = bus == master();
      PhAudioMixGraph::BusNode node;
      node.gain = bus->gain();
      node.toMaster = bus->toMaster();
      node.isMaster = isMaster;
      // The master mix is as wide as whatever renders it.
      node.channels = isMaster ? 0 : bus->channels();
      node.chain = bus->chain();
      node.meter = bus->meter();
      const int width = node.channels > 0 ? node.channels : masterWidth;
      widest = std::max(widest, width);
      node.mix.assign(static_cast<size_t>(blockFrames) * width, 0.0f);
      for (const Voice &voice : voices)
        if (resolveBus(voice.bus) == bus) {
          node.sources.push_back(voice.source);
          if (voice.owned)
            next->owned.push_back(voice.owned);
        }
      for (const Listener &listener : listeners)
        if (resolveBus(listener.bus) == bus)
          node.taps.push_back(listener.tap);
      next->buses.push_back(std::move(node));
    }
    next->scratch.assign(static_cast<size_t>(blockFrames) * widest, 0.0f);

    // A route names its bus, like everything else, but a name no bus has
    // routes nothing: sending the master mix to wherever a mistyped bus was
    // patched would be worse than the silence there.
    bool masterRouted = false;
    for (const PhAudioRoute &route : routes) {
      const PhAudioBus *bus = route.bus.empty() ? master() : findBus(route.bus);
      const auto at = std::find(order.begin(), order.end(), bus);
      if (!bus || at == order.end())
        continue;
      masterRouted = masterRouted || bus == master();
      next->routes.push_back(
          {static_cast<size_t>(at - order.begin()), route.channel, route.gain});
    }
    // The master mix goes to the device's first channels unless the project
    // says where it goes. Adding a route for another bus must not be what
    // takes the master away.
    if (!masterRouted && !order.empty())
      next->routes.push_back({order.size() - 1, 0, 1.0f});

    graph.publish(std::move(next));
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
    // One thread pulls the mix at a time, so the stand-in stops before a
    // device that might start calling back is opened.
    stopIdleClock();
    device = open(desc, &outputBackend);

    // With no device the request stands, so sources still get a coherent
    // answer to "what should I produce" while running silent.
    format = device ? device->format() : requested;
    deviceChannels = device ? std::max(0, device->format().channels) : 0;
    outputMeter.clear();
    // The device reports the hardware's width. The mix is as wide as was asked
    // for and never wider than that: a channel with nowhere to go would be
    // mixed and thrown away.
    if (device && requested.channels > 0)
      format.channels = std::min(requested.channels, deviceChannels);
    if (format.channels <= 0)
      format.channels = PhAudioFormat{}.channels;
    if (format.sampleRate <= 0)
      format.sampleRate = PhAudioFormat{}.sampleRate;

    // The mix buffers are sized for a format, and it may just have changed.
    reapAndRepublish();
    if (!device)
      startIdleClock();
  }

  // Keep the mix moving when no device does.
  //
  // Sources keep time by how much of them has been read: a movie's clock is
  // its audio, and a tap fills only when the mix is rendered. So a machine
  // with no sound card -- or one whose interface is unplugged -- still needs
  // something to pull the mix, or every movie freezes and every stream that
  // carries sound goes silent. This is that something: a thread paced by wall
  // time, there being no other clock to follow, whose output goes nowhere.
  //
  // Only on a server the engine is running. One a test constructs and renders
  // by hand must stay the only thing rendering it.
  void startIdleClock() {
    if (!running || idleClock.joinable())
      return;
    const int rate = std::max(1, format.sampleRate);
    const int channels = std::max(1, format.channels);
    idleClock = std::jthread([this, rate, channels](std::stop_token stop) {
      PhThread::setCurrentThreadName("PhAudioIdle");
      std::vector<float> discard(static_cast<size_t>(rate / 4 + 1) * channels);
      auto last = std::chrono::steady_clock::now();
      double owed = 0.0;
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const auto now = std::chrono::steady_clock::now();
        owed += std::chrono::duration<double>(now - last).count() * rate;
        last = now;
        // A stall is not made up for: a quarter second at most, then on.
        const int frames = std::min(static_cast<int>(owed), rate / 4);
        owed -= static_cast<int>(owed);
        if (frames <= 0)
          continue;
        std::fill_n(discard.begin(), static_cast<size_t>(frames) * channels,
                    0.0f);
        renderMix(discard.data(), frames, channels);
      }
    });
  }

  void stopIdleClock() {
    if (!idleClock.joinable())
      return;
    idleClock.request_stop();
    idleClock.join();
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

  // Marked before the mix is taken, so that a caller who saw no block in
  // progress knows the next one starts from what it just published.
  struct Rendering {
    const Impl *self;
    const void *outer;
    explicit Rendering(const Impl *impl) : self(impl), outer(tlsRenderingMix) {
      self->renderEpoch.fetch_add(1);
      tlsRenderingMix = self;
    }
    ~Rendering() {
      tlsRenderingMix = outer;
      self->renderEpoch.fetch_add(1);
    }
  };

  // Render one block of every bus, the master mix `masterWidth` wide, and
  // return how many frames were rendered.
  //
  // This is the mixer, and it deliberately does not belong to the device
  // callback: a card-clocked output (SDI) asks for audio on its own clock, and
  // a headless render has no callback at all. The device is one caller of this,
  // not its owner.
  //
  // Each bus is mixed at its own width -- its sources are read at it, its chain
  // runs at it, its taps are written from it -- and only on the way into the
  // master is it fitted to the master's.
  //
  // Audio thread (or whichever single thread drives the mix). Realtime-safe:
  // no allocation, no locks.
  static int renderBuses(PhAudioMixGraph &mix, int frames, int masterWidth) {
    // The buffers are fixed, so an absurd block gets what fits and the rest
    // stays silent. They were sized for the format at publish; a block wider
    // than that fits fewer frames.
    int widest = masterWidth;
    for (auto &node : mix.buses) {
      node.width = node.channels > 0 ? node.channels : masterWidth;
      widest = std::max(widest, node.width);
      frames = std::min<int>(
          frames,
          static_cast<int>(node.mix.size() / static_cast<size_t>(node.width)));
    }
    frames =
        std::min<int>(frames, static_cast<int>(mix.scratch.size() /
                                               static_cast<size_t>(widest)));
    if (frames <= 0)
      return 0;

    float *scratch = mix.scratch.data();
    for (auto &node : mix.buses) {
      const int width = node.width;
      const size_t samples = static_cast<size_t>(frames) * width;
      float *busMix = node.mix.data();
      std::fill_n(busMix, samples, 0.0f);
      // A submix that has already been rendered goes in before this bus's own
      // sources, so a master effect sees the whole mix.
      if (node.isMaster) {
        for (auto &other : mix.buses) {
          if (other.isMaster || !other.toMaster)
            continue;
          // The same fitting a source does when its material is not the width
          // it is asked for: a mono bus is heard on every speaker, anything
          // else lands channel for channel. Folding a wide bus down is a
          // decision about its content, and belongs to a route.
          const float *from = other.mix.data();
          if (other.width != width) {
            phMapAudioChannels(other.mix.data(), other.width, scratch, width,
                               frames);
            from = scratch;
          }
          for (size_t i = 0; i < samples; ++i)
            busMix[i] += from[i];
        }
      }

      for (PhAudioSource *src : node.sources) {
        if (src->isFinished())
          continue;
        accumulate(src, scratch, busMix, frames, width);
      }

      if (node.chain)
        node.chain->processInterleaved(busMix, width, frames);
      if (node.gain != 1.0f)
        for (size_t i = 0; i < samples; ++i)
          busMix[i] *= node.gain;

      // Taps and the meter see what the bus actually produced, after its
      // chain and gain -- what a listener of this bus would hear.
      for (PhAudioTap *tap : node.taps)
        tap->write(busMix, frames, width);
      if (node.meter)
        node.meter->measure(busMix, frames, width, mix.sampleRate);
    }
    return frames;
  }

  // The master mix, `channels` wide, added to `output`. For whoever wants the
  // mix itself rather than what a device is sent: the idle clock, an offline
  // render, a test.
  int renderMix(float *output, int frames, int channels) {
    if (!output || frames <= 0 || channels <= 0)
      return 0;
    Rendering rendering(this);
    PhAudioMixGraph *mix = graph.acquire();
    if (!mix || mix->buses.empty())
      return 0;
    frames = renderBuses(*mix, frames, channels);
    if (frames <= 0)
      return 0;

    // Master is last. The clamp is last too: an effect wants the headroom the
    // mix has, not a signal already squared off at the edges.
    const float *master = mix->buses.back().mix.data();
    const size_t samples = static_cast<size_t>(frames) * channels;
    for (size_t i = 0; i < samples; ++i)
      output[i] += std::clamp(master[i], -1.0f, 1.0f);
    return frames;
  }

  // What the device is sent: every route's bus on the channels it is patched
  // to, `deviceChannels` wide. `output` arrives silent, and stays silent
  // wherever no route reaches.
  int renderDevice(float *output, int frames, int deviceChannels) {
    if (!output || frames <= 0 || deviceChannels <= 0)
      return 0;
    Rendering rendering(this);
    PhAudioMixGraph *mix = graph.acquire();
    if (!mix || mix->buses.empty())
      return 0;
    const int rendered = renderBuses(*mix, frames, mix->masterChannels);

    for (const PhAudioMixGraph::Route &route : mix->routes) {
      const PhAudioMixGraph::BusNode &node = mix->buses[route.bus];
      const float *busMix = node.mix.data();
      for (int c = 0; c < node.width; ++c) {
        // Past either end of the device: patched for hardware that is not
        // this machine's, so there is nowhere for it to go.
        const int target = route.channel + c;
        if (target < 0 || target >= deviceChannels)
          continue;
        for (int f = 0; f < rendered; ++f)
          output[static_cast<size_t>(f) * deviceChannels + target] +=
              busMix[static_cast<size_t>(f) * node.width + c] * route.gain;
      }
    }

    addTestTone(output, frames, deviceChannels, mix->sampleRate);

    const size_t samples = static_cast<size_t>(frames) * deviceChannels;
    for (size_t i = 0; i < samples; ++i)
      output[i] = std::clamp(output[i], -1.0f, 1.0f);
    outputMeter.measure(output, frames, deviceChannels, mix->sampleRate);
    return frames;
  }

  // Which speaker is channel 5? A second of tone on that channel alone, past
  // the mix and the routes, answers it. Bounded: it stops by itself, so a tone
  // cannot be left on a channel by a page that was closed.
  void addTestTone(float *output, int frames, int deviceChannels,
                   int sampleRate) {
    const int64_t left = toneFramesLeft.load(std::memory_order_relaxed);
    if (left <= 0)
      return;
    const int channel = toneChannel.load(std::memory_order_relaxed);
    if (channel < 0 || channel >= deviceChannels) {
      toneFramesLeft.store(0, std::memory_order_relaxed);
      return;
    }
    const uint32_t generation = toneGeneration.load(std::memory_order_relaxed);
    if (generation != toneSeen) {
      toneSeen = generation;
      toneElapsed = 0;
      tonePhase = 0.0;
    }

    // Quiet, and eased in and out: this is played over a venue's speakers by
    // someone standing next to them.
    constexpr double kLevel = 0.1; // -20 dBFS
    constexpr double kHertz = 440.0;
    const double ramp = 0.02 * sampleRate;
    const double step = 2.0 * 3.14159265358979323846 * kHertz / sampleRate;
    const int count = static_cast<int>(std::min<int64_t>(frames, left));
    for (int f = 0; f < count; ++f) {
      const double in = static_cast<double>(toneElapsed + f) / ramp;
      const double out = static_cast<double>(left - f) / ramp;
      const double envelope = std::min({1.0, in, out});
      output[static_cast<size_t>(f) * deviceChannels + channel] +=
          static_cast<float>(std::sin(tonePhase) * kLevel * envelope);
      tonePhase += step;
    }
    toneElapsed += count;
    // Subtracted rather than stored: a burst started again meanwhile keeps the
    // length it was given.
    toneFramesLeft.fetch_sub(count, std::memory_order_relaxed);
  }

  void processAudio(const float * /*input*/, float *output, int frames,
                    int channels) override {
    renderDevice(output, frames, channels);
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
  std::lock_guard lock(_impl->control);
  // finalize() drops the buses, so a server that is started again gets its
  // master mix back here rather than only in the constructor.
  if (_impl->buses.empty())
    _impl->buses.push_back(std::make_unique<PhAudioBus>("Master"));
  registerBackend(std::make_shared<PhMiniaudioBackend>());

  // The user's settings were read before this server existed, so they were
  // applied to nothing. Take them here: otherwise the device a person chose is
  // in force only for the rest of the session in which they chose it, and the
  // next launch plays out of the default again with the setting still showing
  // the choice.
  if (const auto *settings = PhSettingsServer::section<PhAudioSettings>()) {
    _impl->outputDeviceId = settings->outputDevice;
    _impl->requested = {settings->sampleRate, settings->channels,
                        settings->blockSize};
  }
  if (const auto *mix = PhSettingsServer::section<PhAudioMixSettings>()) {
    _impl->buses[0]->setGain(mix->masterGain);
    _impl->routes = mix->routes;
    setBusLayout(mix->buses);
  }

  _impl->running = true;
  _impl->openOutput();

  if (!_impl->device) {
    // Headless / no audio device: run silent (not a fatal error). The mix is
    // still rendered, on the idle clock, for whoever taps it.
    PH_LOG_WARN("PhAudioServer: no output device, running silent");
    return true;
  }
  PH_LOG_INFO("PhAudioServer: output on \"{}\" {}Hz {}ch",
              _impl->device->name(), _impl->format.sampleRate,
              _impl->format.channels);
  return true;
}

void PhAudioServer::finalize() {
  std::lock_guard lock(_impl->control);
  // Whatever pulls the mix calls into Impl from its own thread, so it goes
  // first. Only then is it safe for this thread to touch what it was reading.
  _impl->running = false;
  _impl->stopIdleClock();
  _impl->device.reset();
  _impl->voices.clear();
  _impl->listeners.clear();
  _impl->routes.clear();
  _impl->deviceChannels = 0;
  _impl->toneFramesLeft.store(0);
  // Buses hold the chains the published mix points at, so the mix goes back
  // before they do.
  _impl->graph.collect();
  _impl->buses.clear();
  _impl->declared.clear();
  _impl->backends.clear();
  _impl->outputBackend.clear();
}

void PhAudioServer::registerBackend(
    const std::shared_ptr<PhAudioBackend> &backend) {
  std::lock_guard lock(_impl->control);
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
  std::lock_guard lock(_impl->control);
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
  std::lock_guard lock(_impl->control);
  return _impl->find(name) != nullptr;
}

PhAudioBackend *PhAudioServer::getBackend(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  return _impl->find(name);
}

std::vector<std::string> PhAudioServer::getBackendNames() const {
  std::lock_guard lock(_impl->control);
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
  std::lock_guard lock(_impl->control);
  return _impl->open(desc);
}

void PhAudioServer::addSource(PhAudioSource *source) {
  std::lock_guard lock(_impl->control);
  addSource(source, {});
}

void PhAudioServer::addSource(PhAudioSource *source,
                              const std::string &busName) {
  std::lock_guard lock(_impl->control);
  if (!source)
    return;
  // One bus at a time: a source is pull-based, so being on two would consume it
  // twice and neither would hear all of it. Adding it again is how it changes
  // which one.
  auto found = std::find_if(
      _impl->voices.begin(), _impl->voices.end(),
      [&](const Impl::Voice &voice) { return voice.source == source; });
  if (found != _impl->voices.end())
    found->bus = busName;
  else
    _impl->voices.push_back({source, busName, nullptr});
  _impl->reapAndRepublish();
}

void PhAudioServer::removeSource(PhAudioSource *source) {
  std::lock_guard lock(_impl->control);
  std::erase_if(_impl->voices, [&](const Impl::Voice &voice) {
    return voice.source == source;
  });
  _impl->reapAndRepublish();
  // The caller destroys the source next, and a block may be reading it.
  _impl->awaitRender();
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice) {
  std::lock_guard lock(_impl->control);
  playOneShot(std::move(voice), {});
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice,
                                const std::string &busName) {
  std::lock_guard lock(_impl->control);
  if (!voice)
    return;
  PhAudioSource *source = voice.get();
  _impl->voices.push_back({source, busName, std::move(voice)});
  _impl->reapAndRepublish();
}

void PhAudioServer::addTap(PhAudioTap *tap, const std::string &busName) {
  std::lock_guard lock(_impl->control);
  if (!tap)
    return;
  auto found = std::find_if(
      _impl->listeners.begin(), _impl->listeners.end(),
      [&](const Impl::Listener &listener) { return listener.tap == tap; });
  if (found != _impl->listeners.end())
    found->bus = busName;
  else
    _impl->listeners.push_back({tap, busName});
  _impl->reapAndRepublish();
}

void PhAudioServer::removeTap(PhAudioTap *tap) {
  std::lock_guard lock(_impl->control);
  std::erase_if(_impl->listeners, [&](const Impl::Listener &listener) {
    return listener.tap == tap;
  });
  _impl->reapAndRepublish();
  // The caller destroys the tap next, and a block may be writing it.
  _impl->awaitRender();
}

PhAudioBus *PhAudioServer::masterBus() const {
  std::lock_guard lock(_impl->control);
  return _impl->master();
}

PhAudioBus *PhAudioServer::getBus(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  return _impl->findBus(name);
}

PhAudioBus *PhAudioServer::bus(const std::string &name) {
  std::lock_guard lock(_impl->control);
  if (name.empty())
    return _impl->master();
  if (PhAudioBus *existing = _impl->findBus(name))
    return existing;
  _impl->buses.push_back(std::make_unique<PhAudioBus>(name));
  PhAudioBus *added = _impl->buses.back().get();
  _impl->layoutChanged();
  return added;
}

std::vector<std::string> PhAudioServer::getBusNames() const {
  std::lock_guard lock(_impl->control);
  std::vector<std::string> names;
  names.reserve(_impl->buses.size());
  for (const auto &bus : _impl->buses)
    names.push_back(bus->name());
  return names;
}

void PhAudioServer::removeBus(const std::string &name) {
  std::lock_guard lock(_impl->control);
  PhAudioBus *bus = _impl->findBus(name);
  if (!bus || bus == _impl->master())
    return; // the master mix is not optional
  // What named it now names nothing, which resolves to the master mix: its
  // sources are heard there rather than falling silent unexplained.
  std::erase_if(_impl->buses, [&](const std::unique_ptr<PhAudioBus> &b) {
    return b.get() == bus;
  });
  std::erase(_impl->declared, name);
  _impl->layoutChanged();
}

void PhAudioServer::setBusLayout(const std::vector<PhAudioBusConfig> &layout) {
  std::lock_guard lock(_impl->control);
  PhAudioBus *master = _impl->master();
  if (!master)
    return;

  std::vector<std::string> wanted;
  for (const PhAudioBusConfig &config : layout) {
    // An unnamed row is one being typed, and the master mix is not a row.
    if (config.name.empty() || config.name == master->name() ||
        std::find(wanted.begin(), wanted.end(), config.name) != wanted.end())
      continue;
    wanted.push_back(config.name);
    PhAudioBus *bus = _impl->findBus(config.name);
    if (!bus) {
      _impl->buses.push_back(std::make_unique<PhAudioBus>(config.name));
      bus = _impl->buses.back().get();
    }
    bus->setChannels(config.channels);
    bus->setGain(config.gain);
    bus->setToMaster(config.toMaster);
  }

  // Only what an earlier layout made: a bus somebody created by hand is not
  // this call's to remove.
  for (const std::string &name : _impl->declared)
    if (std::find(wanted.begin(), wanted.end(), name) == wanted.end())
      std::erase_if(_impl->buses, [&](const std::unique_ptr<PhAudioBus> &b) {
        return b->name() == name;
      });
  _impl->declared = std::move(wanted);
  _impl->layoutChanged();
}

int PhAudioServer::busChannels(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  const PhAudioBus *bus = _impl->resolveBus(name);
  const bool followsMaster =
      !bus || bus == _impl->master() || bus->channels() <= 0;
  return followsMaster ? _impl->format.channels : bus->channels();
}

void PhAudioServer::setRoutes(const std::vector<PhAudioRoute> &routes) {
  std::lock_guard lock(_impl->control);
  _impl->routes = routes;
  _impl->reapAndRepublish();
}

std::vector<PhAudioRoute> PhAudioServer::getRoutes() const {
  std::lock_guard lock(_impl->control);
  return _impl->routes;
}

int PhAudioServer::outputChannels() const {
  std::lock_guard lock(_impl->control);
  return _impl->deviceChannels;
}

std::vector<float> PhAudioServer::getOutputLevels() const {
  std::lock_guard lock(_impl->control);
  return _impl->outputMeter.levels(_impl->deviceChannels);
}

std::vector<float> PhAudioServer::getBusLevels(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  const PhAudioBus *bus = name.empty() ? _impl->master() : _impl->findBus(name);
  if (!bus)
    return {};
  const bool followsMaster = bus == _impl->master() || bus->channels() <= 0;
  return bus->meter()->levels(followsMaster ? _impl->format.channels
                                            : bus->channels());
}

void PhAudioServer::playTestTone(int channel, double seconds) {
  std::lock_guard lock(_impl->control);
  if (channel < 0 || channel >= _impl->deviceChannels || seconds <= 0.0)
    return;
  // A few seconds at most, whatever was asked: this is for telling speakers
  // apart, and it plays into a room.
  const double bounded = std::min(seconds, 5.0);
  _impl->toneChannel.store(channel);
  _impl->toneGeneration.fetch_add(1);
  _impl->toneFramesLeft.store(
      static_cast<int64_t>(bounded * _impl->format.sampleRate));
}

uint64_t PhAudioServer::mixLayoutVersion() const {
  std::lock_guard lock(_impl->control);
  return _impl->layoutVersion;
}

void PhAudioServer::busChanged() {
  std::lock_guard lock(_impl->control);
  _impl->layoutChanged();
}

int PhAudioServer::renderMix(float *output, int frames, int channels) {
  return _impl->renderMix(output, frames, channels);
}

void PhAudioServer::setChain(std::unique_ptr<PhAudioChain> chain) {
  std::lock_guard lock(_impl->control);
  // Publishing nothing would leave the running chain in place, so removing the
  // chain is installing an empty one.
  if (!chain)
    chain = std::make_unique<PhAudioChain>();
  if (PhAudioBus *m = _impl->master())
    m->setChain(std::move(chain));
  _impl->reapAndRepublish();
}

bool PhAudioServer::hasChain() const {
  std::lock_guard lock(_impl->control);
  PhAudioBus *m = _impl->master();
  return m && m->chain() != nullptr;
}

bool PhAudioServer::isDeviceOpen() const {
  std::lock_guard lock(_impl->control);
  return _impl->device && _impl->device->isOpen();
}

PhAudioDevice *PhAudioServer::getOutputDevice() const {
  std::lock_guard lock(_impl->control);
  return _impl->device.get();
}

const PhAudioFormat &PhAudioServer::format() const { return _impl->format; }

void PhAudioServer::setOutputDeviceId(const std::string &deviceId) {
  std::lock_guard lock(_impl->control);
  if (_impl->outputDeviceId == deviceId)
    return;
  _impl->device.reset();
  _impl->outputDeviceId = deviceId;
  _impl->openOutput();
}

const std::string &PhAudioServer::getOutputDeviceId() const {
  std::lock_guard lock(_impl->control);
  return _impl->outputDeviceId;
}

void PhAudioServer::setFormat(const PhAudioFormat &format) {
  std::lock_guard lock(_impl->control);
  if (_impl->requested == format)
    return;
  _impl->device.reset();
  _impl->requested = format;
  _impl->openOutput();
}

std::vector<PhAudioDeviceInfo>
PhAudioServer::getDevices(PhAudioDirection direction) const {
  // Asking a host for its devices is a round trip to its server, tens of
  // milliseconds of it. The backends are held, not the lock, so a panel
  // listing devices does not keep a scene from adding a source.
  std::vector<std::shared_ptr<PhAudioBackend>> backends;
  {
    std::lock_guard lock(_impl->control);
    backends = _impl->backends;
  }
  std::vector<PhAudioDeviceInfo> devices;
  for (const auto &backend : backends)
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
  std::lock_guard lock(_impl->control);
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
      .method("getBusNames", &PhAudioServer::getBusNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The mixes a source or an output can name: the master mix, then "
            "the buses AudioMixSettings declares.")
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
      .readonly_property("outputChannels", &PhAudioServer::outputChannels)
      .meta(PhMeta::Description,
            "How many channels the open output device has -- what a route's "
            "channel counts into. Not the master mix's width, which is "
            "`channels`.")
      .method("getOutputLevels", &PhAudioServer::getOutputLevels)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Peak level of each output device channel right now, linear (1 = "
            "full scale). What is actually leaving the machine, after routing.")
      .method("getBusLevels", &PhAudioServer::getBusLevels)
      .params({"bus"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Peak level of each channel of a bus right now, linear. An empty "
            "name is the master mix.")
      .method("playTestTone", &PhAudioServer::playTestTone)
      .params({"channel", "seconds"})
      .meta(PhMeta::Description,
            "A short quiet tone on one output device channel (counted from 0), "
            "bypassing the mix, to find out which speaker that channel is. "
            "Stops by itself.")
      .readonly_property("sampleRate", &PhAudioServer::sampleRate)
      .readonly_property("channels", &PhAudioServer::channels);
}
