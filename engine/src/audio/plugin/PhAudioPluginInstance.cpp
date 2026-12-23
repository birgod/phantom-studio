#include "audio/plugin/PhAudioPluginInstance.hpp"

#include "audio/plugin/PhAudioPluginWindow.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;

// The knobs there are, where each is, and which were turned since the plugin
// last heard. Turned by any thread and read by the audio thread, one number at
// a time.
struct Knobs {
  std::vector<PhAudioPluginParameter> list;
  std::map<std::string, size_t, std::less<>> names;
  std::unordered_map<uint32_t, size_t> ids;
  std::unique_ptr<std::atomic<double>[]> now;
  std::unique_ptr<std::atomic<uint64_t>[]> turned; // a bit each
  size_t words = 0;

  explicit Knobs(std::vector<PhAudioPluginParameter> parameters)
      : list(std::move(parameters)) {
    for (size_t i = 0; i < list.size(); ++i) {
      PhAudioPluginParameter &each = list[i];
      if (each.name.empty())
        each.name = std::format("Parameter {}", each.id);
      const std::string base = each.name;
      for (int n = 2; names.contains(each.name); ++n)
        each.name = std::format("{} {}", base, n);
      names.emplace(each.name, i);
      ids.emplace(each.id, i);
    }
    now = std::make_unique<std::atomic<double>[]>(list.size());
    words = (list.size() + 63) / 64;
    turned = std::make_unique<std::atomic<uint64_t>[]>(words);
  }

  void turn(size_t index, double value) {
    now[index].store(value, std::memory_order_relaxed);
    turned[index / 64].fetch_or(uint64_t{1} << (index % 64),
                                std::memory_order_release);
  }

  // Up to as many as there is room for; the rest is for the next time.
  size_t take(std::span<PhAudioPluginChange> into) {
    size_t count = 0;
    for (size_t w = 0; w < words && count < into.size(); ++w) {
      if (turned[w].load(std::memory_order_relaxed) == 0)
        continue;
      uint64_t bits = turned[w].exchange(0, std::memory_order_acquire);
      while (bits != 0 && count < into.size()) {
        const size_t index =
            w * 64 + static_cast<size_t>(std::countr_zero(bits));
        bits &= bits - 1;
        into[count++] = {list[index].id,
                         now[index].load(std::memory_order_relaxed)};
      }
      if (bits != 0)
        turned[w].fetch_or(bits, std::memory_order_release);
    }
    return count;
  }
};

// What the plugin turned itself, on its way from the audio thread. When nobody
// empties it, the oldest news are the ones that count least: they are left out
// and all is read anew.
class Moves final : public PhAudioPluginReports {
private:
  static constexpr uint32_t kRoom = 1024;
  std::array<PhAudioPluginChange, kRoom> _moves;
  std::atomic<uint32_t> _written{0};
  std::atomic<uint32_t> _read{0};
  std::atomic<bool> _lost{false};

public:
  void moved(uint32_t id, double value) override {
    const uint32_t at = _written.load(std::memory_order_relaxed);
    if (at - _read.load(std::memory_order_acquire) >= kRoom) {
      _lost.store(true, std::memory_order_relaxed);
      return;
    }
    _moves[at % kRoom] = {id, value};
    _written.store(at + 1, std::memory_order_release);
  }
  std::optional<PhAudioPluginChange> take() {
    const uint32_t at = _read.load(std::memory_order_relaxed);
    if (at == _written.load(std::memory_order_acquire))
      return std::nullopt;
    const PhAudioPluginChange move = _moves[at % kRoom];
    _read.store(at + 1, std::memory_order_release);
    return move;
  }
  bool lost() { return _lost.exchange(false, std::memory_order_relaxed); }
};

// Each called something that no other is, nor any of `names`.
void name(std::vector<PhAudioPluginBus> &buses, std::set<std::string> names,
          std::string_view kind, int before) {
  int number = before;
  for (PhAudioPluginBus &each : buses) {
    ++number;
    const std::string base =
        each.name.empty() ? std::format("{} {}", kind, number) : each.name;
    each.name = base;
    for (int n = 2; !names.insert(each.name).second; ++n)
      each.name = std::format("{} {}", base, n);
  }
}

// As the plugin has it, with names that can be those of a node's pins: beside
// its own, and beside the knobs that may have one.
PhAudioPluginShape namedShape(PhAudioPluginShape shape, const Knobs &knobs) {
  name(shape.further, {"out", "played"}, "Output", 1);
  std::set<std::string> taken{"in", "sidechain", "notes"};
  if (!shape.furtherInputs.empty())
    for (const PhAudioPluginParameter &each : knobs.list)
      taken.insert(each.name);
  name(shape.furtherInputs, std::move(taken), "Input", 2);
  return shape;
}

constexpr int kLongestLatency = 10; // seconds
// So long the voices stay though nobody plays them: a graph that is being
// worked on may ask for them again at once.
constexpr auto kVoicesStay = std::chrono::seconds(2);
// So long after the plugin last had another state the voices are given it.
constexpr auto kStateRests = std::chrono::milliseconds(500);

uint64_t packed(const PhAudioPluginSetup &setup) {
  return static_cast<uint64_t>(setup.sampleRate) << 32 |
         static_cast<uint32_t>(setup.blockSize);
}

} // namespace

struct PhAudioPluginInstance::Impl {
  PhAudioPluginInfo info;
  std::unique_ptr<PhAudioPlugin> plugin; // main thread; the audio thread
                                         // with `gate`
  std::atomic<bool> gone{true};
  std::atomic<int> latency{0};

  // Held by the audio thread while the plugin processes, and by the main thread
  // to start, stop and close it. The audio thread never waits for it.
  std::mutex gate;
  bool started = false;
  PhAudioPluginSetup setup;
  std::atomic<uint64_t> wanted{0};
  uint64_t refused = 0; // main thread: what it would not start with
  std::atomic<uint32_t> processed{0}; // blocks

  // Whoever plays it, and up to which frame of the mix it did.
  const void *player = nullptr;
  int64_t playedTo = 0;
  std::array<PhAudioPluginChange, 256> changes;

  using Voices = std::vector<std::shared_ptr<PhAudioPluginInstance>>;
  std::vector<std::weak_ptr<const int>> needs; // `mutex`
  Voices voices;                               // `mutex`; those beside this one
  Voices coming; // main thread, until all are there
  std::atomic<int> voicesNeeded{1};
  std::atomic<bool> isShort{false};
  Clock::time_point neededAt{}; // `mutex`; so many of them
  bool stateMoved = false;      // main thread; the voices are to hear of it
  Clock::time_point stateMovedAt{};

  // This, and the two below; those are written with `gate` too.
  mutable std::mutex mutex;
  std::shared_ptr<Knobs> knobs =
      std::make_shared<Knobs>(std::vector<PhAudioPluginParameter>{});
  PhAudioPluginShape shape;

  Moves moves;
  std::unique_ptr<PhAudioPluginWindow> window;
  PhSignal<PhAudioPluginNews> news;
  PhAudioPluginNews next;         // main thread
  std::atomic<bool> keeps{false}; // a value that is to be saved was set
  std::atomic<bool> turned{false};
  bool listChanged = false;
  bool restart = false;
  uint32_t processedBefore = 0;
  Clock::time_point heardOf{}; // when it was last seen to process

  std::shared_ptr<Knobs> held() const {
    std::lock_guard lock(mutex);
    return knobs;
  }

  Voices heldVoices() const {
    std::lock_guard lock(mutex);
    return voices;
  }
  void tellVoices(size_t index, double value) const {
    for (const auto &voice : heldVoices())
      voice->setValue(index, value, false);
  }
  void moveState() {
    stateMoved = true;
    stateMovedAt = Clock::now();
  }

  // Every value as the plugin has it now.
  void readValues() {
    const auto now = held();
    for (size_t i = 0; i < now->list.size(); ++i)
      now->now[i].store(plugin->value(now->list[i].id),
                        std::memory_order_relaxed);
    next.values = true;
  }

  void readParameters() {
    auto fresh = std::make_shared<Knobs>(plugin->parameters());
    {
      std::scoped_lock lock(gate, mutex);
      const auto same = [](const PhAudioPluginParameter &a,
                           const PhAudioPluginParameter &b) {
        return a.id == b.id && a.name == b.name && a.least == b.least &&
               a.most == b.most && a.readOnly == b.readOnly;
      };
      if (!std::ranges::equal(fresh->list, knobs->list, same)) {
        knobs = std::move(fresh);
        next.parameters = true;
      }
    }
    {
      std::lock_guard lock(gate);
      readShape();
    }
    readValues();
  }

  // With the gate held.
  void readShape() {
    std::lock_guard lock(mutex);
    PhAudioPluginShape now = namedShape(plugin->shape(), *knobs);
    if (shape != now)
      next.running = true;
    shape = std::move(now);
  }
  // With the gate held.
  void start(const PhAudioPluginSetup &with) {
    if (started)
      plugin->stop();
    setup = with;
    started = plugin->start(with);
    readShape();
    // Everything beside it is held back by as much: one that says something
    // absurd is not believed.
    latency.store(started ? std::clamp(plugin->latency(), 0,
                                       kLongestLatency * with.sampleRate)
                          : 0);
    next.running = true;
  }
};

PhAudioPluginInstance::PhAudioPluginInstance(PhAudioPluginInfo info)
    : _impl(std::make_unique<Impl>()) {
  _impl->info = std::move(info);
}

PhAudioPluginInstance::~PhAudioPluginInstance() { close(); }

// ── Any thread ───────────────────────────────────────────────────────────────

const PhAudioPluginInfo &PhAudioPluginInstance::info() const {
  return _impl->info;
}

PhAudioPluginShape PhAudioPluginInstance::shape() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->shape;
}

std::shared_ptr<const std::vector<PhAudioPluginParameter>>
PhAudioPluginInstance::parameters() const {
  auto knobs = _impl->held();
  const auto *list = &knobs->list;
  return {std::move(knobs), list};
}

std::optional<size_t> PhAudioPluginInstance::find(std::string_view name) const {
  const auto knobs = _impl->held();
  const auto found = knobs->names.find(name);
  return found != knobs->names.end() ? std::optional(found->second)
                                     : std::nullopt;
}

double PhAudioPluginInstance::value(size_t index) const {
  const auto knobs = _impl->held();
  return index < knobs->list.size()
             ? knobs->now[index].load(std::memory_order_relaxed)
             : 0.0;
}

void PhAudioPluginInstance::setValue(size_t index, double value, bool keeps) {
  const auto knobs = _impl->held();
  if (index >= knobs->list.size() || !std::isfinite(value))
    return;
  const PhAudioPluginParameter &parameter = knobs->list[index];
  if (parameter.readOnly)
    return;
  value = std::clamp(value, parameter.least,
                     std::max(parameter.least, parameter.most));
  if (parameter.steps > 0) {
    const double step = (parameter.most - parameter.least) / parameter.steps;
    if (step > 0.0)
      value =
          parameter.least + std::round((value - parameter.least) / step) * step;
  }
  if (knobs->now[index].load(std::memory_order_relaxed) == value)
    return;
  knobs->turn(index, value);
  _impl->turned.store(true, std::memory_order_relaxed);
  _impl->tellVoices(index, value);
  if (keeps)
    _impl->keeps.store(true, std::memory_order_relaxed);
}

int PhAudioPluginInstance::latency() const { return _impl->latency.load(); }
bool PhAudioPluginInstance::isGone() const { return _impl->gone.load(); }

void PhAudioPluginInstance::want(const PhAudioPluginSetup &setup) {
  _impl->wanted.store(packed(setup), std::memory_order_relaxed);
}

std::shared_ptr<const int> PhAudioPluginInstance::needVoices(int count) {
  count = std::clamp(count, 1, kMostVoices);
  auto need = std::make_shared<const int>(count);
  std::lock_guard lock(_impl->mutex);
  _impl->needs.push_back(need);
  _impl->neededAt = Clock::now();
  _impl->voicesNeeded.store(std::max(count, _impl->voicesNeeded.load()));
  return need;
}

int PhAudioPluginInstance::voices() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->voices.size()) + 1;
}

std::shared_ptr<PhAudioPluginInstance>
PhAudioPluginInstance::voice(int index) const {
  std::lock_guard lock(_impl->mutex);
  return index >= 1 && index <= static_cast<int>(_impl->voices.size())
             ? _impl->voices[static_cast<size_t>(index - 1)]
             : nullptr;
}

bool PhAudioPluginInstance::isShortOfVoices() const { return _impl->isShort; }

// ── Main thread ──────────────────────────────────────────────────────────────

bool PhAudioPluginInstance::open(PhAudioPluginFormat &format,
                                 std::string &why) {
  close();
  auto plugin = format.open(_impl->info, *this, why);
  if (!plugin)
    return false;
  {
    std::lock_guard lock(_impl->gate);
    _impl->plugin = std::move(plugin);
  }
  _impl->gone.store(false);
  _impl->readParameters();
  return true;
}

void PhAudioPluginInstance::close() {
  closeWindow();
  {
    Impl::Voices all = std::exchange(_impl->coming, {});
    {
      std::lock_guard lock(_impl->mutex);
      all.insert(all.end(), _impl->voices.begin(), _impl->voices.end());
      _impl->voices.clear();
    }
    for (const auto &voice : all)
      voice->close();
    _impl->isShort = false;
  }
  std::unique_ptr<PhAudioPlugin> plugin;
  {
    std::lock_guard lock(_impl->gate);
    if (!_impl->plugin)
      return;
    if (_impl->started)
      _impl->plugin->stop();
    _impl->started = false;
    plugin = std::move(_impl->plugin);
  }
  _impl->gone.store(true);
  _impl->latency.store(0);
  _impl->next.running = true;
  plugin.reset();
}

std::string PhAudioPluginInstance::text(size_t index) const {
  const auto knobs = _impl->held();
  if (index >= knobs->list.size())
    return {};
  const double value = knobs->now[index].load(std::memory_order_relaxed);
  std::string text =
      _impl->plugin ? _impl->plugin->text(knobs->list[index].id, value) : "";
  return text.empty() ? std::format("{:.4g}", value) : text;
}

std::vector<uint8_t> PhAudioPluginInstance::state() const {
  if (!_impl->plugin)
    return {};
  // One that does not play has not heard of the last knobs yet.
  if (std::unique_lock gate(_impl->gate, std::defer_lock);
      !_impl->started && gate.try_lock()) {
    const auto knobs = _impl->held();
    while (const size_t count = knobs->take(_impl->changes))
      _impl->plugin->apply({_impl->changes.data(), count});
  }
  return _impl->plugin->state();
}

bool PhAudioPluginInstance::setState(std::span<const uint8_t> state) {
  if (!_impl->plugin)
    return false;
  if (!_impl->plugin->setState(state))
    return false;
  // What was turned before it is no more.
  {
    std::lock_guard gate(_impl->gate);
    const auto knobs = _impl->held();
    while (knobs->take(_impl->changes) > 0) {
    }
  }
  _impl->readParameters();
  _impl->moveState();
  return true;
}

bool PhAudioPluginInstance::hasWindow() const {
  return PhAudioPluginWindow::isSupported() && _impl->plugin &&
         _impl->plugin->hasEditor();
}

bool PhAudioPluginInstance::openWindow(std::string &why) {
  if (_impl->window) {
    _impl->window->raise();
    return true;
  }
  if (!_impl->plugin) {
    why = "the plugin is not running";
    return false;
  }
  if (!PhAudioPluginWindow::isSupported()) {
    why = "a plugin's own window is shown on Windows and macOS only";
    return false;
  }
  if (!_impl->plugin->hasEditor()) {
    why = "the plugin has no window of its own";
    return false;
  }
  auto window = std::make_unique<PhAudioPluginWindow>(_impl->info.name);
  if (!window->parent()) {
    why = "there is no display to show it on";
    return false;
  }
  _impl->window = std::move(window); // it may say its size as it opens
  if (!_impl->plugin->openEditor(_impl->window->parent())) {
    _impl->window.reset();
    why = "the plugin could not open it";
    return false;
  }
  _impl->window->show(_impl->plugin->editorSize(),
                      _impl->plugin->isEditorResizable());
  _impl->next.window = true;
  return true;
}

void PhAudioPluginInstance::closeWindow() {
  if (!_impl->window)
    return;
  if (_impl->plugin)
    _impl->plugin->closeEditor();
  _impl->window.reset();
  _impl->next.window = true;
}

bool PhAudioPluginInstance::isWindowOpen() const {
  return _impl->window != nullptr;
}

bool PhAudioPluginInstance::wantsVoice() const {
  return _impl->plugin && !_impl->isShort &&
         voices() + static_cast<int>(_impl->coming.size()) <
             _impl->voicesNeeded;
}

void PhAudioPluginInstance::addVoice(
    std::shared_ptr<PhAudioPluginInstance> voice) {
  if (voice)
    _impl->coming.push_back(std::move(voice));
  else
    _impl->isShort = true;
}

// Those there are, as many as are needed and set as this one is.
void PhAudioPluginInstance::updateVoices() {
  Impl &d = *_impl;
  const auto now = Clock::now();
  size_t beside = 0; // how many of them, without this one
  {
    std::lock_guard lock(d.mutex);
    int needed = 1;
    std::erase_if(d.needs, [&](const std::weak_ptr<const int> &each) {
      const auto need = each.lock();
      needed = std::max(needed, need ? *need : 1);
      return !need;
    });
    if (needed >= d.voicesNeeded)
      d.neededAt = now;
    if (needed >= d.voicesNeeded || now - d.neededAt > kVoicesStay)
      d.voicesNeeded = needed;
    beside = static_cast<size_t>(d.voicesNeeded - 1);
    if (d.voices.size() > beside)
      d.voices.resize(beside);
    if (beside == 0)
      d.isShort = false; // asked again, the next time
    if (d.voices.size() + d.coming.size() > beside)
      d.coming.resize(beside - d.voices.size());
  }

  if (std::exchange(d.stateMoved, false)) {
    if (now - d.stateMovedAt < kStateRests) {
      d.stateMoved = true;
    } else if (Impl::Voices all = d.heldVoices();
               !all.empty() || !d.coming.empty()) {
      all.insert(all.end(), d.coming.begin(), d.coming.end());
      const std::vector<uint8_t> bytes = state();
      // Knobs they have been told of already.
      for (const auto &voice : all)
        if (voice->state() != bytes)
          voice->setState(bytes);
    }
  }

  // All at once: whoever plays them is made anew when there are more.
  if (d.coming.empty() || wantsVoice())
    return;
  const auto knobs = d.held();
  for (const auto &voice : d.coming)
    for (size_t i = 0; i < knobs->list.size(); ++i)
      voice->setValue(i, knobs->now[i].load(std::memory_order_relaxed), false);
  std::lock_guard lock(d.mutex);
  for (auto &voice : std::exchange(d.coming, {}))
    d.voices.push_back(std::move(voice));
  d.next.running = true;
}

void PhAudioPluginInstance::update() {
  Impl &d = *_impl;
  if (d.plugin) {
    const uint64_t wanted = d.wanted.load(std::memory_order_relaxed);
    const PhAudioPluginSetup setup{static_cast<int>(wanted >> 32),
                                   static_cast<int>(wanted & 0xffffffff)};
    if (wanted != 0 &&
        (!d.started || d.restart || setup.sampleRate != d.setup.sampleRate ||
         setup.blockSize > d.setup.blockSize)) {
      // One that would not start is not asked again for the same.
      if (d.started || d.restart || d.refused != wanted) {
        std::lock_guard lock(d.gate);
        d.start(setup);
        d.refused = d.started ? 0 : wanted;
      }
      d.restart = false;
    }

    if (std::exchange(d.listChanged, false)) {
      d.readParameters();
      d.next.state = true;
      d.moveState();
    }

    // What it turned itself. What it only says again of what it was told is no
    // news.
    const auto knobs = d.held();
    while (const auto move = d.moves.take())
      if (const auto found = knobs->ids.find(move->id);
          found != knobs->ids.end() &&
          std::abs(knobs->now[found->second].exchange(move->value) -
                   move->value) > 1e-9) {
        d.next.values = true;
        if (!knobs->list[found->second].readOnly) {
          d.next.state = true;
          d.tellVoices(found->second, move->value);
        }
      }
    if (d.moves.lost())
      d.readValues();

    // Nothing plays: nothing else tells it of its knobs.
    const uint32_t processed = d.processed.load(std::memory_order_relaxed);
    const auto now = Clock::now();
    if (processed != std::exchange(d.processedBefore, processed))
      d.heardOf = now;
    if (now - d.heardOf > std::chrono::milliseconds(300)) {
      std::lock_guard lock(d.gate);
      if (d.plugin->wantsApply())
        d.plugin->apply({});
      while (const size_t count = knobs->take(d.changes))
        d.plugin->apply({d.changes.data(), count});
    }
    d.plugin->idle();
    updateVoices();
  }

  if (d.window) {
    if (d.window->isCloseRequested()) {
      closeWindow();
    } else if (const auto size = d.window->resized(); size && d.plugin) {
      const PhAudioPluginSize fits = d.plugin->resizeEditor(*size);
      if (fits.width != size->width || fits.height != size->height)
        d.window->resize(fits);
    }
  }
  if (d.turned.exchange(false, std::memory_order_relaxed))
    d.next.values = true;
  if (d.keeps.exchange(false, std::memory_order_relaxed))
    d.next.state = true;

  const PhAudioPluginNews news = std::exchange(d.next, {});
  if (news.parameters || news.values || news.state || news.window ||
      news.running)
    d.news.notify(news);
}

PhSignal<PhAudioPluginNews> &PhAudioPluginInstance::news() {
  return _impl->news;
}

// The plugin's own word, in one of the calls above.

void PhAudioPluginInstance::parameterMoved(uint32_t id, double value) {
  const auto knobs = _impl->held();
  const auto found = knobs->ids.find(id);
  if (found == knobs->ids.end())
    return;
  knobs->now[found->second].store(value, std::memory_order_relaxed);
  _impl->tellVoices(found->second, value);
  _impl->next.values = true;
  _impl->next.state = true;
}
void PhAudioPluginInstance::stateChanged() {
  _impl->next.state = true;
  _impl->moveState();
}
void PhAudioPluginInstance::parametersChanged() { _impl->listChanged = true; }
void PhAudioPluginInstance::restartNeeded() { _impl->restart = true; }
void PhAudioPluginInstance::editorResized(PhAudioPluginSize size) {
  if (_impl->window)
    _impl->window->resize(size);
}

// ── Audio thread ─────────────────────────────────────────────────────────────

PhAudioPluginInstance::Answer
PhAudioPluginInstance::process(const void *player, PhAudioPluginBlock &block) {
  Impl &d = *_impl;
  std::unique_lock gate(d.gate, std::try_to_lock);
  if (!gate.owns_lock())
    return Answer::NotReady;

  const int64_t frame = block.transport.frame;
  // Blocks follow one another, but for a little: one that was left out.
  const int64_t apart = std::abs(frame - d.playedTo);
  const bool goesOn = apart <= static_cast<int64_t>(block.frames) * 8;
  if (player != d.player && d.player && goesOn)
    return Answer::Taken;
  const bool anew = player != d.player || !goesOn;
  d.player = player;
  d.playedTo = frame + block.frames;

  if (block.inputs != d.shape.inputs || block.sidechains != d.shape.sidechain ||
      block.furtherInputs != d.shape.taken() || block.outputs != d.shape.made())
    return Answer::NotReady; // whoever plays it is made anew
  if (!d.plugin || !d.started || block.sampleRate != d.setup.sampleRate ||
      block.frames > d.setup.blockSize) {
    if (d.plugin)
      d.wanted.store(packed({block.sampleRate, block.frames}),
                     std::memory_order_relaxed);
    return Answer::NotReady;
  }
  // Whatever was on when it was last played is long over.
  if (anew)
    d.plugin->silence();
  // The gate is held: nobody else replaces them now.
  Knobs &knobs = *d.knobs;
  block.changes = {d.changes.data(), knobs.take(d.changes)};
  block.reports = &d.moves;
  d.plugin->process(block);
  d.processed.fetch_add(1, std::memory_order_relaxed);
  return Answer::Played;
}
