#include "PhBrowserPage.hpp"

#include <PhEngine.hpp>
#include <audio/PhAudioQueueSource.hpp>
#include <audio/PhResample.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhSharedMemory.hpp>
#include <os/PhThread.hpp>
#include <serialization/PhArchive.hpp>
#include <video/PhVideoFramePool.hpp>
#include "PhBrowserHost.hpp"
#include "PhBrowserSurface.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace {

// How much sound waits in the mixer: what a busy machine may be late by
// without a gap being heard.
constexpr double kSoundDelay = 0.05;
// Waiting for this long, nothing plays it (no audio device, or it stopped).
constexpr double kSoundTooMuch = 0.4;
// Of what a page says on its console, as much for each time it is loaded: one
// that fails in every frame would fill the log.
constexpr int kConsoleLines = 20;

// macOS lets a name have 31 characters. Random, because one of a program that
// crashed may still be there.
std::string memoryName(const char *kind) {
  static std::random_device random;
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  return std::format("phb-{:08x}{:08x}{}", random(), random(), kind);
}

struct Block {
  std::unique_ptr<PhSharedMemory> memory;

  static std::shared_ptr<Block> make(const char *kind, size_t size) {
    std::string why;
    auto memory = PhSharedMemory::create(memoryName(kind), size, &why);
    if (!memory) {
      PH_LOG_ERROR("PhantomBrowser: no memory for a page: {}", why);
      return nullptr;
    }
    auto block = std::make_shared<Block>();
    block->memory = std::move(memory);
    return block;
  }
};

std::string hostOf(const std::string &url) {
  if (url.starts_with(kPhBrowserSite))
    return "the project's page";
  const auto at = url.find("://");
  if (at == std::string::npos)
    return "the page";
  const auto from = at + 3;
  return url.substr(from, url.find_first_of("/?#", from) - from);
}

} // namespace

// A pixel as a whole number, its alpha at the top: every machine this builds
// for is little endian. Loops over these are ones a compiler does several
// pixels of at once.
static uint32_t pixelAt(const uint8_t *from, size_t i) {
  uint32_t pixel;
  std::memcpy(&pixel, from + i * 4, 4);
  return pixel;
}
static void setPixel(uint8_t *to, size_t i, uint32_t pixel) {
  std::memcpy(to + i * 4, &pixel, 4);
}

static void coveredPixels(const uint8_t *__restrict from,
                          uint8_t *__restrict to, size_t pixels) {
  for (size_t i = 0; i < pixels; ++i) {
    const uint32_t pixel = pixelAt(from, i);
    setPixel(to, i,
             0xff000000u | (pixel & 0xff00u) | ((pixel >> 16) & 0xffu) |
                 ((pixel & 0xffu) << 16));
  }
}

static void glassPixels(const uint8_t *__restrict from, uint8_t *__restrict to,
                        size_t pixels) {
  for (size_t i = 0; i < pixels; ++i) {
    const uint32_t pixel = pixelAt(from, i);
    const auto alpha = static_cast<float>(static_cast<int>(pixel >> 24));
    const float inverse = 255.0f / (alpha > 1.0f ? alpha : 1.0f);
    const auto straight = [inverse](uint32_t value) {
      const float whole =
          static_cast<float>(static_cast<int>(value & 0xffu)) * inverse;
      return static_cast<uint32_t>(
          static_cast<int>((whole < 255.0f ? whole : 255.0f) + 0.5f));
    };
    setPixel(to, i,
             (pixel & 0xff000000u) | straight(pixel >> 16) |
                 (straight(pixel >> 8) << 8) | (straight(pixel) << 16));
  }
}

void phBrowserPixels(const uint8_t *from, uint8_t *to, size_t pixels,
                     bool opaque) {
  if (opaque) {
    coveredPixels(from, to, pixels);
    return;
  }
  // Most of a page is either covered or not there at all.
  constexpr size_t kBlock = 128;
  for (size_t done = 0; done < pixels; done += kBlock) {
    const size_t count = std::min(kBlock, pixels - done);
    const uint8_t *in = from + done * 4;
    uint8_t *out = to + done * 4;
    uint32_t all = ~0u;
    uint32_t any = 0;
    for (size_t i = 0; i < count; ++i) {
      all &= pixelAt(in, i);
      any |= pixelAt(in, i);
    }
    if (all >> 24 == 255)
      coveredPixels(in, out, count);
    else if (any == 0)
      std::memset(out, 0, count * 4);
    else
      glassPixels(in, out, count);
  }
}

struct PhBrowserPage::Impl {
  explicit Impl(PhBrowserPage *owner) : owner(owner) {}

  PhBrowserPage *owner;

  // ── What is wanted, and what the browser program has been told ─────────
  mutable std::mutex mutex;
  std::condition_variable_any changed;
  Settings wanted;
  Settings told;
  // The page is open there and draws into the block it was last given. Until
  // then it is told nothing: one block after another would be made for every
  // step of a size being dragged, and a command might come before the page.
  bool attached = false;
  int generation = 0;
  std::shared_ptr<Block> picture;
  std::shared_ptr<Block> sound;
  bool reloadWanted = false;
  bool frameWaits = false;
  bool soundWaits = false;
  bool opened = false;
  int consoleLines = 0;
  std::jthread worker;

  struct Run {
    PhArchive command;
    std::promise<PhBrowserAnswer> answer;
    bool sent = false;
  };
  std::map<int, Run> runs; // not answered yet, by their numbers
  int nextRun = 1;
  bool runsWait = false; // some are not sent
  Typing typing;
  std::map<std::string, std::string> kept; // the newest of each name
  std::set<std::string> keptWait;          // those that are not sent
  std::deque<PhArchive> once;              // told once, not sent yet
  std::vector<PhArchive> moves;
  bool homeWanted = false;

  // Those the browser had are lost with the page they ran in. With the lock
  // held.
  void loseRuns(const char *why) {
    std::erase_if(runs, [&](auto &each) {
      if (!each.second.sent)
        return false;
      each.second.answer.set_value({false, why});
      return true;
    });
    runsWait = !runs.empty();
  }

  // ── What came ──────────────────────────────────────────────────────────
  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  uint64_t frames = 0;
  PhVideoFramePool pool;

  std::mutex listenerMutex;
  Listener listener;
  State state;

  // ── Sound ──────────────────────────────────────────────────────────────
  std::mutex soundMutex;
  std::string ownBus;
  std::string askedBus;
  std::unique_ptr<PhAudioQueueSource> queue;
  // The worker's.
  std::unique_ptr<PhStereoResampler> resampler;
  std::vector<float> taken;
  std::vector<float> resampled;
  double waiting = 0.0; // frames in the queue, smoothed

  static PhAudioServer *mixer() {
    return PhEngine::instance().findSubsystem<PhAudioServer>();
  }

  void say(const std::function<void(State &)> &change) {
    std::lock_guard lock(listenerMutex);
    change(state);
    if (listener.state)
      listener.state(state);
  }
  void say(PhDiagnostic status) {
    say([&](State &s) { s.status = std::move(status); });
  }

  // A block of the wanted size, and what the browser has to know to draw into
  // it. With the lock held. False without memory.
  bool newPicture(PhArchive &command) {
    auto block = Block::make(
        "p", PhBrowserPicture::bytesFor(wanted.width, wanted.height));
    if (!block)
      return false;
    PhBrowserPicture::make(block->memory->data(), wanted.width, wanted.height);
    picture = std::move(block);
    attached = false;
    frameWaits = false;
    command["picture"] = picture->memory->name();
    command["generation"] = ++generation;
    command["scale"] = static_cast<double>(wanted.scale);
    told.width = wanted.width;
    told.height = wanted.height;
    told.scale = wanted.scale;
    return true;
  }

  void address(PhArchive &command) {
    command["url"] = wanted.address.url;
    command["root"] = PhFilePath::toUtf8(wanted.address.root);
    told.address = wanted.address;
    consoleLines = 0;
  }

  static int wholeRate(float rate) {
    return std::clamp(static_cast<int>(std::lround(rate)), 1, 240);
  }

  // With the lock held; empty without memory.
  PhArchive opening() {
    PhArchive command = PhArchive::object({{"do", "open"}});
    if (!newPicture(command))
      return PhArchive::object();
    // Its writer is gone, or was never there.
    PhBrowserSound::make(sound->memory->data());
    command["sound"] = sound->memory->name();
    const auto *server = mixer();
    command["soundRate"] = server ? server->sampleRate() : 48000;
    command["rate"] = wholeRate(wanted.rate);
    command["transparent"] = wanted.transparent;
    told.rate = wanted.rate;
    told.transparent = wanted.transparent;
    address(command);
    reloadWanted = homeWanted = false;
    moves.clear();
    for (const auto &[name, value] : kept)
      keptWait.insert(name);
    loseRuns("The page was closed before it was done.");
    typing = {};
    return command;
  }

  // Tells the browser what is not yet as wanted. With the lock held; what is
  // to be sent goes out after it.
  void collectCommands(std::vector<PhArchive> &commands) {
    if (!attached)
      return;
    if (wanted.transparent != told.transparent) {
      // Only when it is made can a page be transparent.
      auto command = opening();
      if (command.empty())
        return;
      commands.push_back(PhArchive::object({{"do", "close"}}));
      commands.push_back(std::move(command));
      return;
    }
    if (wanted.rate != told.rate) {
      told.rate = wanted.rate;
      commands.push_back(PhArchive::object(
          {{"do", "rate"}, {"rate", wholeRate(wanted.rate)}}));
    }
    for (auto &move : std::exchange(moves, {}))
      commands.push_back(std::move(move));
    if (std::exchange(homeWanted, false) ||
        wanted.address.url != told.address.url ||
        wanted.address.root != told.address.root) {
      PhArchive command = PhArchive::object({{"do", "load"}});
      address(command);
      commands.push_back(std::move(command));
      reloadWanted = false;
    }
    if (reloadWanted) {
      reloadWanted = false;
      consoleLines = 0;
      commands.push_back(PhArchive::object({{"do", "reload"}}));
    }
    if (wanted.width != told.width || wanted.height != told.height ||
        wanted.scale != told.scale) {
      PhArchive command = PhArchive::object({{"do", "size"}});
      if (newPicture(command))
        commands.push_back(std::move(command));
    }
    // After the address: they are for the page that was asked for before them.
    for (const auto &name : std::exchange(keptWait, {}))
      commands.push_back(saying(name, kept[name], true));
    for (auto &each : std::exchange(once, {}))
      commands.push_back(std::move(each));
    if (std::exchange(runsWait, false))
      for (auto &[id, run] : runs)
        if (!std::exchange(run.sent, true))
          commands.push_back(run.command);
  }

  static PhArchive saying(const std::string &name, const std::string &json,
                          bool keep) {
    return PhArchive::object(
        {{"do", "say"}, {"name", name}, {"value", json}, {"keep", keep}});
  }

  void takeFrame(Block &block, bool opaque) {
    auto *shared =
        PhBrowserPicture::in(block.memory->data(), block.memory->size());
    const uint8_t *pixels = shared ? shared->take() : nullptr;
    if (!pixels)
      return;
    PhVideoFrame frame =
        pool.acquire(shared->width, shared->height, PhPixelFormat::RGBA8);
    if (!frame.isValid())
      return;
    // Not yet shared with anyone.
    phBrowserPixels(pixels, const_cast<uint8_t *>(frame.planeData[0]),
                    static_cast<size_t>(shared->width) * shared->height,
                    opaque);
    frame.captureTimeNs = PhHostClock::now();
    std::lock_guard lock(frameMutex);
    frame.sequence = ++frames;
    latest = std::move(frame);
  }

  void takeSound(Block &block) {
    auto *shared =
        PhBrowserSound::in(block.memory->data(), block.memory->size());
    const auto *server = mixer();
    if (!shared || !server)
      return;
    const int mixRate = server->sampleRate();
    if (!resampler || resampler->toRate() != mixRate)
      resampler = std::make_unique<PhStereoResampler>(mixRate);
    const int rate = shared->sampleRate;
    taken.resize(1024 * PhBrowserSound::kChannels);
    for (int got; (got = shared->take(taken.data(), 1024)) > 0;) {
      if (rate <= 0 || mixRate <= 0)
        continue;
      size_t count = resampler->push(
          taken.data(), got, PhBrowserSound::kChannels, rate, resampled);
      std::lock_guard lock(soundMutex);
      if (!queue || count == 0)
        continue;
      const double target = kSoundDelay * mixRate;
      size_t queued = queue->queuedFrames();
      if (static_cast<double>(queued) > kSoundTooMuch * mixRate) {
        queue->clear();
        queued = 0;
      }
      if (queued == 0) {
        // The first, or it ran dry.
        const std::vector<float> silence(
            static_cast<size_t>(target) * PhBrowserSound::kChannels, 0.0f);
        queue->write(silence.data(), static_cast<size_t>(target));
        waiting = target;
      } else {
        waiting += (static_cast<double>(queued) - waiting) * 0.02;
      }
      // The browser counts time by the machine's clock and the audio device by
      // its own, so one is always a little ahead: a frame more or less in a
      // block, now and then, is not heard, where a gap once an hour would be.
      const double off = waiting - target;
      if (std::abs(off) > target / 4 && count > 64) {
        stretch(resampled, count, off > 0 ? count - 1 : count + 1);
        waiting += off > 0 ? -1 : 1;
      }
      queue->write(resampled.data(), count);
    }
  }

  // `count` frames made into `wanted`, by drawing them out or together.
  static void stretch(std::vector<float> &samples, size_t &count,
                      size_t wantedCount) {
    std::vector<float> out(wantedCount * PhBrowserSound::kChannels);
    const double step =
        static_cast<double>(count - 1) / static_cast<double>(wantedCount - 1);
    for (size_t i = 0; i < wantedCount; ++i) {
      const double at = static_cast<double>(i) * step;
      const size_t before = std::min(static_cast<size_t>(at), count - 2);
      const auto part = static_cast<float>(at - static_cast<double>(before));
      for (size_t c = 0; c < PhBrowserSound::kChannels; ++c) {
        const float a = samples[before * PhBrowserSound::kChannels + c];
        const float b = samples[(before + 1) * PhBrowserSound::kChannels + c];
        out[i * PhBrowserSound::kChannels + c] = a + (b - a) * part;
      }
    }
    samples = std::move(out);
    count = wantedCount;
  }

  void work(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhBrowserPage");
    std::vector<PhArchive> commands;
    while (true) {
      std::shared_ptr<Block> frameBlock;
      std::shared_ptr<Block> soundBlock;
      bool opaque = true;
      commands.clear();
      {
        std::unique_lock lock(mutex);
        const auto due = [this] {
          return frameWaits || soundWaits || (attached && differs());
        };
        if (!changed.wait(lock, stop, due))
          return;
        // Of the block it was drawn into, before another takes its place.
        if (std::exchange(frameWaits, false))
          frameBlock = picture;
        if (std::exchange(soundWaits, false))
          soundBlock = sound;
        opaque = !told.transparent;
        collectCommands(commands);
      }
      for (auto &command : commands)
        PhBrowserHost::instance().tell(owner, std::move(command));
      // The sound first: it is late sooner.
      if (soundBlock)
        takeSound(*soundBlock);
      if (frameBlock)
        takeFrame(*frameBlock, opaque);
    }
  }

  bool differs() const {
    return reloadWanted || homeWanted || runsWait || !keptWait.empty() ||
           !once.empty() || !moves.empty() ||
           wanted.transparent != told.transparent || wanted.rate != told.rate ||
           wanted.width != told.width || wanted.height != told.height ||
           wanted.scale != told.scale ||
           wanted.address.url != told.address.url ||
           wanted.address.root != told.address.root;
  }

  void move(const char *where) {
    {
      std::lock_guard lock(mutex);
      if (!attached)
        return; // there is nowhere it has been
      moves.push_back(PhArchive::object({{"do", where}}));
    }
    changed.notify_all();
  }

  // What to say of the address before anything of it has come.
  PhDiagnostic beginning() const {
    if (!wanted.address.why.empty())
      return PhDiagnostic::error(wanted.address.why);
    if (wanted.address.url.empty())
      return PhDiagnostic::info(
          "Give it an address, or an HTML file of the project.");
    return PhDiagnostic::info("Loading " + hostOf(wanted.address.url) + ".");
  }

  void route() {
    std::lock_guard lock(soundMutex);
    if (auto *server = mixer(); server && queue)
      server->addSource(queue.get(), ownBus.empty() ? askedBus : ownBus);
  }
};

PhBrowserPage::PhBrowserPage(Settings settings, Listener listener)
    : _impl(std::make_unique<Impl>(this)) {
  _impl->wanted = std::move(settings);
  _impl->listener = std::move(listener);
}

PhBrowserPage::~PhBrowserPage() { close(); }

void PhBrowserPage::setSettings(const Settings &settings) {
  bool another = false;
  PhDiagnostic beginning;
  {
    std::lock_guard lock(_impl->mutex);
    another = settings.address.url != _impl->wanted.address.url ||
              settings.address.why != _impl->wanted.address.why;
    _impl->wanted = settings;
    beginning = _impl->beginning();
  }
  _impl->changed.notify_all();
  if (another)
    _impl->say(std::move(beginning));
}

void PhBrowserPage::reload() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->reloadWanted = true;
  }
  _impl->changed.notify_all();
}

void PhBrowserPage::stopTelling() {
  std::lock_guard lock(_impl->listenerMutex);
  _impl->listener = {};
}

std::future<PhBrowserAnswer> PhBrowserPage::run(const std::string &code,
                                                const std::string &json) {
  // More than this has been asked for by mistake: every step, of a page that
  // does not answer.
  constexpr size_t kMost = 256;
  std::promise<PhBrowserAnswer> answer;
  auto future = answer.get_future();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->wanted.address.url.empty()) {
      answer.set_value({false, _impl->wanted.address.why.empty()
                                   ? "There is no page: give it an address."
                                   : _impl->wanted.address.why});
      return future;
    }
    if (_impl->runs.size() >= kMost) {
      answer.set_value({false, "The page has not done what it was asked "
                               "before; it is asked no more."});
      return future;
    }
    const int id = _impl->nextRun++;
    _impl->runs[id] = {
        PhArchive::object(
            {{"do", "run"}, {"id", id}, {"code", code}, {"value", json}}),
        std::move(answer)};
    _impl->runsWait = true;
  }
  _impl->changed.notify_all();
  return future;
}

void PhBrowserPage::send(const std::string &name, const std::string &json,
                         bool keep) {
  // Nobody has been there to hear them for a while: the newest are what counts.
  constexpr size_t kMost = 256;
  // As much as a page may send (PhHelperScripts).
  constexpr size_t kLargest = 16u << 20;
  if (json.size() > kLargest) {
    PH_LOG_WARN("A web page was not sent \"{}\": it is too large.", name);
    return;
  }
  {
    std::lock_guard lock(_impl->mutex);
    if (keep) {
      _impl->kept[name] = json;
      _impl->keptWait.insert(name);
    } else {
      // What is told once is not kept for a page that is yet to be chosen.
      if (_impl->wanted.address.url.empty())
        return;
      if (_impl->once.size() >= kMost)
        _impl->once.pop_front();
      _impl->once.push_back(Impl::saying(name, json, false));
    }
  }
  _impl->changed.notify_all();
}

void PhBrowserPage::goBack() { _impl->move("back"); }
void PhBrowserPage::goForward() { _impl->move("forward"); }
void PhBrowserPage::goHome() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->homeWanted = true;
  }
  _impl->changed.notify_all();
}

void PhBrowserPage::input(PhArchive command) {
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->attached)
      return;
  }
  PhBrowserHost::instance().tell(this, std::move(command));
}

PhBrowserPage::Typing PhBrowserPage::typing() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->typing;
}

PhBrowserPage::State PhBrowserPage::state() const {
  std::lock_guard lock(_impl->listenerMutex);
  return _impl->state;
}

void PhBrowserPage::setSound(const std::string &bus, float volume, bool mute) {
  {
    std::lock_guard lock(_impl->soundMutex);
    _impl->ownBus = bus;
    if (!_impl->queue)
      _impl->queue = std::make_unique<PhAudioQueueSource>(
          PhBrowserSound::kChannels, 96000);
    _impl->queue->setGain(mute ? 0.0f : std::max(0.0f, volume));
  }
  if (isOpen())
    _impl->route();
}

void PhBrowserPage::setAudioBus(const std::string &bus) {
  {
    std::lock_guard lock(_impl->soundMutex);
    if (_impl->askedBus == bus)
      return;
    _impl->askedBus = bus;
  }
  if (isOpen())
    _impl->route();
}

bool PhBrowserPage::open() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->opened)
      return true;
    if (!_impl->sound)
      _impl->sound = Block::make("s", sizeof(PhBrowserSound));
    if (!_impl->sound) {
      _impl->say(PhDiagnostic::error("There is no memory for the page."));
      return false;
    }
    _impl->opened = true;
    _impl->worker =
        std::jthread([this](std::stop_token stop) { _impl->work(stop); });
  }
  _impl->route();
  PhBrowserHost::instance().add(shared_from_this());
  return true;
}

void PhBrowserPage::close() {
  std::jthread worker;
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->opened)
      return;
    _impl->opened = false;
    _impl->attached = false;
    worker = std::move(_impl->worker);
  }
  PhBrowserHost::instance().remove(this);
  worker.request_stop();
  worker.join();
  {
    // Whoever waits hears that there will be no answer.
    std::lock_guard lock(_impl->mutex);
    _impl->runs.clear();
    _impl->runsWait = false;
    _impl->typing = {};
    // Nor is what has happened news to the page that is next.
    _impl->once.clear();
  }
  std::unique_ptr<PhAudioQueueSource> queue;
  {
    std::lock_guard lock(_impl->soundMutex);
    queue = std::move(_impl->queue);
  }
  if (auto *server = Impl::mixer(); server && queue)
    server->removeSource(queue.get());
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
}

bool PhBrowserPage::isOpen() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->opened;
}

uint64_t PhBrowserPage::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frames;
}

PhVideoFrame PhBrowserPage::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

PhArchive PhBrowserPage::opening(int id) {
  PhArchive command;
  PhDiagnostic beginning;
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->opened)
      return PhArchive::object();
    command = _impl->opening();
    beginning = command.empty()
                    ? PhDiagnostic::error("There is no memory for the page.")
                    : _impl->beginning();
  }
  _impl->say(std::move(beginning));
  if (!command.empty())
    command["page"] = id;
  return command;
}

void PhBrowserPage::waitFor(const PhDiagnostic &why) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->attached = false;
    _impl->loseRuns("The browser ended before it was done.");
    _impl->typing = {};
  }
  _impl->say(why);
}

void PhBrowserPage::hear(const PhArchive &event) {
  const std::string what = event.value("event", "");
  if (what == "frame" || what == "attached") {
    std::lock_guard lock(_impl->mutex);
    // Of a size it no longer has, or of the page before this one.
    if (event["generation"].asInt() != _impl->generation)
      return;
    (what == "frame" ? _impl->frameWaits : _impl->attached) = true;
    _impl->changed.notify_all();
  } else if (what == "sound") {
    std::lock_guard lock(_impl->mutex);
    _impl->soundWaits = true;
    _impl->changed.notify_all();
  } else if (what == "ran") {
    std::lock_guard lock(_impl->mutex);
    if (auto run = _impl->runs.extract(static_cast<int>(event["id"].asInt())))
      run.mapped().answer.set_value(
          {event["ok"].asBool(), event.value("text", "")});
  } else if (what == "message") {
    std::lock_guard lock(_impl->listenerMutex);
    if (_impl->listener.message)
      _impl->listener.message(
          {event.value("name", ""), event.value("value", "")});
  } else if (what == "field") {
    std::lock_guard lock(_impl->mutex);
    _impl->typing.wanted = event["on"].asBool();
    _impl->typing.caret = {0.0f, 0.0f, 0.0f, 0.0f};
  } else if (what == "caret") {
    const auto number = [&](const char *name) {
      return static_cast<float>(event[name].asInt());
    };
    std::lock_guard lock(_impl->mutex);
    _impl->typing.caret = {number("x"), number("y"), number("width"),
                           number("height")};
  } else if (what == "selected") {
    std::lock_guard lock(_impl->mutex);
    _impl->typing.selected = event.value("text", "");
  } else if (what == "loading") {
    _impl->say([&](State &s) { s.loading = event["loading"].asBool(); });
  } else if (what == "title") {
    _impl->say([&](State &s) { s.title = event.value("title", ""); });
  } else if (what == "address") {
    std::string url = event.value("url", "");
    if (url == "about:blank")
      url.clear();
    _impl->say([&](State &s) { s.address = url; });
  } else if (what == "loaded") {
    const auto status = event["status"].asInt();
    _impl->say([&](State &s) {
      const std::string host = hostOf(s.address);
      s.status = status >= 400
                     ? PhDiagnostic::warning(
                           s.address.starts_with(kPhBrowserSite)
                               ? "The page's file is not there."
                               : std::format("{} answered {}.", host, status),
                           {"reload"})
                     : PhDiagnostic::ok("Showing " + host + ".");
    });
  } else if (what == "failed") {
    _impl->say(PhDiagnostic::error(
        std::format("{} could not be loaded ({}). It is tried again.",
                    hostOf(event.value("url", "")), event.value("why", "")),
        {"reload"}));
  } else if (what == "crashed") {
    _impl->say(PhDiagnostic::warning(
        "The page ended unexpectedly. It is loaded again.", {"reload"}));
  } else if (what == "error") {
    _impl->say(PhDiagnostic::error(event.value("why", "")));
  } else if (what == "console") {
    std::string source;
    {
      std::lock_guard lock(_impl->mutex);
      if (_impl->consoleLines >= kConsoleLines)
        return;
      if (++_impl->consoleLines == kConsoleLines)
        source = " (no more of this page is shown until it is loaded again)";
    }
    source = std::format("{}:{}{}", event.value("source", ""),
                         event["line"].asInt(), source);
    if (event["error"].asBool())
      PH_LOG_ERROR("Web page: {} -- {}", event.value("text", ""), source);
    else
      PH_LOG_WARN("Web page: {} -- {}", event.value("text", ""), source);
  }
}
