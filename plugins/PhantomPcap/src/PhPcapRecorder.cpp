#include "PhPcapRecorder.hpp"
#include "PhPcapApi.hpp"
#include "PhPcapWriter.hpp"
#include <PhFilePath.hpp>
#include <PhLog.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <stop_token>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kStatsInterval = std::chrono::milliseconds(250);
// What has arrived but not yet been read when a take stops sits in the kernel
// for up to the read timeout. A stream that goes on does not hold this up.
constexpr auto kDrainTime = std::chrono::milliseconds(200);
constexpr auto kDrainPause = std::chrono::milliseconds(5);
// The choices are asked for whether or not a panel is open, and looking wakes
// every adapter's driver, so this is not often.
constexpr auto kDevicesGoodFor = std::chrono::seconds(30);
constexpr int kMostTakes = 9999;

std::mutex gLiveMutex;
std::set<PhPcapRecorder *> gLive;

// `path`, or the first numbered name after it that is free. Only a file is kept
// from: something else by that name (a pipe, a device) is what was asked for.
std::filesystem::path freeName(const std::filesystem::path &path,
                               std::string &why) {
  std::error_code ignored;
#ifdef _WIN32
  // Windows calls a pipe a regular file, and asking uses up its connection.
  if (path.native().starts_with(L"\\\\.\\"))
    return path;
#endif
  if (!std::filesystem::is_regular_file(path, ignored))
    return path;
  const std::string stem = PhFilePath::toUtf8(path.stem());
  const std::string extension = PhFilePath::toUtf8(path.extension());
  for (int n = 1; n <= kMostTakes; ++n) {
    auto candidate = path;
    candidate.replace_filename(
        PhFilePath::fromUtf8(std::format("{}-{:03}{}", stem, n, extension)));
    if (!std::filesystem::exists(candidate, ignored))
      return candidate;
  }
  why = std::format("There are already {} takes of {}.", kMostTakes, stem);
  return {};
}

std::string megabytes(uint64_t bytes) {
  return std::format("{:.1f} MB", double(bytes) / (1024.0 * 1024.0));
}

} // namespace

struct PhPcapRecorder::Impl {
  const PhPcapApi *injected = nullptr;

  std::jthread worker;
  PhPcapWriter writer;

  mutable std::mutex mutex;
  State state = State::Idle;
  PhPcapCapture *capture = nullptr; // while it is open, for stop() to reach
  std::string file;
  std::string device;
  std::string warning;
  std::string problem; // why the take did not start or did not go on
  bool finished = false;

  std::atomic<uint64_t> kernelDropped{0};
  std::atomic<uint64_t> interfaceDropped{0};

  // What the interface list knows. Mutable because asking for it is a read, and
  // what it answers from is only ever a cache.
  mutable std::mutex deviceMutex;
  mutable std::vector<PhPcapDevice> devices;
  mutable std::string devicesProblem;
  mutable Clock::time_point devicesAsked{};
  mutable bool devicesAskedYet = false;
  mutable std::jthread deviceLookup;
  mutable std::atomic<bool> lookingUp{false};
  mutable std::atomic<uint64_t> devicesRevision{0};

  const PhPcapApi *api(std::string &why) const {
    return injected ? injected : phPcapLiveApi(why);
  }

  void lookUpDevices() const {
    std::string why;
    std::vector<PhPcapDevice> found;
    if (const PhPcapApi *table = api(why))
      found = phPcapDevices(*table, why);
    bool changed = false;
    {
      std::lock_guard lock(deviceMutex);
      changed = devicesProblem != why || found.size() != devices.size() ||
                !std::equal(found.begin(), found.end(), devices.begin(),
                            [](const auto &a, const auto &b) {
                              return a.name == b.name && a.label == b.label;
                            });
      devices = std::move(found);
      devicesProblem = why;
    }
    if (changed)
      ++devicesRevision;
    lookingUp = false;
  }

  void askForDevices() const {
    bool expected = false;
    if (!lookingUp.compare_exchange_strong(expected, true))
      return;
    {
      std::lock_guard lock(deviceMutex);
      devicesAsked = Clock::now();
      devicesAskedYet = true;
    }
    if (deviceLookup.joinable())
      deviceLookup.join();
    deviceLookup = std::jthread([this] { lookUpDevices(); });
  }

  void end(const std::string &why) {
    std::lock_guard lock(mutex);
    problem = why;
  }

  void noteStats(PhPcapCapture &capture) {
    const PhPcapCapture::Stats stats = capture.stats();
    kernelDropped = stats.droppedByKernel;
    interfaceDropped = stats.droppedByInterface;
  }

  // Everything the kernel still has of the take, within reason.
  void drain(PhPcapCapture &capture) {
    capture.stopWaiting();
    const auto giveUp = Clock::now() + kDrainTime;
    PhPcapFrame frame;
    while (Clock::now() < giveUp) {
      switch (capture.next(frame)) {
      case PhPcapCapture::Read::Frame:
        writer.write(frame.timeNs, frame.data, frame.captured,
                     frame.wireLength);
        break;
      case PhPcapCapture::Read::Idle:
        std::this_thread::sleep_for(kDrainPause);
        break;
      case PhPcapCapture::Read::Stopped:
        break; // the breakLoop that got here
      case PhPcapCapture::Read::Failed:
        return;
      }
    }
  }

  void record(std::stop_token stop, const Settings &settings) {
    std::string why;
    const PhPcapApi *table = api(why);
    if (!table)
      return end(why);

    PhPcapCapture capture(*table);
    if (!capture.open(settings, why))
      return end(why);

    const std::filesystem::path target =
        freeName(PhFilePath::resolve(settings.path), why);
    if (target.empty())
      return end(why);
    if (!writer.open(target, capture.linkType(), why, capture.snapLength()))
      return end(why);

    {
      std::lock_guard lock(mutex);
      this->capture = &capture;
      file = PhFilePath::toUtf8(target);
      warning = capture.warning();
      // stop() has already moved it on, if it came meanwhile.
      if (!stop.stop_requested())
        state = State::Recording;
    }

    auto nextStats = Clock::now() + kStatsInterval;
    PhPcapFrame frame;
    std::string failure;
    while (!stop.stop_requested() && failure.empty()) {
      switch (capture.next(frame)) {
      case PhPcapCapture::Read::Frame:
        writer.write(frame.timeNs, frame.data, frame.captured,
                     frame.wireLength);
        break;
      case PhPcapCapture::Read::Idle:
      case PhPcapCapture::Read::Stopped:
        break;
      case PhPcapCapture::Read::Failed:
        failure = std::format("The capture stopped: {}", capture.error());
        break;
      }
      if (const auto now = Clock::now(); now >= nextStats) {
        nextStats = now + kStatsInterval;
        noteStats(capture);
        if (const std::string broken = writer.error(); !broken.empty())
          failure = broken;
      }
    }

    {
      std::lock_guard lock(mutex);
      state = State::Finishing;
    }
    if (failure.empty())
      drain(capture);
    noteStats(capture);
    {
      // Not while stop() may be reaching for it.
      std::lock_guard lock(mutex);
      this->capture = nullptr;
    }
    capture.close();
    writer.close();
    if (failure.empty())
      failure = writer.error();
    if (!failure.empty()) {
      PH_LOG_WARN("pcap: {}", failure);
      end(failure);
    }
  }

  void run(std::stop_token stop, const Settings &settings) {
    record(stop, settings);
    std::lock_guard lock(mutex);
    capture = nullptr;
    state = State::Idle;
    finished = true;
  }
};

PhPcapRecorder::PhPcapRecorder() : _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhPcapRecorder::~PhPcapRecorder() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  close();
  if (_impl->deviceLookup.joinable())
    _impl->deviceLookup.join();
}

void PhPcapRecorder::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (PhPcapRecorder *recorder : gLive) {
    recorder->close();
    if (recorder->_impl->deviceLookup.joinable())
      recorder->_impl->deviceLookup.join();
  }
}

void PhPcapRecorder::start(const Settings &settings) {
  Impl &impl = *_impl;
  if (isActive())
    return;
  close();
  {
    std::lock_guard lock(impl.mutex);
    impl.problem.clear();
    impl.warning.clear();
    impl.file.clear();
    impl.finished = false;
    impl.device = settings.device;
    impl.kernelDropped = 0;
    impl.interfaceDropped = 0;
    if (settings.device.empty() || settings.path.empty()) {
      impl.problem = settings.device.empty()
                         ? "Choose an interface to record from."
                         : "Choose where to save the recording.";
      return;
    }
    impl.state = State::Starting;
  }
  impl.worker = std::jthread(
      [&impl, settings](std::stop_token stop) { impl.run(stop, settings); });
}

void PhPcapRecorder::stop() {
  Impl &impl = *_impl;
  if (!impl.worker.joinable())
    return;
  impl.worker.request_stop();
  std::lock_guard lock(impl.mutex);
  // No longer recording from this moment, not from when the thread notices.
  if (impl.state == State::Starting || impl.state == State::Recording)
    impl.state = State::Finishing;
  // A read with nothing to read can wait for ever on some systems.
  if (impl.capture)
    impl.capture->breakLoop();
}

void PhPcapRecorder::close() {
  Impl &impl = *_impl;
  stop();
  if (impl.worker.joinable())
    impl.worker.join();
  impl.worker = std::jthread();
}

PhPcapRecorder::State PhPcapRecorder::state() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}

bool PhPcapRecorder::isActive() const {
  const State now = state();
  return now == State::Starting || now == State::Recording;
}

uint64_t PhPcapRecorder::packets() const { return _impl->writer.packets(); }
uint64_t PhPcapRecorder::bytes() const { return _impl->writer.bytes(); }

uint64_t PhPcapRecorder::dropped() const {
  return _impl->writer.dropped() + _impl->kernelDropped +
         _impl->interfaceDropped;
}

std::string PhPcapRecorder::file() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->file;
}

std::string PhPcapRecorder::status() const {
  const Impl &impl = *_impl;
  State state;
  std::string file;
  std::string warning;
  std::string problem;
  bool finished;
  {
    std::lock_guard lock(impl.mutex);
    state = impl.state;
    file = impl.file;
    warning = impl.warning;
    problem = impl.problem;
    finished = impl.finished;
  }

  std::string counts =
      std::format("{} packets, {}", packets(), megabytes(bytes()));
  if (const uint64_t lost = dropped(); lost > 0)
    counts += std::format(", {} lost", lost);

  std::string text;
  switch (state) {
  case State::Starting:
    text = "Starting.";
    break;
  case State::Recording:
    text = std::format("Recording to {}: {}.", file, counts);
    break;
  case State::Finishing:
    text = file.empty() ? std::string("Stopping.")
                        : std::format("Saving {}: {}.", file, counts);
    break;
  case State::Idle:
    if (!problem.empty() && !file.empty())
      text = std::format("{} What was recorded is in {}: {}.", problem, file,
                         counts);
    else if (!problem.empty())
      text = problem;
    else if (finished && !file.empty())
      text = std::format("Saved {}: {}.", file, counts);
    else
      text = "Not recording.";
    break;
  }
  if (!warning.empty())
    text += " " + warning;
  return text;
}

std::string PhPcapRecorder::deviceChoices(const std::string &current) const {
  const Impl &impl = *_impl;
  bool stale;
  std::string lines = "\tChoose an interface";
  bool found = current.empty();
  {
    std::lock_guard lock(impl.deviceMutex);
    stale = !impl.devicesAskedYet ||
            Clock::now() - impl.devicesAsked >= kDevicesGoodFor;
    for (const PhPcapDevice &device : impl.devices) {
      lines += std::format("\n{}\t{}", device.name, device.label);
      found = found || device.name == current;
    }
  }
  if (stale)
    impl.askForDevices();
  // Saved in a project from another computer, or unplugged: still what is set.
  if (!found)
    lines += std::format("\n{}\t{} (not here)", current, current);
  return lines;
}

uint64_t PhPcapRecorder::deviceChoicesRevision() const {
  return _impl->devicesRevision;
}

void PhPcapRecorder::refreshDevices() const { _impl->askForDevices(); }

void PhPcapRecorder::setApi(const PhPcapApi *api) { _impl->injected = api; }
