#include "PhPcapPlayerNode.hpp"
#include "PhPcapPlayer.hpp"
#include "PhPcapUdpSink.hpp"
#include <PhGraphTransportControl.hpp>
#include <PhReflection.hpp>
#include <chrono>

namespace {
// The status holds running counts: the panel need not be told of every packet.
constexpr auto kStatusInterval = std::chrono::milliseconds(250);
} // namespace

struct PhPcapPlayerNode::Impl {
  PhPcapPlayer player;
  std::shared_ptr<PhPcapUdpSink> sink = std::make_shared<PhPcapUdpSink>();
  PhGraphTransportControl control;
  bool playOnStart = false;
  std::string lastStatus;
  std::chrono::steady_clock::time_point nextStatus{};
};

PhPcapPlayerNode::PhPcapPlayerNode() : _impl(std::make_unique<Impl>()) {
  setName("Pcap Player");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  PhGraphTransportControl::addStatusPorts(*this);
  _impl->player.setSink(_impl->sink);
}

PhPcapPlayerNode::~PhPcapPlayerNode() = default;

std::string PhPcapPlayerNode::path() const { return _impl->player.path(); }
void PhPcapPlayerNode::setPath(const std::string &path) {
  if (_impl->player.path() == path)
    return;
  _impl->player.setPath(path);
  notifyPropertyChanged("path");
}

std::string PhPcapPlayerNode::target() const { return _impl->sink->target(); }
void PhPcapPlayerNode::setTarget(const std::string &target) {
  if (_impl->sink->target() == target)
    return;
  _impl->sink->setTarget(target);
  notifyPropertyChanged("target");
}

std::string PhPcapPlayerNode::portMap() const { return _impl->sink->portMap(); }
void PhPcapPlayerNode::setPortMap(const std::string &map) {
  if (_impl->sink->portMap() == map)
    return;
  _impl->sink->setPortMap(map);
  notifyPropertyChanged("portMap");
}

std::string PhPcapPlayerNode::filter() const { return _impl->player.filter(); }
void PhPcapPlayerNode::setFilter(const std::string &filter) {
  if (_impl->player.filter() == filter)
    return;
  _impl->player.setFilter(filter);
  notifyPropertyChanged("filter");
}

bool PhPcapPlayerNode::loop() const { return _impl->player.loop(); }
void PhPcapPlayerNode::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}

double PhPcapPlayerNode::rate() const { return _impl->player.rate(); }
void PhPcapPlayerNode::setRate(double rate) {
  if (_impl->player.rate() == rate)
    return;
  _impl->player.setRate(rate);
  notifyPropertyChanged("rate");
}

bool PhPcapPlayerNode::playOnStart() const { return _impl->playOnStart; }
void PhPcapPlayerNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

std::string PhPcapPlayerNode::status() const { return _impl->player.status(); }

PhTransport *PhPcapPlayerNode::transport() { return &_impl->player; }

void PhPcapPlayerNode::onLoad() { _impl->player.open(); }
void PhPcapPlayerNode::onUnload() { _impl->player.close(); }

void PhPcapPlayerNode::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhPcapPlayerNode::onStop() { _impl->player.stop(); }

void PhPcapPlayerNode::process() {
  _impl->control.apply(*this, _impl->player);
  _impl->control.report(*this, _impl->player.playbackState(),
                        _impl->player.position());

  const auto now = std::chrono::steady_clock::now();
  if (now < _impl->nextStatus)
    return;
  _impl->nextStatus = now + kStatusInterval;
  std::string text = _impl->player.status();
  if (text != _impl->lastStatus) {
    _impl->lastStatus = std::move(text);
    notifyPropertyChanged("status");
  }
}

PH_REGISTRATION {
  PhType<PhPcapPlayerNode>("PcapPlayerNode")
      .module("Pcap")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .property(
          "path", [](const PhPcapPlayerNode &n) { return n.path(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap *.pcapng)")
      .meta(PhMeta::Description,
            "A capture, as this plugin, Wireshark or tcpdump records one "
            "(project:// works).")
      .property(
          "target", [](const PhPcapPlayerNode &n) { return n.target(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setTarget(v); })
      .meta(PhMeta::Description,
            "The host to send to: this computer unless another is named. What "
            "listens there sees this computer as the sender.")
      .property(
          "portMap", [](const PhPcapPlayerNode &n) { return n.portMap(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setPortMap(v); })
      .meta(PhMeta::Description,
            "Ports to send to instead of the captured ones, such as "
            "\"2368=12368, 2369=12369\". Empty sends each where it was going.")
      .property(
          "filter", [](const PhPcapPlayerNode &n) { return n.filter(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setFilter(v); })
      .meta(PhMeta::Description,
            "Which frames to send, as a capture filter: \"udp port 2368\". The "
            "others still take their time. Empty sends everything.")
      .property(
          "loop", [](const PhPcapPlayerNode &n) { return n.loop(); },
          [](PhPcapPlayerNode &n, bool v) { n.setLoop(v); })
      .meta(PhMeta::Description, "Play again from the start when it ends.")
      .property(
          "rate", [](const PhPcapPlayerNode &n) { return n.rate(); },
          [](PhPcapPlayerNode &n, double v) { n.setRate(v); })
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How fast: 1 is as recorded.")
      .property(
          "playOnStart",
          [](const PhPcapPlayerNode &n) { return n.playOnStart(); },
          [](PhPcapPlayerNode &n, bool v) { n.setPlayOnStart(v); })
      .readonly_property("status",
                         [](const PhPcapPlayerNode &n) { return n.status(); })
      .meta(PhMeta::Transient, true);
}
