#include "audio/device/PhAudioServer.hpp"

#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "audio/device/PhAudioMixSettings.hpp"
#include "audio/device/PhAudioOutputLink.hpp"
#include "audio/device/PhAudioSettings.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "audio/device/PhAudioStem.hpp"
#include "audio/device/PhMiniaudioBackend.hpp"
#include "audio/dsp/PhAudioHandover.hpp"
#include "audio/dsp/PhAudioProgram.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {

// What the audio thread mixes: every bus, flattened. Immutable once published,
// which is why nothing here needs a lock -- editing means the control thread
// builds a whole new one.
//
// The snapshot owns the programs (shared_ptr) so that taking one off a bus
// cannot destroy the one the audio thread is running; the old snapshot is
// released on the control thread when it is handed back.
struct PhAudioMixGraph {
  struct Voice {
    PhAudioSource *source = nullptr;
    PhAudioStem *stem = nullptr; // of `stems`, or none
  };
  struct Program {
    std::shared_ptr<PhAudioProgram> program;
    PhAudioStem *stem = nullptr;
  };
  // The last of what a bus produced, for the routes that send it later. It
  // goes on from mix to mix: a new one is published whenever a sound begins.
  // Written and read by the audio thread only.
  struct Past {
    int channels = 0;
    int sampleRate = 0;
    size_t frames = 0;
    std::vector<float> ring; // interleaved
    uint64_t written = 0;

    // Room for the longest delay behind the largest block.
    Past(int width, int rate, int blockFrames)
        : channels(width), sampleRate(rate),
          frames(static_cast<size_t>(
                     std::ceil(PhAudioRoute::kMaxDelay * 1e-3 * rate)) +
                 static_cast<size_t>(blockFrames)),
          ring(frames * static_cast<size_t>(width), 0.0f) {}

    void write(const float *from, int count, int width) {
      for (int f = 0; f < count; ++f) {
        float *to = &ring[(written + f) % frames * channels];
        for (int c = 0; c < channels; ++c)
          to[c] = c < width ? from[static_cast<size_t>(f) * width + c] : 0.0f;
      }
      written += static_cast<uint64_t>(count);
    }
    // Frame `f` of the block of `count` that was written last, `delay` before.
    // Silence, before there was anything.
    float at(int f, int count, int delay, int channel) const {
      const uint64_t back = static_cast<uint64_t>(count - f + delay);
      return back > written || channel >= channels
                 ? 0.0f
                 : ring[(written - back) % frames * channels + channel];
    }
  };
  struct BusNode {
    float gain = 1.0f;
    bool toMaster = true;
    bool isMaster = false;
    // The bus's own width, or 0 to take the width the mix is rendered at.
    int channels = 0;
    // What `channels` came to for the block being rendered. Audio thread.
    int width = 0;
    std::vector<Program> programs;
    std::shared_ptr<PhAudioMeter> meter;
    std::vector<Voice> sources;
    std::vector<PhAudioTap *> taps;
    std::vector<float> mix;     // this bus's own sum, interleaved
    std::shared_ptr<Past> past; // null when no route is late
  };
  // One bus placed on the output device, by index into `buses`.
  struct Route {
    size_t bus = 0;
    int channel = 0;
    float gain = 1.0f;
    int delay = 0; // in frames
    // What it was sent with last, the audio thread's: from there it fades.
    // Null for one that is not late, and was not.
    std::shared_ptr<int> lag;
  };
  // Master last: everything that reaches it has been rendered by then.
  std::vector<BusNode> buses;
  // Where one source, or one bus on its way into the master, is read before
  // it is summed. Published with the buses rather than kept beside them, so
  // that resizing it for a new format is a handover like any other edit and
  // never a reallocation under the audio thread.
  std::vector<float> scratch;
  // Where a patch whose level is its stem's plays before it is summed.
  std::vector<float> aside;
  // Each once, for each has one level a block however many sounds are its.
  std::vector<std::shared_ptr<PhAudioStem>> stems;
  // What reaches the main device, and where on it.
  std::vector<Route> routes;
  // What reaches each other output: its routes, laid out at its device's
  // width in `staged` and handed to its link once per block.
  struct Send {
    PhAudioOutputLink *link = nullptr;
    int channels = 0;
    std::vector<Route> routes;
    std::vector<float> staged;
  };
  std::vector<Send> sends;
  // Who hears what the main device records, when it is open both ways. The
  // block is handed over before the mix is rendered, so that it is in it.
  PhAudioCallback *input = nullptr;
  // How wide the master mix is when the device asks for a block. A device asks
  // at its own width, which says nothing about the mix's.
  int masterChannels = 2;
  int sampleRate = 48000;
  // Frames every buffer above has room for, at the widths they were sized for.
  int blockFrames = 0;
  // One-shots this mix reads. Held here so that a voice dropped from the next
  // mix stays alive until this one has come back from the audio thread --
  // the same reason a program is held by the bus that runs it.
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
// The capture this thread is in the middle of handing a block out from.
thread_local const void *tlsCapturing = nullptr;

// What one input device records, however many listen to it.
//
// A device is opened once. Two inputs that are two channels of one interface
// are two listeners here, not two streams: a host that gives a device to one
// client at a time would refuse the second, and one that does not would be
// reading the same hardware twice.
//
// The same goes for a device that is already open as an output. Its inputs
// are that stream's, opened both ways, and this is handed them by whoever
// owns it -- the mix, for the main output, or an output's link -- instead of
// opening a stream of its own.
struct PhAudioCapture : public PhAudioCallback {
  std::string deviceId; // "backend:local"; empty = the default device
  std::string backend;
  int rate = 0; // what it is fed at
  // Exactly one of these feeds it, or none while its device is not attached.
  std::unique_ptr<PhAudioDevice> device;
  bool onMain = false;
  PhAudioOutputLink *link = nullptr;
  // Not yet placed: just made, or just taken off whatever was feeding it.
  bool adrift = true;
  // How wide what it is fed is, and which device that turned out to be.
  int channels = 0;
  std::string name;
  PhAudioMeter meter;
  // Who is handed each block. Published whole, like the mix: the device's
  // thread only ever swaps a pointer.
  PhAudioHandover<std::vector<PhAudioCallback *>> listeners;
  // Odd while a block is being handed out, for the same reason the mix has
  // one: a listener that was just taken out may still be inside it.
  std::atomic<uint64_t> epoch{0};

  bool fed() const { return device || onMain || link; }

  // `withMix`: from the thread rendering the mix, ahead of the block it is
  // about to render.
  void hear(const float *input, int inputChannels, int frames, bool withMix) {
    if (!input || frames <= 0 || inputChannels <= 0)
      return;
    epoch.fetch_add(1);
    const void *outer = tlsCapturing;
    tlsCapturing = this;
    meter.measure(input, frames, inputChannels, rate);
    PhAudioBlock block;
    block.input = input;
    block.inputChannels = inputChannels;
    block.frames = frames;
    block.withMix = withMix;
    if (const auto *heard = listeners.acquire())
      for (PhAudioCallback *listener : *heard)
        listener->processAudio(block);
    tlsCapturing = outer;
    epoch.fetch_add(1);
  }

  void processAudio(const PhAudioBlock &block) override {
    hear(block.input, block.inputChannels, block.frames, block.withMix);
  }

  // Return once no block that could still be calling a listener just removed
  // is in progress. See PhAudioServer::Impl::awaitRender().
  void awaitBlock() const {
    if (tlsCapturing == this)
      return;
    const uint64_t seen = epoch.load();
    if ((seen & 1) == 0)
      return;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (epoch.load() == seen && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
  }
};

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

} // namespace

struct PhAudioServer::Impl : public PhAudioCallback {
  explicit Impl(const PhAudioServer &server) : music(server) {}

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
  // Whether the main device is open both ways, and whether it was asked to be
  // and would not: the second is what keeps a settings edit from closing a
  // running output to ask again.
  bool mainDuplex = false;
  bool mainOneWay = false;
  // Devices that were listed and still would not open when the watcher
  // tried: held by another application, or a driver whose interface is not
  // connected -- a driver stays installed when its hardware is unplugged. Each
  // is asked again after a wait that doubles, so a device that will not open
  // is a line in the log every half minute rather than one a second, and one
  // that is plugged back in is taken up without anybody touching a setting.
  struct Refusal {
    std::string id;
    std::chrono::steady_clock::time_point again;
    std::chrono::seconds wait{0};
  };
  std::vector<Refusal> refused;

  bool isRefused(const std::string &id) const {
    const auto now = std::chrono::steady_clock::now();
    return std::any_of(refused.begin(), refused.end(),
                       [&](const Refusal &refusal) {
                         return refusal.id == id && now < refusal.again;
                       });
  }

  void refuse(const std::string &id) {
    auto found =
        std::find_if(refused.begin(), refused.end(),
                     [&](const Refusal &refusal) { return refusal.id == id; });
    if (found == refused.end())
      found = refused.insert(refused.end(), {id, {}, std::chrono::seconds(0)});
    found->wait = found->wait.count() == 0
                      ? std::chrono::seconds(5)
                      : std::min(found->wait * 2, std::chrono::seconds(30));
    found->again = std::chrono::steady_clock::now() + found->wait;
  }

  void accept(const std::string &id) {
    std::erase_if(refused,
                  [&](const Refusal &refusal) { return refusal.id == id; });
  }

  // The project's patch: which bus goes to which channels of which output.
  std::vector<PhAudioRoute> routes;
  // What the routes that are late need from one mix to the next: the past of
  // their buses, by name, and how late each is sent, in the order of `routes`.
  std::map<std::string, std::shared_ptr<PhAudioMixGraph::Past>> pasts;
  std::vector<std::shared_ptr<int>> lags;

  // The outputs besides the main one. The project names them; this machine
  // says which device each is, and one it says nothing about is not opened --
  // unlike the main output there is no default to fall back to, because the
  // default is where the main output already is.
  struct Output {
    std::string name;
    std::string deviceId; // this machine's; empty = not patched here
    std::string backend;  // the one that opened the link's device
    int rate = 0;         // what the link's device was opened at
    bool duplex = false;  // open both ways
    bool oneWay = false;  // asked to be, and would not
    std::unique_ptr<PhAudioOutputLink> link;
  };
  std::vector<Output> outputs;
  std::vector<PhAudioOutputBinding> bindings;

  // Inputs. A listener names the input it wants, the way a source names its
  // bus, and which device that is here is looked up from what this machine
  // said -- again whenever that changes, so a listener never holds a device.
  struct Ear {
    PhAudioCallback *listener = nullptr;
    std::string input;
  };
  std::vector<Ear> ears;
  std::vector<std::unique_ptr<PhAudioCapture>> captures;
  std::vector<PhAudioInputBinding> inputBindings;
  // Whether the main device that is open is the one that was asked for, or
  // the default standing in for it.
  bool outputIsWanted = true;

  // A burst of tone on one device channel, to find out which speaker it is.
  // Written by the control side, counted down by whatever renders the device.
  // On which output: null is the main one. Compared, never followed.
  std::atomic<PhAudioOutputLink *> toneLink{nullptr};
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
    std::shared_ptr<PhAudioStem> stem = PhAudioStem::joining();
  };
  struct Player {
    std::shared_ptr<PhAudioProgram> program;
    std::string bus;
    bool ending = false;
    std::shared_ptr<PhAudioStem> stem = PhAudioStem::joining();
  };
  struct Listener {
    PhAudioTap *tap = nullptr;
    std::string bus;
  };
  std::vector<Voice> voices;
  std::vector<Player> players;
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
  // Started by the engine and nothing heard yet: the devices wait to be opened
  // (ensureOpen), and a device or format chosen meanwhile is only remembered.
  // A server driven by hand (a test) is never deferred: it opens as it is
  // configured.
  bool deferred = false;
  std::jthread idleClock;
  // Notices a device that went away, and one that came back. See watch().
  std::jthread watcher;

  // Lost devices being closed, each on a thread of its own. See bury().
  struct Burial {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
  };
  std::vector<Burial> burials;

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

  // The mix clock: the last block rendered -- where it starts, how long it
  // is, when it was rendered and at what rate. Written once a block by
  // whatever renders the mix, read from anywhere; odd while being written, so
  // a reader takes the four as one reading without a lock.
  std::atomic<uint32_t> clockSequence{0};
  std::atomic<int64_t> clockBlockStart{0};
  std::atomic<int64_t> clockBlockFrames{0};
  std::atomic<int64_t> clockBlockNs{0};
  std::atomic<int> clockRate{0};

  // The tempo and the beats, on the clock above.
  PhMusicalClock music;
  PhAudioTransport blockMusic; // the audio thread's

  // A block of `frames` has been rendered: that much time has passed on the
  // speakers, whatever the block had in it.
  void advanceClock(int frames, int rate) {
    const int64_t start = clockBlockStart.load(std::memory_order_relaxed) +
                          clockBlockFrames.load(std::memory_order_relaxed);
    const int64_t now = PhShowClock::now();
    clockSequence.fetch_add(1, std::memory_order_acq_rel);
    clockBlockStart.store(start, std::memory_order_relaxed);
    clockBlockFrames.store(frames, std::memory_order_relaxed);
    clockBlockNs.store(now, std::memory_order_relaxed);
    clockRate.store(rate, std::memory_order_relaxed);
    clockSequence.fetch_add(1, std::memory_order_release);
  }

  struct ClockReading {
    int64_t blockStart = 0;
    int64_t blockFrames = 0;
    int64_t blockNs = 0;
    int rate = 0;
  };

  ClockReading readClock() const {
    for (;;) {
      const uint32_t before = clockSequence.load(std::memory_order_acquire);
      if (before & 1u)
        continue;
      ClockReading reading{clockBlockStart.load(std::memory_order_relaxed),
                           clockBlockFrames.load(std::memory_order_relaxed),
                           clockBlockNs.load(std::memory_order_relaxed),
                           clockRate.load(std::memory_order_relaxed)};
      std::atomic_thread_fence(std::memory_order_acquire);
      if (clockSequence.load(std::memory_order_relaxed) == before)
        return reading;
    }
  }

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

  Output *findOutput(const std::string &name) {
    for (Output &output : outputs)
      if (output.name == name)
        return &output;
    return nullptr;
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
    std::erase_if(players, [](const Player &player) {
      return player.ending && player.program->isFinished();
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
    const ClockReading clock = readClock();
    music.setSampleRate(next->sampleRate, clock.blockStart + clock.blockFrames);
    next->buses.reserve(buses.size());
    const auto stemOf = [&](const std::shared_ptr<PhAudioStem> &stem) {
      if (stem && std::ranges::find(next->stems, stem) == next->stems.end())
        next->stems.push_back(stem);
      return stem.get();
    };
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
      node.meter = bus->meter();
      const int width = node.channels > 0 ? node.channels : masterWidth;
      widest = std::max(widest, width);
      node.mix.assign(static_cast<size_t>(blockFrames) * width, 0.0f);
      for (const Voice &voice : voices)
        if (resolveBus(voice.bus) == bus) {
          node.sources.push_back({voice.source, stemOf(voice.stem)});
          if (voice.owned)
            next->owned.push_back(voice.owned);
        }
      for (const Player &player : players)
        if (resolveBus(player.bus) == bus)
          node.programs.push_back({player.program, stemOf(player.stem)});
      for (const Listener &listener : listeners)
        if (resolveBus(listener.bus) == bus)
          node.taps.push_back(listener.tap);
      next->buses.push_back(std::move(node));
    }
    next->scratch.assign(static_cast<size_t>(blockFrames) * widest, 0.0f);
    if (!next->stems.empty())
      next->aside.assign(next->scratch.size(), 0.0f);

    for (Output &output : outputs) {
      if (!output.link || output.link->channels() <= 0)
        continue;
      PhAudioMixGraph::Send send;
      send.link = output.link.get();
      send.channels = output.link->channels();
      send.staged.assign(static_cast<size_t>(blockFrames) * send.channels,
                         0.0f);
      next->sends.push_back(std::move(send));
    }

    for (const auto &capture : captures)
      if (capture->onMain)
        next->input = capture.get();

    // A route names its bus, like everything else, but a name no bus has
    // routes nothing: sending the master mix to wherever a mistyped bus was
    // patched would be worse than the silence there. The same goes for an
    // output that is not open on this machine.
    bool masterRouted = false;
    lags.resize(routes.size());
    std::map<std::string, std::shared_ptr<PhAudioMixGraph::Past>> needed;
    for (size_t index = 0; index < routes.size(); ++index) {
      const PhAudioRoute &route = routes[index];
      const PhAudioBus *bus = route.bus.empty() ? master() : findBus(route.bus);
      const auto at = std::find(order.begin(), order.end(), bus);
      if (!bus || at == order.end())
        continue;
      PhAudioMixGraph::Route placed{static_cast<size_t>(at - order.begin()),
                                    route.channel, route.gain};
      const double late =
          std::clamp(std::isfinite(route.delay) ? route.delay : 0.0f, 0.0f,
                     PhAudioRoute::kMaxDelay);
      placed.delay =
          static_cast<int>(std::lround(late * 1e-3 * next->sampleRate));
      // One that was late a moment ago fades back.
      if (placed.delay > 0 || lags[index]) {
        if (!lags[index])
          lags[index] = std::make_shared<int>(0);
        placed.lag = lags[index];
        PhAudioMixGraph::BusNode &node = next->buses[placed.bus];
        const int width = node.channels > 0 ? node.channels : masterWidth;
        auto &past = needed[bus->name()];
        if (!past)
          if (const auto had = pasts.find(bus->name()); had != pasts.end())
            past = had->second;
        if (!past || past->channels != width ||
            past->sampleRate != next->sampleRate)
          past = std::make_shared<PhAudioMixGraph::Past>(
              width, next->sampleRate, blockFrames);
        node.past = past;
      }
      if (route.output.empty()) {
        masterRouted = masterRouted || bus == master();
        next->routes.push_back(placed);
        continue;
      }
      const Output *output = findOutput(route.output);
      if (!output || !output->link)
        continue;
      for (auto &send : next->sends)
        if (send.link == output->link.get())
          send.routes.push_back(placed);
    }
    // The master mix goes to the main device's first channels unless the
    // project says where on it it goes. Adding a route for another bus, or to
    // another output, must not be what takes the master away.
    if (!masterRouted && !order.empty())
      next->routes.push_back({order.size() - 1, 0, 1.0f});
    pasts = std::move(needed);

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
                                      std::string *openedBy = nullptr,
                                      bool *wanted = nullptr,
                                      bool orDefault = true) const {
    if (wanted)
      *wanted = true;
    if (!desc.deviceId.empty()) {
      const auto [name, local] = splitDeviceId(desc.deviceId);
      PhAudioBackend *backend = find(name);
      if (backend) {
        PhAudioDeviceDesc named = desc;
        named.deviceId = local;
        if (auto opened = backend->openDevice(named)) {
          if (openedBy)
            *openedBy = name;
          return opened;
        }
      }
      // The main output plays through the default rather than not at all. Any
      // other output stays closed: the default is where the main output
      // already is, and a second mix landing on it is not a fallback.
      if (!orDefault) {
        // Both ways is something tried on the way to opening it one way, and
        // the caller says what it did instead.
        if (desc.direction != PhAudioDirection::Duplex)
          PH_LOG_WARN("PhAudioServer: {} device \"{}\" {}, so it is not open",
                      directionName(desc.direction), desc.deviceId,
                      backend ? "could not be opened"
                              : "names a backend that is not loaded");
        return nullptr;
      }
      PH_LOG_WARN("PhAudioServer: {} device \"{}\" {}, using the default",
                  directionName(desc.direction), desc.deviceId,
                  backend ? "could not be opened"
                          : "names a backend that is not loaded");
      if (wanted)
        *wanted = false;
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

  // Close a device that is lost, without waiting for it.
  //
  // Closing means asking the host to stop a stream, and a host that has
  // already taken the device away may never answer (PulseAudio on PipeWire
  // does exactly this for a sink that was unloaded). Done here, that would
  // hold the control lock for good: no scene could add a source and the
  // editor would stop at its next question. So the device is silenced -- which
  // returns at once and is what makes letting go of it safe -- and closed on a
  // thread nobody waits for.
  void bury(std::unique_ptr<PhAudioDevice> lost) {
    if (!lost)
      return;
    lost->silence();
    std::erase_if(burials, [](Burial &burial) {
      if (!burial.done->load())
        return false;
      burial.thread.join();
      return true;
    });
    auto done = std::make_shared<std::atomic<bool>>(false);
    burials.push_back({std::thread([device = std::move(lost), done]() mutable {
                         PhThread::setCurrentThreadName("PhAudioClose");
                         device.reset();
                         done->store(true);
                       }),
                       done});
  }

  // Whether an output's device has to be opened both ways: this machine has
  // patched an input to it.
  //
  // Decided by what is patched, not by who is listening. A scene that starts
  // or stops listening must not be what closes a running output to open it
  // the other way round -- and a driver that gives itself to one client at a
  // time could not be opened a second time to record anyway.
  bool recordsToo(const std::string &deviceId) const {
    return !deviceId.empty() &&
           std::any_of(inputBindings.begin(), inputBindings.end(),
                       [&](const PhAudioInputBinding &binding) {
                         return binding.device == deviceId;
                       });
  }

  // Open an output's device -- both ways when an input is patched to it, and
  // one way when it will not open like that: two ids that happen to be one
  // box are two devices to most hosts.
  std::unique_ptr<PhAudioDevice> openPlaying(PhAudioDeviceDesc desc,
                                             std::string *openedBy,
                                             bool *wanted, bool orDefault,
                                             bool *both, bool *oneWay) {
    *both = false;
    *oneWay = false;
    if (recordsToo(desc.deviceId)) {
      // A stream of its own on that device would be in the way.
      for (const auto &capture : captures)
        if (capture->deviceId == desc.deviceId && capture->device)
          closeCapture(*capture);
      desc.direction = PhAudioDirection::Duplex;
      if (auto opened = open(desc, openedBy, nullptr, /*orDefault*/ false)) {
        *both = true;
        if (wanted)
          *wanted = true;
        return opened;
      }
      *oneWay = true;
      PH_LOG_INFO("PhAudioServer: \"{}\" does not open both ways, so its "
                  "inputs are opened apart from its outputs",
                  desc.deviceId);
      desc.direction = PhAudioDirection::Playback;
    }
    return open(desc, openedBy, wanted, orDefault);
  }

  // Take an output's device out of the mix, then close it. In that order: the
  // mix thread writes the link's ring, so it has to have stopped before the
  // ring goes.
  void closeLink(Output &output, bool lost = false) {
    if (!output.link)
      return;
    std::unique_ptr<PhAudioOutputLink> link = std::move(output.link);
    output.backend.clear();
    output.duplex = false;
    for (const auto &capture : captures)
      if (capture->link == link.get()) {
        link->setInput(nullptr);
        capture->link = nullptr;
        capture->adrift = true;
      }
    if (toneLink.load() == link.get())
      toneFramesLeft.store(0);
    reapAndRepublish();
    awaitRender();
    if (lost)
      bury(link->releaseDevice());
  }

  // Open the device this machine has for an output, if it has said one. The
  // caller publishes afterwards, so several can be opened for one publish, and
  // places the inputs (hostCaptures).
  void openLink(Output &output) {
    closeLink(output);
    output.oneWay = false;
    if (output.deviceId.empty() || deferred || PhShowClock::isDriven())
      return;
    auto link = std::make_unique<PhAudioOutputLink>();
    PhAudioDeviceDesc desc;
    desc.direction = PhAudioDirection::Playback;
    // At the mix's rate: the link takes up the two clocks drifting, not a
    // different rate altogether.
    desc.format = {format.sampleRate, 0, requested.blockSize};
    desc.deviceId = output.deviceId;
    desc.callback = link.get();
    std::string backend;
    auto opened = openPlaying(desc, &backend, nullptr, /*orDefault*/ false,
                              &output.duplex, &output.oneWay);
    if (!opened)
      return;
    // A driver that has its own idea of the rate says so rather than
    // converting. The link takes up two clocks drifting, not two rates.
    if (opened->format().sampleRate != format.sampleRate) {
      PH_LOG_WARN("PhAudioServer: output \"{}\" is not open: \"{}\" runs at "
                  "{}Hz and the mix at {}Hz",
                  output.name, opened->name(), opened->format().sampleRate,
                  format.sampleRate);
      output.duplex = false;
      return;
    }
    PH_LOG_INFO("PhAudioServer: output \"{}\" on \"{}\" {}ch", output.name,
                opened->name(), opened->format().channels);
    link->attach(std::move(opened));
    output.link = std::move(link);
    output.backend = backend;
    output.rate = format.sampleRate;
  }

  const std::string &deviceForInput(const std::string &input) const {
    static const std::string none;
    for (const PhAudioInputBinding &binding : inputBindings)
      if (binding.input == input)
        return binding.device;
    return none;
  }

  PhAudioCapture *findCapture(const std::string &deviceId) const {
    for (const auto &capture : captures)
      if (capture->deviceId == deviceId)
        return capture.get();
    return nullptr;
  }

  // Open a stream of a capture's own. A named device that is not there
  // stays closed, unlike the main output: the default microphone standing in
  // for an interface's input would put a signal nobody chose into the mix,
  // and a microphone in the room with the speakers is a feedback loop.
  void openCapture(PhAudioCapture &capture) {
    // What is heard now belongs to no frame of a driven show.
    if (PhShowClock::isDriven())
      return;
    PhAudioDeviceDesc desc;
    desc.direction = PhAudioDirection::Capture;
    desc.format = {format.sampleRate, 0, requested.blockSize};
    desc.deviceId = capture.deviceId;
    desc.callback = &capture;
    capture.rate = format.sampleRate;
    capture.meter.clear();
    capture.device = open(desc, &capture.backend, nullptr,
                          /*orDefault*/ capture.deviceId.empty());
    if (capture.device &&
        capture.device->format().sampleRate != format.sampleRate) {
      PH_LOG_WARN("PhAudioServer: input device \"{}\" is not open: it runs "
                  "at {}Hz and the mix at {}Hz",
                  capture.device->name(), capture.device->format().sampleRate,
                  format.sampleRate);
      capture.device.reset();
      capture.backend.clear();
    }
    if (capture.device) {
      capture.channels = std::max(0, capture.device->format().channels);
      capture.name = capture.device->name();
    }
  }

  // Stop whatever feeds a capture: its own device, or the output it rides.
  // Its own device, when lost, is not waited for.
  void closeCapture(PhAudioCapture &capture, bool lost = false) {
    if (capture.link) {
      capture.link->setInput(nullptr);
      capture.link = nullptr;
    }
    if (capture.onMain) {
      capture.onMain = false;
      reapAndRepublish();
      awaitRender();
    }
    if (lost)
      bury(std::move(capture.device));
    else
      capture.device.reset();
    capture.backend.clear();
    capture.channels = 0;
    capture.name.clear();
    capture.adrift = true;
  }

  // Put each capture on what should feed it: the main device or an output's,
  // where that is the capture's device open both ways, and otherwise a stream
  // of its own. Run after anything that opened or closed a device, because
  // which of the three it is follows from what is open.
  void hostCaptures() {
    bool mainChanged = false;
    for (const auto &held : captures) {
      PhAudioCapture &capture = *held;
      const bool onMain =
          device && mainDuplex && capture.deviceId == outputDeviceId;
      PhAudioOutputLink *link = nullptr;
      if (!onMain && !capture.deviceId.empty())
        for (const Output &output : outputs)
          if (output.link && output.duplex &&
              output.deviceId == capture.deviceId)
            link = output.link.get();

      if (onMain) {
        if (!capture.onMain) {
          closeCapture(capture);
          capture.onMain = true;
          mainChanged = true;
        }
        capture.rate = format.sampleRate;
        capture.channels = device->inputChannels();
        capture.name = device->name();
        capture.adrift = false;
      } else if (link) {
        if (capture.link != link) {
          closeCapture(capture);
          capture.rate = format.sampleRate;
          capture.channels = link->inputChannels();
          capture.name = link->device()->name();
          capture.link = link;
          link->setInput(&capture);
        }
        capture.adrift = false;
      } else {
        if (capture.onMain || capture.link)
          closeCapture(capture);
        // Once: after that it is the watcher that notices the device is back.
        if (capture.adrift && !capture.device)
          openCapture(capture);
        capture.adrift = false;
      }
    }
    if (mainChanged)
      reapAndRepublish();
  }

  // Who each capture hands its blocks to, worked out again from the ears and
  // from which device each one's input is on this machine. Captures nobody
  // listens to any more are closed; ones newly wanted are opened.
  void resolveEars() {
    std::vector<std::string> wanted;
    for (const Ear &ear : ears) {
      const std::string &deviceId = deviceForInput(ear.input);
      if (std::find(wanted.begin(), wanted.end(), deviceId) == wanted.end())
        wanted.push_back(deviceId);
    }
    for (const std::string &deviceId : wanted)
      if (!findCapture(deviceId)) {
        auto capture = std::make_unique<PhAudioCapture>();
        capture->deviceId = deviceId;
        captures.push_back(std::move(capture));
      }

    for (const auto &capture : captures) {
      capture->listeners.collect();
      auto heard = std::make_unique<std::vector<PhAudioCallback *>>();
      for (const Ear &ear : ears)
        if (deviceForInput(ear.input) == capture->deviceId)
          heard->push_back(ear.listener);
      capture->listeners.publish(std::move(heard));
      // Whoever was just taken off this capture is about to go away.
      capture->awaitBlock();
    }

    // Closed first and dropped afterwards: closing one republishes the mix,
    // which walks this list.
    const auto unwanted = [&](const std::unique_ptr<PhAudioCapture> &capture) {
      return std::find(wanted.begin(), wanted.end(), capture->deviceId) ==
             wanted.end();
    };
    for (const auto &capture : captures)
      if (unwanted(capture))
        closeCapture(*capture);
    std::erase_if(captures, unwanted);
    hostCaptures();
  }

  const std::string &deviceFor(const std::string &output) const {
    static const std::string none;
    for (const PhAudioOutputBinding &binding : bindings)
      if (binding.output == output)
        return binding.device;
    return none;
  }

  // What the mix runs at before a device says: what was asked for, with the
  // defaults where nothing was. A clip decoded before the device opens is
  // decoded at this rate, and the device is then asked for it.
  void adoptRequested() {
    format = requested;
    if (format.channels <= 0)
      format.channels = PhAudioFormat{}.channels;
    if (format.sampleRate <= 0)
      format.sampleRate = PhAudioFormat{}.sampleRate;
  }

  // The devices, the first time something is to be heard: an empty project, a
  // headless tool or a runtime that plays nothing does not take the
  // headphones. The mix clock starts here too.
  void ensureOpen() {
    if (!deferred)
      return;
    deferred = false;
    openOutput();
    if (PhShowClock::isDriven())
      return;
    startWatching();
    if (device)
      PH_LOG_INFO("PhAudioServer: output on \"{}\" {}Hz {}ch", device->name(),
                  format.sampleRate, format.channels);
    else
      PH_LOG_WARN("PhAudioServer: no output device, running silent");
  }

  void openOutput() {
    if (deferred) {
      adoptRequested();
      return;
    }
    PhAudioDeviceDesc desc;
    desc.direction = PhAudioDirection::Playback;
    desc.format = requested;
    desc.deviceId = outputDeviceId;
    desc.callback = this;
    outputBackend.clear();
    // One thread pulls the mix at a time, so the stand-in stops before a
    // device that might start calling back is opened.
    stopIdleClock();
    // Whoever drives the show's clock pulls the mix, frame by frame.
    if (!PhShowClock::isDriven())
      device = openPlaying(desc, &outputBackend, &outputIsWanted,
                           /*orDefault*/ true, &mainDuplex, &mainOneWay);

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

    // The other outputs and the inputs run at the mix's rate. When that has
    // not changed they are left alone: the main device coming and going is no
    // reason for a second device to drop out.
    for (Output &output : outputs)
      if (!output.link || output.rate != format.sampleRate)
        openLink(output);
    for (const auto &capture : captures)
      if (capture->device && capture->rate != format.sampleRate)
        closeCapture(*capture);

    // The mix buffers are sized for a format, and it may just have changed.
    reapAndRepublish();
    hostCaptures();
    if (!device)
      startIdleClock();
  }

  // One look at whether the devices are still the ones that were asked for.
  //
  // A device does not say goodbye in any way two hosts agree on, and one that
  // comes back says nothing at all. So this is asked rather than awaited: is
  // anything open that has stopped, and is anything wanted that is not open
  // but is attached now. Losing the main device leaves the mix on the idle
  // clock or on the default device, and its return puts it back; losing
  // another output closes it until it returns.
  //
  // Listing devices is a round trip to the host, so it is done only when
  // something is actually missing, and without the lock.
  void checkDevices(std::unique_lock<std::recursive_mutex> &lock) {
    if (device && device->isLost()) {
      PH_LOG_WARN("PhAudioServer: output device \"{}\" stopped",
                  device->name());
      bury(std::move(device));
      openOutput();
    }
    for (Output &output : outputs)
      if (output.link && output.link->isLost()) {
        PH_LOG_WARN("PhAudioServer: output \"{}\" lost its device",
                    output.name);
        closeLink(output, /*lost*/ true);
      }

    for (const auto &capture : captures)
      if (capture->device && capture->device->isLost()) {
        PH_LOG_WARN("PhAudioServer: input device \"{}\" stopped",
                    capture->device->name());
        closeCapture(*capture, /*lost*/ true);
      }
    // An input that rode a device that just went is on its own until that
    // device is back.
    hostCaptures();

    const auto missing = [this] {
      std::vector<std::string> ids;
      if (!outputDeviceId.empty() && (!device || !outputIsWanted))
        ids.push_back(outputDeviceId);
      for (const Output &output : outputs)
        if (!output.link && !output.deviceId.empty())
          ids.push_back(output.deviceId);
      return ids;
    };
    const bool inputMissing =
        std::any_of(captures.begin(), captures.end(),
                    [](const auto &capture) { return !capture->fed(); });
    if (missing().empty() && !inputMissing)
      return;

    const std::vector<std::shared_ptr<PhAudioBackend>> asked = backends;
    lock.unlock();
    std::vector<std::string> attached;
    std::vector<std::string> recording;
    for (const auto &backend : asked) {
      for (const PhAudioDeviceInfo &info :
           backend->enumerateDevices(PhAudioDirection::Playback))
        attached.push_back(backend->name() + ":" + info.id);
      if (inputMissing)
        for (const PhAudioDeviceInfo &info :
             backend->enumerateDevices(PhAudioDirection::Capture))
          recording.push_back(backend->name() + ":" + info.id);
    }
    lock.lock();

    const auto listed = [](const std::vector<std::string> &ids,
                           const std::string &id) {
      return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    // What has gone away is asked for as soon as it is back.
    std::erase_if(refused, [&](const Refusal &refusal) {
      return !listed(attached, refusal.id) && !listed(recording, refusal.id);
    });
    const auto isAttached = [&](const std::string &id) {
      return listed(attached, id) && !isRefused(id);
    };
    if (!outputDeviceId.empty() && (!device || !outputIsWanted) &&
        isAttached(outputDeviceId)) {
      // Tried on its own first, playing nothing: whatever is standing in for
      // it is left alone unless the device asked for really does open. Being
      // listed is not being there.
      struct Nothing : PhAudioCallback {
        void processAudio(const PhAudioBlock &) override {}
      } nothing;
      PhAudioDeviceDesc probe;
      probe.direction = PhAudioDirection::Playback;
      probe.format = requested;
      probe.deviceId = outputDeviceId;
      probe.callback = &nothing;
      const bool opens =
          open(probe, nullptr, nullptr, /*orDefault*/ false) != nullptr;
      if (opens) {
        PH_LOG_INFO("PhAudioServer: output device \"{}\" is back",
                    outputDeviceId);
        device.reset();
        openOutput(); // which reopened the others as well
      }
      if (opens && device && outputIsWanted)
        accept(outputDeviceId);
      else
        refuse(outputDeviceId);
    } else {
      bool opened = false;
      for (Output &output : outputs)
        if (!output.link && !output.deviceId.empty() &&
            isAttached(output.deviceId)) {
          openLink(output);
          opened = opened || output.link != nullptr;
          if (output.link)
            accept(output.deviceId);
          else
            refuse(output.deviceId);
        }
      if (opened) {
        reapAndRepublish();
        hostCaptures();
      }
    }

    // An input's device that is attached again, or -- for the default one --
    // any recording device at all where there was none. After the outputs: one
    // that came back open both ways has taken its inputs with it.
    for (const auto &capture : captures) {
      if (capture->fed())
        continue;
      const bool back = capture->deviceId.empty()
                            ? !recording.empty()
                            : listed(recording, capture->deviceId) &&
                                  !isRefused(capture->deviceId);
      if (!back)
        continue;
      openCapture(*capture);
      if (capture->deviceId.empty())
        continue;
      if (capture->fed())
        accept(capture->deviceId);
      else
        refuse(capture->deviceId);
    }
  }

  void startWatching() {
    if (watcher.joinable())
      return;
    watcher = std::jthread([this](std::stop_token stop) {
      PhThread::setCurrentThreadName("PhAudioWatch");
      std::mutex idle;
      std::condition_variable_any wake;
      while (!stop.stop_requested()) {
        {
          std::unique_lock wait(idle);
          wake.wait_for(wait, stop, std::chrono::seconds(1),
                        [] { return false; });
        }
        if (stop.stop_requested())
          break;
        std::unique_lock lock(control);
        if (running)
          checkDevices(lock);
      }
    });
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
    if (!running || idleClock.joinable() || PhShowClock::isDriven())
      return;
    const int rate = std::max(1, format.sampleRate);
    const int channels = std::max(1, format.channels);
    idleClock = std::jthread([this, rate, channels](std::stop_token stop) {
      PhThread::setCurrentThreadName("PhAudioIdle");
      // As a device's own thread is: while it is late the mix clock stands
      // still, and every timeline and movie with it.
      PhThread::setCurrentThreadPriority(PhThread::Priority::High);
      PhThread::setCurrentThreadPunctual();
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

  static void accumulate(PhAudioSource *src, const PhAudioStem *stem,
                         float *scratch, float *out, int frames, int channels) {
    const size_t samples = static_cast<size_t>(frames) * channels;
    std::fill_n(scratch, samples, 0.0f);

    const int produced = src->read(scratch, frames, channels);
    if (stem && !stem->isOpen())
      stem->apply(scratch, channels);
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
  // Each bus is mixed at its own width -- its sources are read at it, its
  // programs run at it, its taps are written from it -- and only on the way
  // into the master is it fitted to the master's.
  //
  // Audio thread (or whichever single thread drives the mix). Realtime-safe:
  // no allocation, no locks.
  int renderBuses(PhAudioMixGraph &mix, int frames, int masterWidth) {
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

    const int64_t first = clockBlockStart.load(std::memory_order_relaxed) +
                          clockBlockFrames.load(std::memory_order_relaxed);
    const PhAudioTransport transport = music.transport(first, frames);
    for (const auto &stem : mix.stems)
      stem->beginBlock(first, frames, mix.sampleRate);

    blockMusic = transport;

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

      for (const auto &[source, stem] : node.sources) {
        if (source->isFinished() || (stem && stem->isStill()))
          continue;
        accumulate(source, stem, scratch, busMix, frames, width);
      }

      // What has a sound of its own first, and then what works on the bus:
      // an effect hears the patches that play into it, whichever was opened
      // before the other.
      bool hasEffects = false;
      for (const auto &[program, stem] : node.programs) {
        if (program->begin()) {
          hasEffects = true;
        } else if (!stem || stem->isOpen()) {
          program->process(busMix, scratch, width, frames, mix.sampleRate,
                           transport);
        } else if (!stem->isStill()) {
          float *aside = mix.aside.data();
          std::fill_n(aside, samples, 0.0f);
          program->process(aside, scratch, width, frames, mix.sampleRate,
                           transport);
          stem->apply(aside, width);
          for (size_t i = 0; i < samples; ++i)
            busMix[i] += aside[i];
        }
      }
      if (hasEffects)
        for (const auto &[program, stem] : node.programs)
          if (program->isInserted())
            program->process(busMix, scratch, width, frames, mix.sampleRate,
                             transport);
      if (node.gain != 1.0f)
        for (size_t i = 0; i < samples; ++i)
          busMix[i] *= node.gain;

      // Taps and the meter see what the bus actually produced, after its
      // programs and gain -- what a listener of this bus would hear.
      for (PhAudioTap *tap : node.taps)
        tap->write(busMix, frames, width);
      if (node.past)
        node.past->write(busMix, frames, width);
      if (node.meter)
        node.meter->measure(busMix, frames, width, mix.sampleRate);
    }
    return frames;
  }

  // Lay a set of routes out on `width` channels of `into`, which is silent
  // where no route has written yet.
  static void place(const PhAudioMixGraph &mix,
                    const std::vector<PhAudioMixGraph::Route> &routes,
                    float *into, int frames, int width) {
    for (const PhAudioMixGraph::Route &route : routes) {
      const PhAudioMixGraph::BusNode &node = mix.buses[route.bus];
      const float *busMix = node.mix.data();
      const PhAudioMixGraph::Past *past = node.past.get();
      const bool isLate = past && route.lag;
      const int before = isLate ? *route.lag : 0;
      for (int c = 0; c < node.width; ++c) {
        // Past either end of the device: patched for hardware that is not
        // this machine's, so there is nowhere for it to go.
        const int target = route.channel + c;
        if (target < 0 || target >= width)
          continue;
        if (isLate) {
          for (int f = 0; f < frames; ++f) {
            float sample = past->at(f, frames, route.delay, c);
            // Another delay is another place in the sound: over to it without
            // a click.
            if (before != route.delay) {
              const float in = static_cast<float>(f + 1) / frames;
              sample = sample * in + past->at(f, frames, before, c) * (1 - in);
            }
            into[static_cast<size_t>(f) * width + target] +=
                sample * route.gain;
          }
          continue;
        }
        for (int f = 0; f < frames; ++f)
          into[static_cast<size_t>(f) * width + target] +=
              busMix[static_cast<size_t>(f) * node.width + c] * route.gain;
      }
      if (isLate)
        *route.lag = route.delay;
    }
  }

  // What every other output is sent, written to its link. Done by whatever
  // renders the buses, once per block: the sources were read once, so this is
  // the only moment their sound exists to be sent anywhere.
  void renderSends(PhAudioMixGraph &mix, int frames) {
    for (PhAudioMixGraph::Send &send : mix.sends) {
      float *staged = send.staged.data();
      const size_t samples = static_cast<size_t>(frames) * send.channels;
      std::fill_n(staged, samples, 0.0f);
      place(mix, send.routes, staged, frames, send.channels);
      if (toneLink.load(std::memory_order_relaxed) == send.link)
        addTestTone(staged, frames, send.channels, mix.sampleRate);
      for (size_t i = 0; i < samples; ++i)
        staged[i] = std::clamp(staged[i], -1.0f, 1.0f);
      send.link->meter().measure(staged, frames, send.channels, mix.sampleRate);
      send.link->write(staged, frames);
    }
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
    const int block = frames;
    frames = renderBuses(*mix, frames, channels);
    advanceClock(block, mix->sampleRate);
    if (frames <= 0)
      return 0;
    renderSends(*mix, frames);

    // Master is last. The clamp is last too: an effect wants the headroom the
    // mix has, not a signal already squared off at the edges.
    const float *master = mix->buses.back().mix.data();
    const size_t samples = static_cast<size_t>(frames) * channels;
    for (size_t i = 0; i < samples; ++i)
      output[i] += std::clamp(master[i], -1.0f, 1.0f);
    return frames;
  }

  // What the main device is sent: every route's bus on the channels it is
  // patched to, as wide as the device. The output arrives silent, and stays
  // silent wherever no route reaches.
  //
  // A device open both ways hands over what it recorded first, so that an
  // input on it is in the very block being rendered: one clock, nothing
  // between.
  int renderDevice(const PhAudioBlock &block) {
    float *output = block.output;
    const int frames = block.frames;
    const int deviceChannels = block.outputChannels;
    if (!output || frames <= 0 || deviceChannels <= 0)
      return 0;
    Rendering rendering(this);
    PhAudioMixGraph *mix = graph.acquire();
    if (!mix || mix->buses.empty())
      return 0;
    if (mix->input && block.input) {
      PhAudioBlock recorded;
      recorded.input = block.input;
      recorded.inputChannels = block.inputChannels;
      recorded.frames = frames;
      recorded.withMix = true;
      mix->input->processAudio(recorded);
    }
    const int rendered = renderBuses(*mix, frames, mix->masterChannels);
    advanceClock(frames, mix->sampleRate);
    renderSends(*mix, rendered);
    place(*mix, mix->routes, output, rendered, deviceChannels);
    if (toneLink.load(std::memory_order_relaxed) == nullptr)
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

  void processAudio(const PhAudioBlock &block) override { renderDevice(block); }
};

PhAudioServer::PhAudioServer() : _impl(std::make_unique<Impl>(*this)) {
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
    _impl->bindings = settings->outputs;
    _impl->inputBindings = settings->inputs;
    _impl->outputDeviceId = settings->outputDevice;
    _impl->requested = {settings->sampleRate, settings->channels,
                        settings->blockSize};
  }
  if (const auto *mix = PhSettingsServer::section<PhAudioMixSettings>()) {
    _impl->buses[0]->setGain(mix->masterGain);
    _impl->routes = mix->routes;
    setBusLayout(mix->buses);
    setOutputNames(mix->outputs);
  }

  _impl->running = true;
  // Opened when something is first to be heard (ensureOpen); with no device
  // then, the mix runs silent on the idle clock for whoever taps it.
  _impl->deferred = true;
  _impl->adoptRequested();
  return true;
}

void PhAudioServer::finalize() {
  // Before the lock: the watcher takes it, so it cannot be waited for while
  // holding it.
  if (_impl->watcher.joinable()) {
    _impl->watcher.request_stop();
    _impl->watcher.join();
  }
  std::lock_guard lock(_impl->control);
  // Whatever pulls the mix calls into Impl from its own thread, so it goes
  // first. Only then is it safe for this thread to touch what it was reading.
  _impl->running = false;
  _impl->deferred = false;
  _impl->stopIdleClock();
  _impl->device.reset();
  _impl->mainDuplex = false;
  // Before the outputs: a capture may be riding one of their devices.
  for (const auto &capture : _impl->captures)
    _impl->closeCapture(*capture);
  // Nothing renders the mix now, so nothing writes the links' rings.
  _impl->outputs.clear();
  // Each capture's device went with it, which stopped its thread; nothing is
  // listening after that.
  _impl->captures.clear();
  _impl->ears.clear();
  _impl->inputBindings.clear();
  // A lost device that is still being closed is given a moment and then left
  // to it: whatever it is waiting on may never come.
  const auto patience =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  for (Impl::Burial &burial : _impl->burials) {
    while (!burial.done->load() && std::chrono::steady_clock::now() < patience)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (burial.done->load())
      burial.thread.join();
    else
      burial.thread.detach();
  }
  _impl->burials.clear();
  _impl->refused.clear();
  _impl->bindings.clear();
  _impl->toneLink.store(nullptr);
  _impl->voices.clear();
  _impl->players.clear();
  _impl->listeners.clear();
  _impl->routes.clear();
  _impl->lags.clear();
  _impl->pasts.clear();
  _impl->deviceChannels = 0;
  _impl->toneFramesLeft.store(0);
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
  _impl->refused.clear();

  // A backend that arrives after the settings named one of its devices -- a
  // plugin loads later than the engine starts -- takes the output over now.
  // Nothing else reopens: a backend that merely exists is not a reason to move
  // the sound, and one that opens anything (the null one) would otherwise turn
  // a machine with no sound card into one that reports a device.
  if (splitDeviceId(_impl->outputDeviceId).first == backend->name() &&
      _impl->outputBackend != backend->name()) {
    _impl->device.reset();
    _impl->openOutput();
    return; // which opened the other outputs as well
  }
  bool opened = false;
  for (Impl::Output &output : _impl->outputs)
    if (!output.link &&
        splitDeviceId(output.deviceId).first == backend->name()) {
      _impl->openLink(output);
      opened = opened || output.link != nullptr;
    }
  if (opened) {
    _impl->reapAndRepublish();
    _impl->hostCaptures();
  }
}

void PhAudioServer::unregisterBackend(const std::string &name) {
  std::lock_guard lock(_impl->control);
  // The open device is that backend's object, so it goes before the backend
  // does. Devices other callers opened on it are theirs to close first.
  _impl->refused.clear();
  const bool inUse = _impl->outputBackend == name;
  if (inUse) {
    _impl->device.reset();
    _impl->mainDuplex = false;
  }
  for (Impl::Output &output : _impl->outputs)
    if (output.backend == name)
      _impl->closeLink(output);
  for (const auto &capture : _impl->captures)
    if (capture->backend == name)
      _impl->closeCapture(*capture);

  std::erase_if(_impl->backends, [&](const std::shared_ptr<PhAudioBackend> &b) {
    return b->name() == name;
  });

  if (inUse)
    _impl->openOutput();
  else
    _impl->hostCaptures();
}

bool PhAudioServer::hasBackend(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  return _impl->find(name) != nullptr;
}

PhAudioBackend *PhAudioServer::findBackend(const std::string &name) const {
  std::lock_guard lock(_impl->control);
  return _impl->find(name);
}

std::vector<std::string> PhAudioServer::backendNames() const {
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
  _impl->ensureOpen();
  // One bus at a time: a source is pull-based, so being on two would consume it
  // twice and neither would hear all of it. Adding it again is how it changes
  // which one.
  auto found = std::find_if(
      _impl->voices.begin(), _impl->voices.end(),
      [&](const Impl::Voice &voice) { return voice.source == source; });
  if (found != _impl->voices.end()) {
    found->bus = busName;
    if (auto stem = PhAudioStem::joining())
      found->stem = std::move(stem);
  } else {
    _impl->voices.push_back({source, busName, nullptr});
  }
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
  _impl->ensureOpen();
  PhAudioSource *source = voice.get();
  _impl->voices.push_back({source, busName, std::move(voice)});
  _impl->reapAndRepublish();
}

void PhAudioServer::addTap(PhAudioTap *tap, const std::string &busName) {
  std::lock_guard lock(_impl->control);
  if (!tap)
    return;
  _impl->ensureOpen();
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

void PhAudioServer::addProgram(std::shared_ptr<PhAudioProgram> program,
                               const std::string &busName) {
  std::lock_guard lock(_impl->control);
  if (!program)
    return;
  _impl->ensureOpen();
  auto found =
      std::ranges::find(_impl->players, program, &Impl::Player::program);
  if (found != _impl->players.end()) {
    found->bus = busName;
    if (auto stem = PhAudioStem::joining())
      found->stem = std::move(stem);
  } else {
    _impl->players.push_back({std::move(program), busName});
  }
  _impl->reapAndRepublish();
}

void PhAudioServer::removeProgram(
    const std::shared_ptr<PhAudioProgram> &program) {
  std::lock_guard lock(_impl->control);
  auto found =
      std::ranges::find(_impl->players, program, &Impl::Player::program);
  if (found == _impl->players.end())
    return;
  // It stays in the mix until the last of it is out.
  program->end();
  found->ending = true;
  _impl->reapAndRepublish();
}

size_t PhAudioServer::programCount() const {
  std::lock_guard lock(_impl->control);
  return static_cast<size_t>(
      std::ranges::count(_impl->players, false, &Impl::Player::ending));
}

PhAudioBus *PhAudioServer::masterBus() const {
  std::lock_guard lock(_impl->control);
  return _impl->master();
}

PhAudioBus *PhAudioServer::findBus(const std::string &name) const {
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

std::vector<std::string> PhAudioServer::busNames() const {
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
  // One that goes elsewhere now begins as it is, rather than fading from how
  // late another was.
  _impl->lags.resize(routes.size());
  for (size_t i = 0; i < std::min(routes.size(), _impl->routes.size()); ++i)
    if (routes[i].bus != _impl->routes[i].bus ||
        routes[i].output != _impl->routes[i].output)
      _impl->lags[i].reset();
  _impl->routes = routes;
  _impl->reapAndRepublish();
}

std::vector<PhAudioRoute> PhAudioServer::routes() const {
  std::lock_guard lock(_impl->control);
  return _impl->routes;
}

void PhAudioServer::setOutputNames(const std::vector<std::string> &names) {
  std::lock_guard lock(_impl->control);
  // What is still wanted keeps its device open; what is gone is closed.
  std::vector<Impl::Output> kept;
  for (const std::string &name : names) {
    if (name.empty() ||
        std::any_of(kept.begin(), kept.end(),
                    [&](const Impl::Output &o) { return o.name == name; }))
      continue;
    if (Impl::Output *existing = _impl->findOutput(name)) {
      kept.push_back(std::move(*existing));
      existing->name.clear(); // moved from: not found again, not closed below
      continue;
    }
    Impl::Output added;
    added.name = name;
    added.deviceId = _impl->deviceFor(name);
    kept.push_back(std::move(added));
  }
  for (Impl::Output &dropped : _impl->outputs)
    _impl->closeLink(dropped);
  _impl->outputs = std::move(kept);
  for (Impl::Output &output : _impl->outputs)
    if (!output.link)
      _impl->openLink(output);
  _impl->reapAndRepublish();
  _impl->hostCaptures();
}

void PhAudioServer::setOutputDevices(
    const std::vector<PhAudioOutputBinding> &bindings) {
  std::lock_guard lock(_impl->control);
  _impl->ensureOpen();
  _impl->refused.clear();
  _impl->bindings = bindings;
  for (Impl::Output &output : _impl->outputs) {
    const std::string &device = _impl->deviceFor(output.name);
    if (output.deviceId == device)
      continue;
    output.deviceId = device;
    _impl->openLink(output);
  }
  _impl->reapAndRepublish();
  _impl->hostCaptures();
}

std::vector<PhAudioOutputInfo> PhAudioServer::outputs() const {
  std::lock_guard lock(_impl->control);
  std::vector<PhAudioOutputInfo> infos;
  PhAudioOutputInfo main;
  main.wanted = _impl->outputDeviceId;
  main.open = _impl->device != nullptr;
  main.device = main.open ? _impl->device->name() : std::string();
  main.channels = _impl->deviceChannels;
  main.inputChannels = _impl->mainDuplex ? _impl->device->inputChannels() : 0;
  infos.push_back(std::move(main));
  for (const Impl::Output &output : _impl->outputs) {
    PhAudioOutputInfo info;
    info.name = output.name;
    info.wanted = output.deviceId;
    info.open = output.link != nullptr;
    if (info.open) {
      info.device = output.link->device()->name();
      info.channels = output.link->channels();
      info.inputChannels = output.duplex ? output.link->inputChannels() : 0;
    }
    infos.push_back(std::move(info));
  }
  return infos;
}

void PhAudioServer::addInputListener(PhAudioCallback *listener,
                                     const std::string &input) {
  std::lock_guard lock(_impl->control);
  if (!listener)
    return;
  _impl->ensureOpen();
  auto found = std::find_if(
      _impl->ears.begin(), _impl->ears.end(),
      [&](const Impl::Ear &ear) { return ear.listener == listener; });
  if (found != _impl->ears.end())
    found->input = input;
  else
    _impl->ears.push_back({listener, input});
  _impl->resolveEars();
}

void PhAudioServer::removeInputListener(PhAudioCallback *listener) {
  std::lock_guard lock(_impl->control);
  std::erase_if(_impl->ears,
                [&](const Impl::Ear &ear) { return ear.listener == listener; });
  _impl->resolveEars();
}

void PhAudioServer::setInputDevices(
    const std::vector<PhAudioInputBinding> &bindings) {
  std::lock_guard lock(_impl->control);
  _impl->ensureOpen();
  _impl->refused.clear();
  _impl->inputBindings = bindings;

  // An output whose device an input is now patched to, or no longer is, is
  // opened the other way round. Not one that was asked and would not: asking
  // again means closing it, and the answer has not changed.
  const auto turns = [&](const std::string &deviceId, bool both, bool oneWay) {
    const bool want = _impl->recordsToo(deviceId);
    return want != both && !(want && oneWay);
  };
  if (_impl->device && _impl->outputIsWanted &&
      turns(_impl->outputDeviceId, _impl->mainDuplex, _impl->mainOneWay)) {
    _impl->device.reset();
    _impl->openOutput();
  }
  bool reopened = false;
  for (Impl::Output &output : _impl->outputs)
    if (output.link && turns(output.deviceId, output.duplex, output.oneWay)) {
      _impl->openLink(output);
      reopened = true;
    }
  if (reopened)
    _impl->reapAndRepublish();
  _impl->resolveEars();
}

PhAudioInputInfo PhAudioServer::getInput(const std::string &input) const {
  std::lock_guard lock(_impl->control);
  PhAudioInputInfo info;
  info.input = input;
  info.wanted = _impl->deviceForInput(input);
  info.listening =
      std::any_of(_impl->ears.begin(), _impl->ears.end(),
                  [&](const Impl::Ear &ear) { return ear.input == input; });
  if (const PhAudioCapture *capture = _impl->findCapture(info.wanted);
      capture && capture->fed()) {
    info.open = true;
    info.device = capture->name;
    info.channels = capture->channels;
    info.duplex = !capture->device;
  }
  return info;
}

std::vector<float>
PhAudioServer::getInputLevels(const std::string &input) const {
  std::lock_guard lock(_impl->control);
  const PhAudioCapture *capture =
      _impl->findCapture(_impl->deviceForInput(input));
  if (!capture || !capture->fed())
    return {};
  return capture->meter.levels(capture->channels);
}

void PhAudioServer::checkDevices() {
  std::unique_lock lock(_impl->control);
  if (!_impl->deferred)
    _impl->checkDevices(lock);
}

bool PhAudioServer::showControlPanel(const std::string &output) {
  std::lock_guard lock(_impl->control);
  std::string deviceId;
  if (output.empty()) {
    if (_impl->device && _impl->outputIsWanted)
      deviceId = _impl->outputDeviceId;
  } else if (const Impl::Output *other = _impl->findOutput(output);
             other && other->link) {
    deviceId = other->deviceId;
  }
  const auto [name, local] = splitDeviceId(deviceId);
  PhAudioBackend *backend = _impl->find(name);
  return backend && backend->showControlPanel(local);
}

int PhAudioServer::outputChannels() const {
  std::lock_guard lock(_impl->control);
  return _impl->deviceChannels;
}

std::vector<float>
PhAudioServer::getOutputLevels(const std::string &output) const {
  std::lock_guard lock(_impl->control);
  if (output.empty())
    return _impl->outputMeter.levels(_impl->deviceChannels);
  const Impl::Output *other = _impl->findOutput(output);
  if (!other || !other->link)
    return {};
  return other->link->meter().levels(other->link->channels());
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

void PhAudioServer::playTestTone(int channel, double seconds,
                                 const std::string &output) {
  std::lock_guard lock(_impl->control);
  _impl->ensureOpen();
  PhAudioOutputLink *link = nullptr;
  int width = _impl->deviceChannels;
  if (!output.empty()) {
    const Impl::Output *other = _impl->findOutput(output);
    if (!other || !other->link)
      return;
    link = other->link.get();
    width = link->channels();
  }
  if (channel < 0 || channel >= width || seconds <= 0.0)
    return;
  // A few seconds at most, whatever was asked: this is for telling speakers
  // apart, and it plays into a room.
  const double bounded = std::min(seconds, 5.0);
  _impl->toneFramesLeft.store(0);
  _impl->toneLink.store(link);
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

double PhAudioServer::mixTime() const {
  const Impl::ClockReading clock = _impl->readClock();
  if (clock.rate <= 0)
    return 0.0;
  const auto now = PhShowClock::now();
  const double elapsed = static_cast<double>(now - clock.blockNs) * 1e-9;
  const double played = std::clamp(elapsed * clock.rate, 0.0,
                                   static_cast<double>(clock.blockFrames));
  return (static_cast<double>(clock.blockStart) + played) / clock.rate;
}

PhMusicalClock &PhAudioServer::music() const { return _impl->music; }

const PhAudioTransport &PhAudioServer::blockMusic() const {
  return _impl->blockMusic;
}

int64_t PhAudioServer::mixFrame() const {
  const Impl::ClockReading clock = _impl->readClock();
  return clock.blockStart + clock.blockFrames;
}

int64_t PhAudioServer::liveFrame() const {
  const Impl::ClockReading clock = _impl->readClock();
  const double elapsed =
      static_cast<double>(PhShowClock::now() - clock.blockNs) * 1e-9;
  return clock.blockStart + clock.blockFrames +
         std::llround(std::clamp(elapsed * std::max(0, clock.rate), 0.0,
                                 static_cast<double>(clock.blockFrames)));
}

bool PhAudioServer::isDeviceOpen() const {
  std::lock_guard lock(_impl->control);
  return _impl->device && _impl->device->isOpen();
}

PhAudioDevice *PhAudioServer::outputDevice() const {
  std::lock_guard lock(_impl->control);
  // Asking for the device is wanting it.
  _impl->ensureOpen();
  return _impl->device.get();
}

bool PhAudioServer::isOpened() const {
  std::lock_guard lock(_impl->control);
  return _impl->running && !_impl->deferred;
}

const PhAudioFormat &PhAudioServer::format() const { return _impl->format; }

void PhAudioServer::setOutputDeviceId(const std::string &deviceId) {
  std::lock_guard lock(_impl->control);
  if (_impl->outputDeviceId == deviceId)
    return;
  _impl->refused.clear();
  _impl->device.reset();
  _impl->outputDeviceId = deviceId;
  // Choosing a device is setting up the sound: it opens now, if it had not.
  if (_impl->deferred)
    _impl->ensureOpen();
  else
    _impl->openOutput();
}

const std::string &PhAudioServer::outputDeviceId() const {
  std::lock_guard lock(_impl->control);
  return _impl->outputDeviceId;
}

void PhAudioServer::setFormat(const PhAudioFormat &format) {
  std::lock_guard lock(_impl->control);
  if (_impl->requested == format)
    return;
  _impl->refused.clear();
  _impl->device.reset();
  _impl->requested = format;
  if (_impl->deferred)
    _impl->ensureOpen();
  else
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

std::vector<PhAudioDeviceInfo> PhAudioServer::outputDevices() const {
  return getDevices(PhAudioDirection::Playback);
}

std::vector<PhAudioDeviceInfo> PhAudioServer::inputDevices() const {
  return getDevices(PhAudioDirection::Capture);
}

std::string PhAudioServer::outputDeviceName() const {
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

  PhType<PhAudioInputInfo>("AudioInputInfo")
      .module("Audio")
      .constructor<>()
      .property("input", &PhAudioInputInfo::input)
      .property("wanted", &PhAudioInputInfo::wanted)
      .property("device", &PhAudioInputInfo::device)
      .property("channels", &PhAudioInputInfo::channels)
      .property("open", &PhAudioInputInfo::open)
      .property("duplex", &PhAudioInputInfo::duplex)
      .property("listening", &PhAudioInputInfo::listening);

  PhType<PhAudioOutputInfo>("AudioOutputInfo")
      .module("Audio")
      .constructor<>()
      .property("name", &PhAudioOutputInfo::name)
      .property("wanted", &PhAudioOutputInfo::wanted)
      .property("device", &PhAudioOutputInfo::device)
      .property("channels", &PhAudioOutputInfo::channels)
      .property("inputChannels", &PhAudioOutputInfo::inputChannels)
      .property("open", &PhAudioOutputInfo::open);

  PhType<PhAudioServer>("AudioServer")
      .module("Audio")
      .base<PhSubsystem>()
      .method("isDeviceOpen", &PhAudioServer::isDeviceOpen)
      .meta(PhMeta::ReadOnly)
      .method("isOpened", &PhAudioServer::isOpened)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Whether the output has been opened: not until something is "
            "first to be heard, so a project that plays nothing holds no "
            "audio device.")
      .method("mixTime", &PhAudioServer::mixTime)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Seconds of sound mixed so far: the clock PhTransport::playAt "
            "counts on.")
      .method("backendNames", &PhAudioServer::backendNames)
      .meta(PhMeta::ReadOnly)
      .method("busNames", &PhAudioServer::busNames)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The mixes a source or an output can name: the master mix, then "
            "the buses AudioMixSettings declares.")
      .method("outputDevices", &PhAudioServer::outputDevices)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Devices sound can be sent to. An entry's id is what "
            "AudioSettings.outputDevice takes; an empty id there follows the "
            "system default.")
      .method("inputDevices", &PhAudioServer::inputDevices)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "Devices sound can be recorded from.")
      .readOnlyProperty("outputDeviceName", &PhAudioServer::outputDeviceName)
      .meta(PhMeta::Description,
            "The device the mix is going to right now. Not necessarily the "
            "one the settings name: a device that is not attached falls back "
            "to the default. Empty when running silent.")
      .readOnlyProperty("outputChannels", &PhAudioServer::outputChannels)
      .meta(PhMeta::Description,
            "How many channels the open output device has -- what a route's "
            "channel counts into. Not the master mix's width, which is "
            "`channels`.")
      .method("outputs", &PhAudioServer::outputs)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Every output as it stands on this machine: the main one first "
            "(its name is empty), then the ones the project declares. Which "
            "device each was told to use, which is open, and how many "
            "channels it has.")
      .method("getOutputLevels", &PhAudioServer::getOutputLevels)
      .params({"output"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Peak level of each channel of an output right now, linear (1 = "
            "full scale). What is actually leaving the machine, after routing. "
            "An empty name is the main output.")
      .method("getInput", &PhAudioServer::getInput)
      .params({"input"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "An input as it stands on this machine: which device it was told "
            "to use, whether that is open and how many channels it has. "
            "`duplex` when that device is also an output and the input "
            "arrives on the output's own stream. An input is named by its "
            "microphone asset's id.")
      .method("getInputLevels", &PhAudioServer::getInputLevels)
      .params({"input"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Peak level of each channel of the device an input is on, linear. "
            "Empty when that device is not open.")
      .method("getBusLevels", &PhAudioServer::getBusLevels)
      .params({"bus"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Peak level of each channel of a bus right now, linear. An empty "
            "name is the master mix.")
      .method("playTestTone", &PhAudioServer::playTestTone)
      .params({"channel", "seconds", "output"})
      .meta(PhMeta::Description,
            "A short quiet tone on one channel (counted from 0) of an output "
            "(empty = the main one), bypassing the mix, to find out which "
            "speaker that channel is. Stops by itself.")
      .method("showControlPanel", &PhAudioServer::showControlPanel)
      .params({"output"})
      .meta(PhMeta::Description,
            "Open the settings window of the driver an output is on (empty = "
            "the main one), where the driver has one -- an ASIO driver's "
            "buffer size and clock are set there. False when there is none.")
      .readOnlyProperty("sampleRate", &PhAudioServer::sampleRate)
      .readOnlyProperty("channels", &PhAudioServer::channels);
}
