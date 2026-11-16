#include "PhPcapFrameSink.hpp"

#include <core/PhLog.hpp>
#include "PhPcapApi.hpp"
#include "PhPcapCapture.hpp"
#include "PhPcapRewriter.hpp"

#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// An interface that will not open is not asked again for every frame.
constexpr auto kOpenRetry = std::chrono::seconds(1);
constexpr auto kRateWindow = std::chrono::seconds(1);

// Sending takes an open handle, and an open handle receives. Nothing is ever
// read from this one, so it asks for nothing and keeps next to no room for it.
constexpr const char *kReceiveNothing = "less 0";
constexpr int kSmallSnapLength = 64;
constexpr int kSmallBuffer = 64 * 1024;

std::string linkName(int linkType) {
  const char *name = pcap_datalink_val_to_name(linkType);
  return name ? name : std::to_string(linkType);
}

} // namespace

struct PhPcapFrameSink::Impl {
  const PhPcapApi *injected = nullptr;

  mutable std::mutex mutex;
  std::string device;
  std::string destinationMac;
  std::string sourceMac;
  std::string destinationIp;
  std::string sourceIp;
  std::string portMap;
  std::string settingsProblem;
  std::string openProblem;
  std::string sendProblem;
  std::string linkProblem;

  std::atomic<bool> armed{false};
  // A new setting is picked up by the thread that sends.
  std::atomic<bool> changed{true};

  // The player's thread alone.
  std::string openDevice;
  PhPcapRewriteRules rules;
  bool rulesGood = false;
  std::unique_ptr<PhPcapCapture> capture;
  Clock::time_point nextOpen{};
  std::vector<uint8_t> rewritten;
  Clock::time_point windowStart{};
  uint64_t windowBytes = 0;

  std::atomic<uint64_t> sent{0};
  std::atomic<uint64_t> rehearsed{0};
  std::atomic<uint64_t> skipped{0};
  std::atomic<uint64_t> wrongVersion{0};
  std::atomic<uint64_t> truncated{0};
  std::atomic<uint64_t> malformed{0};
  std::atomic<uint64_t> wrongLink{0};
  std::atomic<uint64_t> blocked{0};
  std::atomic<uint64_t> failed{0};
  std::atomic<double> megabits{0.0};
  std::atomic<Clock::rep> lastSentAt{0};

  void applySettings() {
    std::lock_guard lock(mutex);
    PhPcapRewriteRules next;
    std::string problem;
    const auto readMac = [&](const std::string &text, const char *what,
                             std::optional<std::array<uint8_t, 6>> &into) {
      if (text.empty())
        return;
      into = phPcapReadMac(text);
      if (!into && problem.empty())
        problem = std::format("{} \"{}\" is not a MAC address.", what, text);
    };
    const auto readIp = [&](const std::string &text, const char *what,
                            std::optional<PhIpAddress> &into) {
      if (text.empty())
        return;
      into = PhIpAddress::fromString(text);
      if (!into && problem.empty())
        problem = std::format("{} \"{}\" is not an IP address.", what, text);
    };
    readMac(destinationMac, "Destination MAC", next.destinationMac);
    readMac(sourceMac, "Source MAC", next.sourceMac);
    readIp(destinationIp, "Destination IP", next.destinationIp);
    readIp(sourceIp, "Source IP", next.sourceIp);
    next.ports = phPcapReadPortMap(portMap, problem);

    rules = std::move(next);
    rulesGood = problem.empty();
    settingsProblem = problem;
    if (device != openDevice) {
      capture.reset();
      openDevice = device;
      nextOpen = {};
      openProblem.clear();
      linkProblem.clear();
    }
  }

  void ensureOpen() {
    if (capture || openDevice.empty() || Clock::now() < nextOpen)
      return;
    nextOpen = Clock::now() + kOpenRetry;
    std::string why;
    const PhPcapApi *api = injected ? injected : phPcapLiveApi(why);
    std::unique_ptr<PhPcapCapture> opened;
    if (api) {
      opened = std::make_unique<PhPcapCapture>(*api);
      PhPcapCapture::Settings settings;
      settings.device = openDevice;
      settings.filter = kReceiveNothing;
      settings.snapLength = kSmallSnapLength;
      settings.bufferBytes = kSmallBuffer;
      if (!opened->open(settings, why))
        opened.reset();
    }
    capture = std::move(opened);
    std::lock_guard lock(mutex);
    // Once, not once a second for as long as it goes on.
    if (!why.empty() && why != openProblem)
      PH_LOG_WARN("pcap: {}", why);
    openProblem = why;
  }

  void noteRate(size_t bytes) {
    const auto now = Clock::now();
    lastSentAt = now.time_since_epoch().count();
    // A long gap is not part of the rate: it starts again from here.
    if (now - windowStart >= kRateWindow * 2) {
      windowStart = now;
      windowBytes = 0;
    }
    windowBytes += bytes;
    if (now - windowStart >= kRateWindow) {
      const double seconds =
          std::chrono::duration<double>(now - windowStart).count();
      megabits = double(windowBytes) * 8.0 / seconds / 1e6;
      windowStart = now;
      windowBytes = 0;
    }
  }

  double currentMegabits() const {
    const auto last = Clock::time_point(Clock::duration(lastSentAt.load()));
    return Clock::now() - last < kRateWindow * 2 ? megabits.load() : 0.0;
  }
};

PhPcapFrameSink::PhPcapFrameSink() : _impl(std::make_unique<Impl>()) {}
PhPcapFrameSink::~PhPcapFrameSink() = default;

namespace {
template <typename Impl>
void setField(Impl &impl, std::string Impl::*field, const std::string &value) {
  std::lock_guard lock(impl.mutex);
  impl.*field = value;
  impl.changed = true;
}
template <typename Impl>
std::string getField(const Impl &impl, std::string Impl::*field) {
  std::lock_guard lock(impl.mutex);
  return impl.*field;
}
} // namespace

std::string PhPcapFrameSink::device() const {
  return getField(*_impl, &Impl::device);
}
void PhPcapFrameSink::setDevice(const std::string &device) {
  setField(*_impl, &Impl::device, device);
}
std::string PhPcapFrameSink::destinationMac() const {
  return getField(*_impl, &Impl::destinationMac);
}
void PhPcapFrameSink::setDestinationMac(const std::string &mac) {
  setField(*_impl, &Impl::destinationMac, mac);
}
std::string PhPcapFrameSink::sourceMac() const {
  return getField(*_impl, &Impl::sourceMac);
}
void PhPcapFrameSink::setSourceMac(const std::string &mac) {
  setField(*_impl, &Impl::sourceMac, mac);
}
std::string PhPcapFrameSink::destinationIp() const {
  return getField(*_impl, &Impl::destinationIp);
}
void PhPcapFrameSink::setDestinationIp(const std::string &address) {
  setField(*_impl, &Impl::destinationIp, address);
}
std::string PhPcapFrameSink::sourceIp() const {
  return getField(*_impl, &Impl::sourceIp);
}
void PhPcapFrameSink::setSourceIp(const std::string &address) {
  setField(*_impl, &Impl::sourceIp, address);
}
std::string PhPcapFrameSink::portMap() const {
  return getField(*_impl, &Impl::portMap);
}
void PhPcapFrameSink::setPortMap(const std::string &map) {
  setField(*_impl, &Impl::portMap, map);
}

bool PhPcapFrameSink::armed() const { return _impl->armed; }
void PhPcapFrameSink::setArmed(bool armed) { _impl->armed = armed; }

void PhPcapFrameSink::setApi(const PhPcapApi *api) { _impl->injected = api; }

void PhPcapFrameSink::close() {
  _impl->capture.reset();
  _impl->openDevice.clear();
  _impl->changed = true;
}

PhPcapFrameSink::Stats PhPcapFrameSink::stats() const {
  const Impl &impl = *_impl;
  return {impl.sent,         impl.rehearsed, impl.skipped,
          impl.wrongVersion, impl.truncated, impl.malformed,
          impl.wrongLink,    impl.blocked,   impl.failed};
}

void PhPcapFrameSink::deliver(const PhPcapFrame &frame) {
  Impl &impl = *_impl;
  if (impl.changed.exchange(false))
    impl.applySettings();
  if (!impl.rulesGood) {
    ++impl.blocked;
    return;
  }

  switch (phPcapRewrite(frame, impl.rules, impl.rewritten)) {
  case PhPcapRewrite::Send:
    break;
  case PhPcapRewrite::NotUdp:
  case PhPcapRewrite::Control:
    ++impl.skipped;
    return;
  case PhPcapRewrite::WrongVersion:
    ++impl.wrongVersion;
    return;
  case PhPcapRewrite::Truncated:
    ++impl.truncated;
    return;
  case PhPcapRewrite::Malformed:
    ++impl.malformed;
    return;
  }

  // Opened even for a rehearsal: whether the interface will do is part of what
  // a rehearsal is for.
  impl.ensureOpen();
  if (impl.capture && frame.linkType != impl.capture->linkType()) {
    ++impl.wrongLink;
    std::lock_guard lock(impl.mutex);
    if (impl.linkProblem.empty())
      impl.linkProblem = std::format(
          "This capture is {} and the interface {}: none of it can be sent.",
          linkName(frame.linkType), linkName(impl.capture->linkType()));
    return;
  }

  if (!impl.armed) {
    ++impl.rehearsed;
    return;
  }
  if (!impl.capture) {
    ++impl.failed;
    return;
  }
  if (impl.capture->send(impl.rewritten.data(), impl.rewritten.size())) {
    ++impl.sent;
    impl.noteRate(impl.rewritten.size());
  } else {
    ++impl.failed;
    std::lock_guard lock(impl.mutex);
    impl.sendProblem = impl.capture->error();
  }
}

std::string PhPcapFrameSink::describe() const {
  const Impl &impl = *_impl;
  const Stats counts = stats();
  std::string device;
  std::string settingsProblem;
  std::string openProblem;
  std::string sendProblem;
  std::string linkProblem;
  {
    std::lock_guard lock(impl.mutex);
    device = impl.device;
    settingsProblem = impl.settingsProblem;
    openProblem = impl.openProblem;
    sendProblem = impl.sendProblem;
    linkProblem = impl.linkProblem;
  }

  std::string text;
  if (!settingsProblem.empty())
    text = std::format("Sending nothing: {}", settingsProblem);
  else if (device.empty())
    text = "Choose an interface to send on.";
  else if (!openProblem.empty())
    text = openProblem;
  else if (impl.armed)
    text = std::format("Armed on {}: {} frames sent, {:.1f} Mbit/s.", device,
                       counts.sent, impl.currentMegabits());
  else
    text = std::format("Not armed: {} frames would have gone out on {}.",
                       counts.rehearsed, device);

  if (!impl.armed && counts.sent > 0)
    text += std::format(" {} were sent while armed.", counts.sent);
  if (!linkProblem.empty())
    text += " " + linkProblem;
  if (counts.skipped > 0)
    text += std::format(" {} not sent, not being UDP or being DHCP.",
                        counts.skipped);
  if (counts.wrongVersion > 0)
    text += std::format(" {} are of the other IP version than the address "
                        "given, and were not sent.",
                        counts.wrongVersion);
  if (counts.truncated > 0)
    text += std::format(" {} cut short by the capture.", counts.truncated);
  if (counts.malformed > 0)
    text += std::format(" {} malformed.", counts.malformed);
  if (counts.failed > 0) {
    text += std::format(" {} failed to send.", counts.failed);
    if (!sendProblem.empty())
      text += " " + sendProblem;
  }
  return text;
}
