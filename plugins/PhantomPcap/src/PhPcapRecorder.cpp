#include "PhPcapRecorder.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhNetworkServer.hpp>
#include <os/PhFilePath.hpp>
#include "PhPcapApi.hpp"
#include "PhPcapRewriter.hpp"
#include "PhPcapUdpFrame.hpp"
#include "PhPcapWriter.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <stop_token>
#include <thread>
#include <vector>

#include <pcap/dlt.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kStatsInterval = std::chrono::milliseconds(250);
// What has arrived but not yet been read when a take stops sits in the kernel
// for up to the read timeout. A stream that goes on does not hold this up.
constexpr auto kDrainTime = std::chrono::milliseconds(200);
constexpr auto kDrainPause = std::chrono::milliseconds(5);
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

// What a frame made here is stamped with: a capture counts from the epoch.
int64_t nowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Where a datagram without a wire to have crossed was going, and a message came
// from.
constexpr PhPcapIpv4 kThisComputer = {127, 0, 0, 1};

// Whether anything has this UDP port open now: a bind with no options, which
// succeeds on no port in use whatever the holder asked for. The engine's own
// socket binds with SO_REUSEADDR and so does not find out.
bool isUdpPortOpen(uint16_t port) {
#ifdef _WIN32
  using Native = SOCKET;
  constexpr Native kNone = INVALID_SOCKET;
#else
  using Native = int;
  constexpr Native kNone = -1;
#endif
  const Native probe = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (probe == kNone)
    return false;
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(port);
  const bool taken = ::bind(probe, reinterpret_cast<sockaddr *>(&address),
                            sizeof(address)) != 0;
#ifdef _WIN32
  closesocket(probe);
#else
  close(probe);
#endif
  return taken;
}

} // namespace

struct PhPcapRecorder::Impl {
  const PhPcapApi *injected = nullptr;
  PhNetworkServer *injectedServer = nullptr;

  // A take that needs no interface.
  PhNetworkServer *server = nullptr;
  std::vector<PhNetworkServer::UdpSubscription> subscriptions;
  std::atomic<bool> acceptingMessages{false};
  std::atomic<uint64_t> rejectedCount{0};
  std::string ifNothingArrives; // said in the status while nothing has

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

  const PhPcapApi *api(std::string &why) const {
    return injected ? injected : phPcapLiveApi(why);
  }

  void end(const std::string &why) {
    std::lock_guard lock(mutex);
    problem = why;
  }

  bool writeDatagram(const PhPcapIpv4 &source, uint16_t sourcePort,
                     uint16_t port, const void *data, size_t size) {
    if (size > kPhPcapMaxUdpPayload) {
      ++rejectedCount;
      return false;
    }
    const auto header = phPcapUdpFrameHeader(source, sourcePort, kThisComputer,
                                             port, data, size);
    return writer.writeParts(nowNs(), header.data(), header.size(), data, size,
                             header.size() + size);
  }

  void unsubscribe() {
    // Once this returns no callback is running or will run: the server holds
    // its lock across them.
    for (const auto subscription : subscriptions)
      server->unsubscribeUdp(subscription);
    subscriptions.clear();
    server = nullptr;
  }

  // A take that needs no interface starts here and now, on the caller's thread:
  // there is nothing to wait for, and a message right after start() must not be
  // lost to a thread still getting going.
  bool startLocally(const Settings &settings, std::string &why) {
    std::set<uint16_t> ports;
    if (settings.source == Source::EngineUdp) {
      ports = phPcapReadPortList(settings.ports, why);
      if (!why.empty())
        return false;
      if (ports.empty()) {
        why = "Choose which UDP ports to record.";
        return false;
      }
      server = injectedServer
                   ? injectedServer
                   : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
      if (!server) {
        why = "No network server to record from.";
        return false;
      }
    }

    const std::filesystem::path target =
        freeName(PhFilePath::resolve(settings.path), why);
    if (target.empty())
      return false;
    if (!writer.open(target, DLT_EN10MB, why))
      return false;

    std::string alreadyOpen;
    for (const uint16_t port : ports) {
      if (isUdpPortOpen(port))
        alreadyOpen += (alreadyOpen.empty() ? "" : ", ") + std::to_string(port);
      const auto subscription = server->subscribeUdp(
          port, [this, port](const std::string &data, const PhEndpoint &from) {
            // The server's sockets are IPv4 as it stands.
            if (from.address().family() != PhIpAddress::Family::IPv4) {
              ++rejectedCount;
              return;
            }
            PhPcapIpv4 source;
            std::memcpy(source.data(), from.address().bytes().data(), 4);
            writeDatagram(source, from.port(), port, data.data(), data.size());
          });
      if (!subscription) {
        why = std::format("Cannot listen on UDP port {}: another program may "
                          "hold it.",
                          port);
        unsubscribe();
        writer.close();
        // Nothing was recorded, and a take that is not one should not stay.
        std::error_code ignored;
        std::filesystem::remove(target, ignored);
        return false;
      }
      subscriptions.push_back(subscription);
    }

    std::lock_guard lock(mutex);
    file = PhFilePath::toUtf8(target);
    // Whoever opened a port first gets its datagrams, even with both allowed to
    // have it. That may well be this program's own listener, whose datagrams
    // this shares; there is no telling from here. So it is only said while it
    // might explain something.
    if (!alreadyOpen.empty())
      ifNothingArrives = std::format(
          "Port {} was already open: if not by something in this program, it "
          "gets the datagrams and this take does not.",
          alreadyOpen);
    return true;
  }

  // Keeps an eye on the disk until told to stop, then ends the take.
  void recordLocally(std::stop_token stop) {
    std::mutex waitMutex;
    std::condition_variable_any neverNotified;
    std::unique_lock waitLock(waitMutex);
    std::string failure;
    while (!stop.stop_requested() && failure.empty()) {
      neverNotified.wait_for(waitLock, stop, kStatsInterval,
                             [] { return false; });
      failure = writer.error();
    }
    acceptingMessages = false;
    {
      std::lock_guard lock(mutex);
      state = State::Finishing;
    }
    unsubscribe();
    writer.close();
    if (failure.empty())
      failure = writer.error();
    if (!failure.empty()) {
      PH_LOG_WARN("pcap: {}", failure);
      end(failure);
    }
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
    if (settings.source == Source::Interface)
      record(stop, settings);
    else
      recordLocally(stop);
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
}

void PhPcapRecorder::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (PhPcapRecorder *recorder : gLive)
    recorder->close();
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
    impl.ifNothingArrives.clear();
    impl.file.clear();
    impl.finished = false;
    impl.device = settings.device;
    impl.kernelDropped = 0;
    impl.interfaceDropped = 0;
    impl.rejectedCount = 0;
    if (settings.source == Source::Interface && settings.device.empty()) {
      impl.problem = "Choose an interface to record from.";
      return;
    }
    if (settings.path.empty()) {
      impl.problem = "Choose where to save the recording.";
      return;
    }
  }

  if (settings.source == Source::Interface) {
    std::lock_guard lock(impl.mutex);
    impl.state = State::Starting;
  } else {
    std::string why;
    if (!impl.startLocally(settings, why)) {
      PH_LOG_WARN("pcap: {}", why);
      std::lock_guard lock(impl.mutex);
      impl.problem = why;
      impl.finished = true;
      return;
    }
    impl.acceptingMessages = true;
    std::lock_guard lock(impl.mutex);
    impl.state = State::Recording;
  }
  impl.worker = std::jthread(
      [&impl, settings](std::stop_token stop) { impl.run(stop, settings); });
}

void PhPcapRecorder::stop() {
  Impl &impl = *_impl;
  if (!impl.worker.joinable())
    return;
  impl.worker.request_stop();
  impl.acceptingMessages = false;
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

bool PhPcapRecorder::writeMessage(uint16_t channel, const void *data,
                                  size_t size) {
  Impl &impl = *_impl;
  if (!impl.acceptingMessages)
    return false;
  return impl.writeDatagram(kThisComputer, channel, channel, data, size);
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

uint64_t PhPcapRecorder::rejected() const { return _impl->rejectedCount; }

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
  std::string ifNothingArrives;
  bool finished;
  {
    std::lock_guard lock(impl.mutex);
    state = impl.state;
    file = impl.file;
    warning = impl.warning;
    ifNothingArrives = impl.ifNothingArrives;
    problem = impl.problem;
    finished = impl.finished;
  }

  std::string counts =
      std::format("{} packets, {}", packets(), megabytes(bytes()));
  if (const uint64_t lost = dropped(); lost > 0)
    counts += std::format(", {} lost", lost);
  if (const uint64_t refused = rejected(); refused > 0)
    counts += std::format(", {} too long for a datagram", refused);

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
  if (!ifNothingArrives.empty() && packets() == 0)
    text += " " + ifNothingArrives;
  return text;
}

void PhPcapRecorder::setApi(const PhPcapApi *api) { _impl->injected = api; }

void PhPcapRecorder::setNetworkServer(PhNetworkServer *server) {
  _impl->injectedServer = server;
}
