#include "PhPcapUdpSink.hpp"

#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhUdpSocket.hpp>
#include "PhPcapPacket.hpp"
#include "PhPcapRewriter.hpp"

#include <atomic>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <optional>

namespace {

// A name that will not resolve is not asked about for every frame.
constexpr auto kResolveRetry = std::chrono::seconds(1);

} // namespace

struct PhPcapUdpSink::Impl {
  mutable std::mutex mutex;
  std::string target = "127.0.0.1";
  std::string portMap;
  std::string problem; // of the settings
  std::string targetError;

  // A new setting is picked up by the thread that sends, so a hostname never
  // holds up whoever set it.
  std::atomic<bool> changed{true};

  // The player's thread alone.
  PhPcapDatagramParser parser;
  PhUdpSocket socket;
  bool socketOpen = false;
  std::optional<PhIpAddress> address;
  std::map<uint16_t, uint16_t> ports;
  std::chrono::steady_clock::time_point nextResolve{};

  std::atomic<uint64_t> sent{0};
  std::atomic<uint64_t> skipped{0};
  std::atomic<uint64_t> truncated{0};
  std::atomic<uint64_t> malformed{0};
  std::atomic<uint64_t> failed{0};

  void applySettings() {
    std::string host;
    std::string map;
    {
      std::lock_guard lock(mutex);
      host = target;
      map = portMap;
    }
    std::string mapProblem;
    ports = phPcapReadPortMap(map, mapProblem);
    {
      std::lock_guard lock(mutex);
      problem = mapProblem;
    }
    resolve(host);
  }

  void resolve(const std::string &host) {
    address.reset();
    nextResolve = std::chrono::steady_clock::now() + kResolveRetry;
    std::optional<PhIpAddress> found = PhIpAddress::fromString(host);
    if (!found) {
      const auto resolved = PhIpAddress::resolve(host);
      if (!resolved.empty())
        found = resolved.front();
    }
    std::string error;
    if (!found) {
      error = std::format("Cannot find the host \"{}\".", host);
    } else {
      socket.close();
      socketOpen = socket.open(found->family());
      if (socketOpen)
        address = found;
      else
        error = "Cannot open a UDP socket.";
    }
    std::lock_guard lock(mutex);
    targetError = error;
  }

  void send(const PhPcapDatagram &datagram) {
    if (changed.exchange(false))
      applySettings();
    if (!address && std::chrono::steady_clock::now() >= nextResolve) {
      std::string host;
      {
        std::lock_guard lock(mutex);
        host = target;
      }
      resolve(host);
    }
    uint16_t port = datagram.destinationPort;
    if (const auto mapped = ports.find(port); mapped != ports.end())
      port = mapped->second;
    if (!address || port == 0) {
      ++failed;
      return;
    }
    const long result = socket.sendTo(datagram.payload, datagram.size,
                                      PhEndpoint(*address, port));
    if (result < 0)
      ++failed;
    else
      ++sent;
  }
};

PhPcapUdpSink::PhPcapUdpSink() : _impl(std::make_unique<Impl>()) {}
PhPcapUdpSink::~PhPcapUdpSink() = default;

std::string PhPcapUdpSink::target() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->target;
}

void PhPcapUdpSink::setTarget(const std::string &host) {
  std::lock_guard lock(_impl->mutex);
  _impl->target = host;
  _impl->changed = true;
}

std::string PhPcapUdpSink::portMap() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->portMap;
}

void PhPcapUdpSink::setPortMap(const std::string &map) {
  std::lock_guard lock(_impl->mutex);
  _impl->portMap = map;
  _impl->changed = true;
}

PhPcapUdpSink::Stats PhPcapUdpSink::stats() const {
  return {_impl->sent, _impl->skipped, _impl->truncated, _impl->malformed,
          _impl->failed};
}

void PhPcapUdpSink::deliver(const PhPcapFrame &frame) {
  PhPcapDatagram datagram;
  switch (_impl->parser.parse(frame, datagram)) {
  case PhPcapParse::Datagram:
    _impl->send(datagram);
    break;
  case PhPcapParse::Pending:
    break;
  case PhPcapParse::NotUdp:
  case PhPcapParse::NotIp:
    ++_impl->skipped;
    break;
  case PhPcapParse::Truncated:
    ++_impl->truncated;
    break;
  case PhPcapParse::Malformed:
    ++_impl->malformed;
    break;
  }
}

void PhPcapUdpSink::reset() { _impl->parser.reset(); }

std::string PhPcapUdpSink::describe() const {
  const Stats counts = stats();
  std::string text;
  std::string host;
  std::string problem;
  std::string targetError;
  {
    std::lock_guard lock(_impl->mutex);
    host = _impl->target;
    problem = _impl->problem;
    targetError = _impl->targetError;
  }
  text = std::format("{} sent to {}.", counts.sent, host);
  if (counts.skipped > 0)
    text += std::format(" {} not UDP, skipped.", counts.skipped);
  if (counts.truncated > 0)
    text += std::format(" {} cut short by the capture.", counts.truncated);
  if (counts.malformed > 0)
    text += std::format(" {} malformed.", counts.malformed);
  if (counts.failed > 0)
    text += std::format(" {} failed to send.", counts.failed);
  if (!targetError.empty())
    text += " " + targetError;
  if (!problem.empty())
    text += " " + problem;
  return text;
}
