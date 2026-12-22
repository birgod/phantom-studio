#include "network/PhNetworkServer.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhSocketPlatform.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct PhNetworkServer::Impl {
  struct Entry {
    uint32_t events;
    ReadyCallback callback;
  };

  std::mutex mutex;
  std::unordered_map<PhSocket::Handle, Entry> entries;
  PhSignal<PhOpenUrlRequest> openUrlRequested;
  std::jthread thread;
  std::atomic<bool> running{false};

  // Self-wake: a loopback UDP socket kept in the poll set. Writing to it makes
  // the blocking poll() return at once, so config changes and shutdown take
  // effect immediately rather than after a poll timeout. (WSAPoll only accepts
  // sockets, so this uses UDP rather than a pipe for cross-platform parity.)
  std::unique_ptr<PhUdpSocket> wake;
  PhEndpoint wakeAddress;
  PhUdpSocket waker;

  // A multicast group on one of this computer's networks, joined once for all
  // who want it.
  struct UdpGroup {
    PhIpAddress group;
    PhIpAddress local;
    PhUdpSocket *joined = nullptr;
    std::unordered_set<UdpSubscription> subscribers;
  };
  struct UdpBinding {
    std::unique_ptr<PhUdpSocket> socket;
    std::unordered_map<UdpSubscription, DatagramCallback> subscribers;
    // Sockets that receive nothing, for more groups than `socket` may have.
    std::vector<std::unique_ptr<PhUdpSocket>> joiners;
    std::vector<UdpGroup> groups;

    PhUdpSocket *join(const PhIpAddress &group, const PhIpAddress &local) {
      if (socket->joinMulticast(group, local))
        return socket.get();
#ifdef __linux__
      // Linux counts groups by the socket, but gives a bound socket what any
      // socket of this computer joined (IP_MULTICAST_ALL).
      for (const auto &joiner : joiners)
        if (joiner->joinMulticast(group, local))
          return joiner.get();
      auto another = std::make_unique<PhUdpSocket>();
      if (another->joinMulticast(group, local))
        return joiners.emplace_back(std::move(another)).get();
#endif
      return nullptr;
    }
  };
  std::mutex udpMutex;
  std::unordered_map<uint16_t, UdpBinding> udpBindings;
  std::unordered_map<UdpSubscription, uint16_t> subToPort;
  std::atomic<uint64_t> nextSubscription{1};

  void signalWake() {
    const char byte = 0;
    waker.sendTo(&byte, 1, wakeAddress);
  }

  void run() {
    while (running.load()) {
      std::vector<std::pair<PhSocket::Handle, Entry>> snapshot;
      {
        std::lock_guard<std::mutex> lock(mutex);
        snapshot.assign(entries.begin(), entries.end());
      }

      PhSocketPoller poller;
      for (const auto &[handle, entry] : snapshot) {
        poller.add(handle, entry.events);
      }
      const PhSocket::Handle wakeHandle = wake->handle();
      poller.add(wakeHandle, PhSocketPoller::Read);

      // ⚠️ Never without a limit. The wake is one UDP datagram, which is not
      // promised to arrive: loopback drops them under load. Waiting for ever,
      // one lost at the wrong moment left finalize() joining this thread for
      // good -- a test passed and then hung in the engine's shutdown, once in
      // some hundred runs under load. Losing a wake now costs this long, and no
      // more.
      constexpr int kLongestSleepMs = 100;
      std::vector<PhSocketPoller::Entry> ready;
      if (poller.poll(kLongestSleepMs, ready) <= 0) {
        continue;
      }

      for (const auto &r : ready) {
        if (r.handle == wakeHandle) {
          char drain[64];
          PhEndpoint from;
          while (wake->receiveFrom(drain, sizeof(drain), from) > 0) {
          }
          continue;
        }
        for (const auto &[handle, entry] : snapshot) {
          if (handle == r.handle) {
            if (entry.callback) {
              entry.callback(r.events);
            }
            break;
          }
        }
      }
    }
  }
};

PhNetworkServer::PhNetworkServer() : _impl(std::make_unique<Impl>()) {}
PhNetworkServer::~PhNetworkServer() { finalize(); }

bool PhNetworkServer::initialize() {
  phnet::ensureInit();

  _impl->wake = std::make_unique<PhUdpSocket>();
  if (!_impl->wake->bind(PhEndpoint(PhIpAddress::loopback(), 0))) {
    _impl->wake.reset();
    return false;
  }
  _impl->wake->setBlocking(false);
  _impl->wakeAddress = _impl->wake->localEndpoint();
  _impl->waker.open();

  _impl->running = true;
  _impl->thread = std::jthread([this] { _impl->run(); });
  PH_LOG_INFO("PhNetworkServer initialized");
  return true;
}

void PhNetworkServer::finalize() {
  if (!_impl->running.exchange(false)) {
    return;
  }
  _impl->signalWake();
  if (_impl->thread.joinable()) {
    _impl->thread.join();
  }
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->entries.clear();
  }
  {
    std::lock_guard<std::mutex> lock(_impl->udpMutex);
    _impl->udpBindings.clear();
    _impl->subToPort.clear();
  }
  _impl->wake.reset();
  PH_LOG_INFO("PhNetworkServer finalized");
}

void PhNetworkServer::watch(PhSocket::Handle handle, uint32_t events,
                            ReadyCallback callback) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->entries[handle] = {events, std::move(callback)};
  }
  _impl->signalWake();
}

void PhNetworkServer::unwatch(PhSocket::Handle handle) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->entries.erase(handle);
  }
  _impl->signalWake();
}

PhNetworkServer::UdpSubscription
PhNetworkServer::subscribeUdp(uint16_t port, DatagramCallback callback) {
  std::lock_guard<std::mutex> lock(_impl->udpMutex);
  auto &binding = _impl->udpBindings[port];
  if (!binding.socket) {
    auto socket = std::make_unique<PhUdpSocket>();
    if (!socket->bind(PhEndpoint(PhIpAddress::any(), port))) {
      _impl->udpBindings.erase(port);
      return 0;
    }
    socket->setBlocking(false);
    // Lights and scanners send hundreds of datagrams at once, and the usual
    // buffer holds some 150.
    socket->setReceiveBuffer(4 << 20);
    const PhSocket::Handle handle = socket->handle();
    binding.socket = std::move(socket);
    watch(handle, PhSocketPoller::Read,
          [this, port](uint32_t) { drainUdp(port); });
  }
  const UdpSubscription id = _impl->nextSubscription++;
  binding.subscribers[id] = std::move(callback);
  _impl->subToPort[id] = port;
  return id;
}

void PhNetworkServer::unsubscribeUdp(UdpSubscription subscription) {
  PhSocket::Handle toUnwatch = PhSocket::InvalidHandle;
  {
    std::lock_guard<std::mutex> lock(_impl->udpMutex);
    auto portIt = _impl->subToPort.find(subscription);
    if (portIt == _impl->subToPort.end()) {
      return;
    }
    const uint16_t port = portIt->second;
    _impl->subToPort.erase(portIt);

    auto bindingIt = _impl->udpBindings.find(port);
    if (bindingIt == _impl->udpBindings.end()) {
      return;
    }
    bindingIt->second.subscribers.erase(subscription);
    std::erase_if(bindingIt->second.groups, [&](Impl::UdpGroup &group) {
      group.subscribers.erase(subscription);
      if (!group.subscribers.empty())
        return false;
      group.joined->leaveMulticast(group.group, group.local);
      return true;
    });
    if (bindingIt->second.subscribers.empty()) {
      if (bindingIt->second.socket) {
        toUnwatch = bindingIt->second.socket->handle();
      }
      _impl->udpBindings.erase(bindingIt);
    }
  }
  if (toUnwatch != PhSocket::InvalidHandle) {
    unwatch(toUnwatch);
  }
}

bool PhNetworkServer::joinUdpMulticast(UdpSubscription subscription,
                                       const PhIpAddress &group,
                                       const PhIpAddress &local) {
  std::lock_guard<std::mutex> lock(_impl->udpMutex);
  const auto port = _impl->subToPort.find(subscription);
  if (port == _impl->subToPort.end())
    return false;
  auto &binding = _impl->udpBindings.at(port->second);
  const auto same = [&](const Impl::UdpGroup &g) {
    return g.group == group && g.local == local;
  };
  auto it = std::find_if(binding.groups.begin(), binding.groups.end(), same);
  if (it == binding.groups.end()) {
    PhUdpSocket *joined = binding.join(group, local);
    if (!joined)
      return false;
    it = binding.groups.insert(it, {group, local, joined, {}});
  }
  it->subscribers.insert(subscription);
  return true;
}

void PhNetworkServer::drainUdp(uint16_t port) {
  // Runs on the network thread. Holds udpMutex across dispatch so a subscriber
  // cannot be torn down mid-callback; callbacks must therefore be short and
  // must not call (un)subscribe.
  std::lock_guard<std::mutex> lock(_impl->udpMutex);
  auto it = _impl->udpBindings.find(port);
  if (it == _impl->udpBindings.end() || !it->second.socket) {
    return;
  }
  PhUdpSocket *socket = it->second.socket.get();
  char buffer[65536];
  PhEndpoint from;
  long n;
  while ((n = socket->receiveFrom(buffer, sizeof(buffer), from)) > 0) {
    const std::string data(buffer, static_cast<size_t>(n));
    for (auto &[id, callback] : it->second.subscribers) {
      if (callback) {
        callback(data, from);
      }
    }
  }
}

void PhNetworkServer::requestOpenUrl(std::string url, std::string reason) {
  PhEngine::instance().post(
      [this, request = PhOpenUrlRequest{std::move(url), std::move(reason)}] {
        if (_impl->openUrlRequested.empty())
          PH_LOG_INFO("{}: open {} in a browser on this machine",
                      request.reason, request.url);
        else
          _impl->openUrlRequested.notify(request);
      });
}

PhSignal<PhOpenUrlRequest> &PhNetworkServer::openUrlRequested() {
  return _impl->openUrlRequested;
}

PH_REGISTRATION {
  PhType<PhOpenUrlRequest>("OpenUrlRequest")
      .module("Network")
      .constructor<>()
      .property("url", &PhOpenUrlRequest::url)
      .meta(PhMeta::Description, "The page to open.")
      .property("reason", &PhOpenUrlRequest::reason)
      .meta(PhMeta::Description, "What it is for, for the person.");

  PhType<PhNetworkServer>("NetworkServer")
      .module("Network")
      .base<PhSubsystem>()
      // A page to open in the person's browser (a sign-in), on the main
      // thread.
      .signal("openUrlRequested", &PhNetworkServer::openUrlRequested)
      .method("requestOpenUrl", &PhNetworkServer::requestOpenUrl)
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "Asks the front end to open a page in the person's browser; with "
            "nobody listening it is logged.");
}
