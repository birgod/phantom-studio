#include "PhPcapPlayer.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhThread.hpp>
#include "PhPcapIndex.hpp"
#include "PhPcapReader.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kMinRate = 0.01;
constexpr double kMaxRate = 100.0;
// A capture with no length (one frame, or all stamped alike) still takes this
// long to come round again rather than flooding the network.
constexpr double kShortestLoopSeconds = 1.0;
// How long one sleep lasts: a command is heard at the end of it.
constexpr auto kLongestSleep = std::chrono::milliseconds(5);
// How early to stop sleeping and watch the clock instead, for the sleep's own
// lateness. A few sensors a millisecond apart do not spin for it.
constexpr auto kSpinWindow = std::chrono::microseconds(200);
constexpr double kReportLagSeconds = 0.25;

std::mutex gLiveMutex;
std::set<PhPcapPlayer *> gLive;

Clock::duration toClock(double seconds) {
  return std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(seconds));
}

// Sleeps of well under a millisecond's error, for this thread alone. As
// PhSpoutReceiver's, and off Windows sleep_for already is.
class Sleeper {
public:
#ifdef _WIN32
  Sleeper() {
    _timer = CreateWaitableTimerExW(nullptr, nullptr,
                                    CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                    TIMER_ALL_ACCESS);
  }
  ~Sleeper() {
    if (_timer)
      CloseHandle(_timer);
  }
  void sleep(Clock::duration length) {
    const auto hundredNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(length).count() /
        100;
    LARGE_INTEGER due;
    due.QuadPart = -hundredNs; // relative
    if (_timer && SetWaitableTimer(_timer, &due, 0, nullptr, nullptr, FALSE))
      WaitForSingleObject(_timer, INFINITE);
    else
      std::this_thread::sleep_for(length);
  }

private:
  HANDLE _timer = nullptr;
#else
  void sleep(Clock::duration length) { std::this_thread::sleep_for(length); }
#endif
};

} // namespace

struct PhPcapPlayer::Impl {
  mutable std::mutex mutex;
  std::condition_variable_any changed;
  std::jthread thread;
  // Set by every command, so a thread waiting for a frame's moment looks again.
  std::atomic<bool> interrupted{false};

  // What has been asked for.
  std::string path;
  bool pathChanged = false;
  std::string filterText;
  bool filterChanged = false;
  std::shared_ptr<PhPcapSink> sink;
  std::function<double()> mixClock;
  std::atomic<uint64_t> seekAsked{0};
  uint64_t seekDone = 0;
  double seekTarget = 0.0;

  // The clock: position `anchorPosition` is at `anchorTime`, from which it runs
  // at `rate` while playing. Otherwise it stands at `held`.
  PhPlaybackState state = PhPlaybackState::Stopped;
  double held = 0.0;
  Clock::time_point anchorTime{};
  double anchorPosition = 0.0;
  double rate = 1.0;
  bool loop = false;
  std::atomic<bool> mute{false};
  float volume = 1.0f;

  // What it has to say.
  std::string failure;
  std::string filterProblem;
  std::string damage;
  std::atomic<uint64_t> delivered{0};
  std::atomic<double> lagSeconds{0.0};

  PhPcapIndex index;

  // The player's thread alone.
  PhPcapReader reader;
  PhPcapFilter filter;
  bool filterBroken = false;
  PhPcapFrame frame;
  bool hasFrame = false;
  bool anyFrame = false;
  int64_t frameNs = 0;  // `frame`'s time, never earlier than the one before
  int64_t firstNs = 0;  // position 0
  int64_t latestNs = 0; // the last frame read
  // Where a seek left the reader, while nothing has been sent since: asked for
  // the same place again (a cue, then the play it was for), it is there
  // already.
  std::optional<double> restingAt;

  void poke() {
    interrupted = true;
    changed.notify_all();
  }

  double positionLocked(Clock::time_point now) const {
    double at = held;
    if (state == PhPlaybackState::Playing) {
      at = anchorPosition;
      if (now > anchorTime)
        at += std::chrono::duration<double>(now - anchorTime).count() * rate;
    }
    // A seek past the end, or the moment between the last frame and noticing.
    if (index.complete())
      at = std::min(at, index.durationNs() / 1e9);
    return at;
  }

  void askSeekLocked(double position) {
    seekTarget = position;
    ++seekAsked;
  }

  void readFrame() {
    hasFrame = reader.next(frame);
    if (hasFrame) {
      frameNs = anyFrame ? std::max(latestNs, frame.timeNs) : frame.timeNs;
      if (!anyFrame)
        firstNs = frameNs;
      anyFrame = true;
      latestNs = frameNs;
    } else if (!reader.damage().empty()) {
      std::lock_guard lock(mutex);
      damage = reader.damage();
    }
  }

  void openFile(const std::string &text) {
    reader.close();
    index.stop();
    hasFrame = false;
    anyFrame = false;
    restingAt.reset();
    {
      std::lock_guard lock(mutex);
      failure.clear();
      damage.clear();
    }
    delivered = 0;
    lagSeconds = 0.0;
    if (text.empty())
      return;

    const std::filesystem::path file = PhFilePath::resolve(text);
    std::string why;
    if (!reader.open(file, why)) {
      PH_LOG_WARN("pcap: {}", why);
      std::lock_guard lock(mutex);
      failure = why;
      return;
    }
    index.start(file);
    readFrame();
  }

  void compileFilter(const std::string &text) {
    std::string why;
    filterBroken =
        reader.isOpen() && !filter.compile(text, reader.linkType(), why);
    std::lock_guard lock(mutex);
    filterProblem = why;
  }

  void rewindReader() {
    std::string why;
    latestNs = firstNs;
    if (!reader.rewind(why)) {
      std::lock_guard lock(mutex);
      failure = why;
    }
  }

  // Up to the first frame at or after `target`. `generation` is this seek's: a
  // newer one makes the rest of this pointless, and it runs next.
  void applySeek(double target, uint64_t generation, std::stop_token stop) {
    if (!reader.isOpen() || !anyFrame || (restingAt && *restingAt == target))
      return;
    restingAt.reset();
    const int64_t targetNs = firstNs + std::llround(target * 1e9);
    if (reader.canSeek()) {
      if (const auto entry = index.find(targetNs)) {
        reader.seek(entry->position);
        latestNs = entry->timeNs;
      } else {
        rewindReader();
      }
      readFrame();
    } else if (!hasFrame || targetNs < frameNs) {
      rewindReader();
      readFrame();
    }
    while (hasFrame && frameNs < targetNs) {
      if (stop.stop_requested() || seekAsked != generation)
        return;
      readFrame();
    }
    restingAt = target;
  }

  void reachedEnd(PhPcapSink *to) {
    {
      std::lock_guard lock(mutex);
      const double last = anyFrame ? (latestNs - firstNs) / 1e9 : 0.0;
      if (!anyFrame || !loop) {
        state = PhPlaybackState::Ended;
        held = last;
        return;
      }
      // From when the end was due, not from now: going round costs no time.
      const double cycle = last > 0.0 ? last : kShortestLoopSeconds;
      anchorTime += toClock((cycle - anchorPosition) / rate);
      anchorPosition = 0.0;
    }
    rewindReader();
    readFrame();
    restingAt.reset();
    if (to)
      to->reset();
  }

  // Until `due`. False when something needs looking at first.
  bool waitUntil(Clock::time_point due, std::stop_token stop,
                 Sleeper &sleeper) {
    for (;;) {
      if (interrupted || stop.stop_requested())
        return false;
      const auto remaining = due - Clock::now();
      if (remaining <= Clock::duration::zero())
        return true;
      if (remaining > kSpinWindow)
        sleeper.sleep(
            std::min<Clock::duration>(remaining - kSpinWindow, kLongestSleep));
      else
        std::this_thread::yield();
    }
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadPunctual();
    Sleeper sleeper;
    while (!stop.stop_requested()) {
      std::optional<std::string> newPath;
      std::optional<std::string> newFilter;
      std::optional<double> seek;
      uint64_t seekGeneration = 0;
      PhPlaybackState nowState;
      std::shared_ptr<PhPcapSink> to;
      Clock::time_point anchor;
      double fromPosition;
      double pace;
      {
        std::unique_lock lock(mutex);
        changed.wait(lock, stop, [&] {
          return state == PhPlaybackState::Playing || pathChanged ||
                 filterChanged || seekDone != seekAsked;
        });
        if (stop.stop_requested())
          break;
        interrupted = false;
        if (pathChanged) {
          newPath = path;
          pathChanged = false;
          // A new file may be a new link type, which is what it compiles for.
          filterChanged = true;
        }
        if (filterChanged) {
          newFilter = filterText;
          filterChanged = false;
        }
        if (seekDone != seekAsked) {
          seek = seekTarget;
          seekGeneration = seekAsked;
        }
        nowState = state;
        to = sink;
        anchor = anchorTime;
        fromPosition = anchorPosition;
        pace = rate;
      }

      if (newPath)
        openFile(*newPath);
      if (newFilter)
        compileFilter(*newFilter);
      if (seek) {
        applySeek(*seek, seekGeneration, stop);
        if (to)
          to->reset();
        std::lock_guard lock(mutex);
        seekDone = seekGeneration;
      }
      if (newPath || newFilter || seek)
        continue; // look again: all of that took time

      if (nowState != PhPlaybackState::Playing)
        continue;
      if (!reader.isOpen()) {
        std::lock_guard lock(mutex);
        state = PhPlaybackState::Stopped;
        held = 0.0;
        continue;
      }
      if (!hasFrame) {
        reachedEnd(to.get());
        continue;
      }

      const double framePosition = (frameNs - firstNs) / 1e9;
      const auto due = anchor + toClock((framePosition - fromPosition) / pace);
      if (!waitUntil(due, stop, sleeper))
        continue;

      if (to && !mute && !filterBroken && filter.matches(frame)) {
        to->deliver(frame);
        ++delivered;
      }
      lagSeconds = std::chrono::duration<double>(Clock::now() - due).count();
      restingAt.reset();
      readFrame();
    }
    reader.close();
    index.stop();
    filter.clear();
    hasFrame = false;
    anyFrame = false;
    restingAt.reset();
  }
};

PhPcapPlayer::PhPcapPlayer() : _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhPcapPlayer::~PhPcapPlayer() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  close();
}

void PhPcapPlayer::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (PhPcapPlayer *player : gLive)
    player->close();
}

void PhPcapPlayer::open() {
  Impl &impl = *_impl;
  if (impl.thread.joinable())
    return;
  {
    std::lock_guard lock(impl.mutex);
    impl.pathChanged = true;
    impl.filterChanged = true;
    impl.seekDone = impl.seekAsked;
  }
  impl.thread = std::jthread([&impl](std::stop_token stop) { impl.run(stop); });
}

void PhPcapPlayer::close() {
  Impl &impl = *_impl;
  if (!impl.thread.joinable())
    return;
  impl.thread.request_stop();
  impl.poke();
  impl.thread.join();
  impl.thread = std::jthread();
  std::lock_guard lock(impl.mutex);
  impl.state = PhPlaybackState::Stopped;
  impl.held = 0.0;
}

std::string PhPcapPlayer::path() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->path;
}

void PhPcapPlayer::setPath(const std::string &path) {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    if (impl.path == path)
      return;
    impl.path = path;
    impl.pathChanged = true;
    impl.seekDone = impl.seekAsked;
    impl.state = PhPlaybackState::Stopped;
    impl.held = 0.0;
  }
  impl.poke();
}

std::string PhPcapPlayer::filter() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->filterText;
}

void PhPcapPlayer::setFilter(const std::string &expression) {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    if (impl.filterText == expression)
      return;
    impl.filterText = expression;
    impl.filterChanged = true;
  }
  impl.poke();
}

void PhPcapPlayer::setSink(std::shared_ptr<PhPcapSink> sink) {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    impl.sink = std::move(sink);
  }
  impl.poke();
}

std::string PhPcapPlayer::status() const {
  const Impl &impl = *_impl;
  std::lock_guard lock(impl.mutex);
  if (impl.path.empty())
    return "Choose a capture to play.";
  if (!impl.failure.empty())
    return impl.failure;

  const char *word = "Stopped";
  switch (impl.state) {
  case PhPlaybackState::Playing:
    word = "Playing";
    break;
  case PhPlaybackState::Paused:
    word = "Paused";
    break;
  case PhPlaybackState::Ended:
    word = "Ended";
    break;
  case PhPlaybackState::Stopped:
    break;
  }
  std::string text = word;
  text += '.';
  if (impl.sink)
    if (const std::string said = impl.sink->describe(); !said.empty())
      text += " " + said;
  if (!impl.filterProblem.empty())
    text += " " + impl.filterProblem + " Nothing is sent.";
  if (const double lag = impl.lagSeconds;
      impl.state == PhPlaybackState::Playing && lag > kReportLagSeconds)
    text += std::format(" {:.1f} s behind the capture.", lag);
  if (!impl.damage.empty())
    text += std::format(" The capture stops early: {}", impl.damage);
  return text;
}

uint64_t PhPcapPlayer::delivered() const { return _impl->delivered; }

void PhPcapPlayer::setMixClock(std::function<double()> clock) {
  std::lock_guard lock(_impl->mutex);
  _impl->mixClock = std::move(clock);
}

void PhPcapPlayer::play() {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    if (impl.state == PhPlaybackState::Playing)
      return;
    if (impl.state == PhPlaybackState::Ended) {
      impl.held = 0.0;
      impl.askSeekLocked(0.0);
    }
    impl.state = PhPlaybackState::Playing;
    impl.anchorPosition = impl.held;
    impl.anchorTime = Clock::now();
  }
  impl.poke();
}

void PhPcapPlayer::pause() {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    if (impl.state != PhPlaybackState::Playing)
      return;
    impl.held = impl.positionLocked(Clock::now());
    impl.state = PhPlaybackState::Paused;
  }
  impl.poke();
}

void PhPcapPlayer::stop() {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    impl.state = PhPlaybackState::Stopped;
    impl.held = 0.0;
    impl.askSeekLocked(0.0);
  }
  impl.poke();
}

void PhPcapPlayer::seek(double seconds) {
  Impl &impl = *_impl;
  const double target = std::max(0.0, seconds);
  {
    std::lock_guard lock(impl.mutex);
    impl.askSeekLocked(target);
    if (impl.state == PhPlaybackState::Playing) {
      impl.anchorPosition = target;
      impl.anchorTime = Clock::now();
    } else {
      impl.held = target;
      impl.state = PhPlaybackState::Paused;
    }
  }
  impl.poke();
}

PhPlaybackState PhPcapPlayer::playbackState() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}

double PhPcapPlayer::position() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->positionLocked(Clock::now());
}

double PhPcapPlayer::duration() const {
  return _impl->index.complete() ? _impl->index.durationNs() / 1e9 : 0.0;
}

void PhPcapPlayer::setLoop(bool loop) {
  std::lock_guard lock(_impl->mutex);
  _impl->loop = loop;
}

bool PhPcapPlayer::loop() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->loop;
}

void PhPcapPlayer::setRate(double rate) {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    const auto now = Clock::now();
    // From where it is, or the whole take would jump to the new pace's idea.
    if (impl.state == PhPlaybackState::Playing && now > impl.anchorTime) {
      impl.anchorPosition = impl.positionLocked(now);
      impl.anchorTime = now;
    }
    impl.rate = std::clamp(rate, kMinRate, kMaxRate);
  }
  impl.poke();
}

double PhPcapPlayer::rate() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rate;
}

void PhPcapPlayer::setMute(bool mute) { _impl->mute = mute; }
bool PhPcapPlayer::mute() const { return _impl->mute; }

void PhPcapPlayer::setVolume(float volume) {
  std::lock_guard lock(_impl->mutex);
  _impl->volume = volume;
}

float PhPcapPlayer::volume() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->volume;
}

bool PhPcapPlayer::isCued() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->pathChanged && _impl->seekDone == _impl->seekAsked;
}

void PhPcapPlayer::playAt(double mixTime, double position) {
  Impl &impl = *_impl;
  std::optional<double> mixNow;
  {
    std::lock_guard lock(impl.mutex);
    if (impl.mixClock)
      mixNow = impl.mixClock();
  }
  if (!mixNow)
    if (auto *server = PhEngine::getInstance().findSubsystem<PhAudioServer>())
      mixNow = server->mixTime();
  // Without a mixer there is no clock to wait for.
  if (!mixNow) {
    seek(position);
    play();
    return;
  }
  {
    std::lock_guard lock(impl.mutex);
    double wait = mixTime - *mixNow;
    double from = std::max(0.0, position);
    // Told too late: start where it would have been by now, with the others.
    if (wait < 0.0) {
      from += -wait * impl.rate;
      wait = 0.0;
    }
    impl.askSeekLocked(from);
    impl.state = PhPlaybackState::Playing;
    impl.anchorPosition = from;
    impl.anchorTime = Clock::now() + toClock(wait);
  }
  impl.poke();
}
