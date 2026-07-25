#include "PhSerialServer.hpp"
#include "PhReflection.hpp"
#include "PhSerialPort.hpp"
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace {
constexpr auto kReadTimeout = std::chrono::milliseconds(20);
}

struct PhSerialServer::Impl {
  struct Port {
    PhSerialPort port;
    PhSerialConfig config;
    std::mutex subMutex;
    std::map<Subscription, DataCallback> subscribers;
    std::jthread reader;
  };

  std::mutex mutex; // guards `ports` and `nextId`
  std::unordered_map<std::string, std::unique_ptr<Port>> ports;
  Subscription nextId = 1;

  static void readLoop(std::stop_token stop, Port *port) {
    std::string chunk;
    while (!stop.stop_requested()) {
      long n = port->port.readFor(chunk, kReadTimeout);
      if (n < 0)
        break; // device error/removed; leave subscribers idle
      if (n == 0)
        continue;
      std::vector<DataCallback> callbacks;
      {
        std::lock_guard<std::mutex> lock(port->subMutex);
        callbacks.reserve(port->subscribers.size());
        for (auto &[id, cb] : port->subscribers)
          callbacks.push_back(cb);
      }
      for (auto &cb : callbacks)
        cb(chunk);
    }
  }
};

PhSerialServer::PhSerialServer() : _impl(std::make_unique<Impl>()) {}
PhSerialServer::~PhSerialServer() { finalize(); }

bool PhSerialServer::initialize() { return true; }

void PhSerialServer::finalize() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->ports.clear(); // jthread dtor requests stop and joins each reader
}

std::vector<std::string> PhSerialServer::listPorts() {
  return PhSerialPort::listPorts();
}

PhSerialServer::Subscription
PhSerialServer::subscribe(const std::string &path, const PhSerialConfig &config,
                          DataCallback callback) {
  if (!callback)
    return 0;
  std::lock_guard<std::mutex> lock(_impl->mutex);

  auto it = _impl->ports.find(path);
  if (it == _impl->ports.end()) {
    auto port = std::make_unique<Impl::Port>();
    if (!port->port.open(path, config))
      return 0;
    port->config = config;
    Impl::Port *raw = port.get();
    it = _impl->ports.emplace(path, std::move(port)).first;
    raw->reader = std::jthread(Impl::readLoop, raw);
  } else if (it->second->config != config) {
    return 0; // already open with incompatible line settings
  }

  const Subscription id = _impl->nextId++;
  {
    std::lock_guard<std::mutex> subLock(it->second->subMutex);
    it->second->subscribers.emplace(id, std::move(callback));
  }
  return id;
}

void PhSerialServer::unsubscribe(Subscription subscription) {
  if (subscription == 0)
    return;
  std::unique_ptr<Impl::Port> dying; // destroyed after releasing the lock
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    for (auto it = _impl->ports.begin(); it != _impl->ports.end(); ++it) {
      auto &port = *it->second;
      std::size_t erased;
      {
        std::lock_guard<std::mutex> subLock(port.subMutex);
        erased = port.subscribers.erase(subscription);
      }
      if (erased == 0)
        continue;
      if (port.subscribers.empty()) {
        dying = std::move(it->second);
        _impl->ports.erase(it);
      }
      break;
    }
  }
  // dying's jthread joins here, outside the lock (the reader may take
  // subMutex).
}

bool PhSerialServer::send(const std::string &path, const std::string &data) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->ports.find(path);
  if (it == _impl->ports.end())
    return false;
  return it->second->port.write(data) == static_cast<long>(data.size());
}

// Shared serial line-setting enums, reflected once for every serial node.
PH_REGISTRATION {
  PhEnum<PhSerialParity>("SerialParity")
      .module("Phantom.Serial")
      .value("None", PhSerialParity::None)
      .value("Even", PhSerialParity::Even)
      .value("Odd", PhSerialParity::Odd);
  PhEnum<PhSerialStopBits>("SerialStopBits")
      .module("Phantom.Serial")
      .value("One", PhSerialStopBits::One)
      .value("Two", PhSerialStopBits::Two);
  PhEnum<PhSerialFlowControl>("SerialFlowControl")
      .module("Phantom.Serial")
      .value("None", PhSerialFlowControl::None)
      .value("RtsCts", PhSerialFlowControl::RtsCts)
      .value("XonXoff", PhSerialFlowControl::XonXoff);
}

PH_REGISTRATION {
  PhType<PhSerialServer>("PhSerialServer")
      .module("Phantom.Serial")
      .base_class<PhSubsystem>()
      .method("send", &PhSerialServer::send)
      .parameter_names({"path", "data"});
}
