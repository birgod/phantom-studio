#include "graph/nodes/network/PhOscReceiveNode.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhOsc.hpp"
#include "reflection/PhReflection.hpp"

#include <mutex>
#include <vector>

namespace {
// Messages kept between two steps; a flood beyond it keeps the newest.
constexpr size_t kMaxPending = 4096;
} // namespace

struct PhOscReceiveNode::Impl {
  int port = 9000;
  std::string address;
  bool learn = false;
  PhNetworkServer *injected = nullptr;

  std::mutex mutex;
  std::string pattern; // what the network thread matches against
  std::vector<PhOscMessage> pending;
  bool warned = false;

  // Tells the network thread what is wanted now: all of it while learning.
  // What came for another address is not this one's.
  void listen() {
    std::lock_guard lock(mutex);
    pattern = learn ? std::string() : address;
    std::erase_if(pending, [this](const PhOscMessage &message) {
      return !phOscMatch(pattern, message.address);
    });
  }

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
};

PhOscReceiveNode::PhOscReceiveNode() : _impl(std::make_unique<Impl>()) {
  setName("OSC Receive");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value");
  addOutput("arguments", "string");
  addOutput("address", "string");
  addOutput("count", "number");
  addExecOutput("received");
}

PhOscReceiveNode::~PhOscReceiveNode() = default;

int PhOscReceiveNode::port() const { return _impl->port; }
void PhOscReceiveNode::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  notifyPropertyChanged("port");
}

const std::string &PhOscReceiveNode::address() const { return _impl->address; }
void PhOscReceiveNode::setAddress(const std::string &pattern) {
  if (_impl->address == pattern)
    return;
  _impl->address = pattern;
  _impl->listen();
  notifyPropertyChanged("address");
}

bool PhOscReceiveNode::learn() const { return _impl->learn; }
void PhOscReceiveNode::setLearn(bool learn) {
  if (_impl->learn == learn)
    return;
  _impl->learn = learn;
  if (learn) {
    // The next message: not one that is waiting already.
    std::lock_guard lock(_impl->mutex);
    _impl->pending.clear();
  }
  _impl->listen();
  notifyPropertyChanged("learn");
}

void PhOscReceiveNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhOscReceiveNode::onStart() {
  PhNetworkServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::instance().findSubsystem<PhNetworkServer>();
  if (!server)
    return;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pending.clear();
  }
  _impl->listen();
  _impl->server = server;
  Impl *impl = _impl.get();
  _impl->subscription = server->subscribeUdp(
      static_cast<uint16_t>(_impl->port),
      [impl](const std::string &data, const PhEndpoint &) {
        std::vector<PhOscMessage> messages;
        std::string error;
        const bool ok = phOscDecode(data, messages, &error);
        std::lock_guard lock(impl->mutex);
        if (!ok && !impl->warned) {
          impl->warned = true;
          PH_LOG_WARN("OSC Receive: a packet on port {} is not OSC: {}",
                      impl->port, error);
        }
        for (auto &message : messages)
          if (phOscMatch(impl->pattern, message.address))
            impl->pending.push_back(std::move(message));
        if (impl->pending.size() > kMaxPending)
          impl->pending.erase(impl->pending.begin(),
                              impl->pending.end() - kMaxPending);
      });
  if (!_impl->subscription)
    PH_LOG_WARN("OSC Receive: cannot listen on UDP port {}", _impl->port);
}

void PhOscReceiveNode::onStop() {
  PhNetworkServer *server = _impl->server;
  const auto subscription = _impl->subscription;
  _impl->server = nullptr;
  _impl->subscription = 0;
  if (server && subscription)
    server->unsubscribeUdp(subscription);
}

void PhOscReceiveNode::process() {
  std::vector<PhOscMessage> messages;
  {
    std::lock_guard lock(_impl->mutex);
    messages.swap(_impl->pending);
  }
  if (_impl->learn && !messages.empty()) {
    setAddress(messages.front().address);
    setLearn(false);
    std::erase_if(messages, [this](const PhOscMessage &message) {
      return !phOscMatch(_impl->address, message.address);
    });
  }
  findOutput("count")->setValue(static_cast<int64_t>(messages.size()));
  if (messages.empty())
    return;
  const PhOscMessage &last = messages.back();
  findOutput("value")->setValue(
      last.arguments.empty() ? PhVariant() : last.arguments.front());
  findOutput("arguments")
      ->setValue(PhVariant(phOscFormatArguments(last.arguments)));
  findOutput("address")->setValue(PhVariant(last.address));
  trigger("received");
}

PH_REGISTRATION {
  PhType<PhOscReceiveNode>("OscReceiveNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "OSC Receive")
      .property("port", &PhOscReceiveNode::port, &PhOscReceiveNode::setPort)
      .meta(PhMeta::Description, "The UDP port to listen on.")
      .property("learn", &PhOscReceiveNode::learn, &PhOscReceiveNode::setLearn)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Turn on, then move the control on the other side: the node takes "
            "on the address of the next message. Works while the graph runs.")
      .property("address", &PhOscReceiveNode::address,
                &PhOscReceiveNode::setAddress)
      .meta(PhMeta::Description,
            "Which messages: an OSC address or pattern (/fader/*, "
            "/{left,right}/x). Empty takes every message.");
}
