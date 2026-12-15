#include "PhPcapPlayerNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphTransportControl.hpp>
#include "PhPcapDeviceList.hpp"
#include "PhPcapFrameSink.hpp"
#include "PhPcapGraphSink.hpp"
#include "PhPcapPlayer.hpp"
#include "PhPcapUdpSink.hpp"

#include <chrono>

namespace {
// The status holds running counts: the panel need not be told of every packet.
constexpr auto kStatusInterval = std::chrono::milliseconds(250);
} // namespace

struct PhPcapPlayerNode::Impl {
  PhPcapPlayer player;
  std::shared_ptr<PhPcapUdpSink> sink = std::make_shared<PhPcapUdpSink>();
  std::shared_ptr<PhPcapFrameSink> frames = std::make_shared<PhPcapFrameSink>();
  // In front of whichever of the two sends: the graph hears every output.
  std::shared_ptr<PhPcapGraphSink> graph = std::make_shared<PhPcapGraphSink>();
  PhPcapDeviceList devices;
  PhPcapOutput output = PhPcapOutput::Socket;
  PhGraphTransportControl control;
  bool playOnStart = false;
  uint64_t lastChoices = 0;
  std::string lastStatus;
  std::chrono::steady_clock::time_point nextStatus{};
};

PhPcapPlayerNode::PhPcapPlayerNode() : _impl(std::make_unique<Impl>()) {
  setName("Pcap Player");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  PhGraphTransportControl::addStatusPorts(*this);
  addOutput("data", "string");
  addExecOutput("played");
  _impl->graph->setNext(_impl->sink);
  _impl->player.setSink(_impl->graph);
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
  _impl->frames->setPortMap(map);
  notifyPropertyChanged("portMap");
}

PhPcapOutput PhPcapPlayerNode::output() const { return _impl->output; }
void PhPcapPlayerNode::setOutput(PhPcapOutput output) {
  if (_impl->output == output)
    return;
  // Arming is for one interface output at a time, not for coming back to.
  setArmed(false);
  _impl->output = output;
  if (output == PhPcapOutput::Interface) {
    _impl->graph->setNext(_impl->frames);
    _impl->devices.refresh();
  } else if (output == PhPcapOutput::Socket) {
    _impl->graph->setNext(_impl->sink);
  } else {
    _impl->graph->setNext(nullptr);
  }
  notifyPropertyChanged("output");
}

std::string PhPcapPlayerNode::device() const { return _impl->frames->device(); }
void PhPcapPlayerNode::setDevice(const std::string &device) {
  if (_impl->frames->device() == device)
    return;
  // Armed for one network is not armed for another.
  setArmed(false);
  _impl->frames->setDevice(device);
  notifyPropertyChanged("interface");
}

// Nothing is asked of Npcap for a node that is not going to use it.
std::string PhPcapPlayerNode::deviceChoices() const {
  return _impl->output == PhPcapOutput::Interface
             ? _impl->devices.choices(_impl->frames->device())
             : std::string("\tChoose an interface");
}

bool PhPcapPlayerNode::armed() const { return _impl->frames->armed(); }
void PhPcapPlayerNode::setArmed(bool armed) {
  // Only for what it means something for.
  if (armed && _impl->output != PhPcapOutput::Interface)
    return;
  if (_impl->frames->armed() == armed)
    return;
  _impl->frames->setArmed(armed);
  notifyPropertyChanged("armed");
}

std::string PhPcapPlayerNode::destinationMac() const {
  return _impl->frames->destinationMac();
}
void PhPcapPlayerNode::setDestinationMac(const std::string &mac) {
  if (_impl->frames->destinationMac() == mac)
    return;
  _impl->frames->setDestinationMac(mac);
  notifyPropertyChanged("destinationMac");
}

std::string PhPcapPlayerNode::sourceMac() const {
  return _impl->frames->sourceMac();
}
void PhPcapPlayerNode::setSourceMac(const std::string &mac) {
  if (_impl->frames->sourceMac() == mac)
    return;
  _impl->frames->setSourceMac(mac);
  notifyPropertyChanged("sourceMac");
}

std::string PhPcapPlayerNode::destinationIp() const {
  return _impl->frames->destinationIp();
}
void PhPcapPlayerNode::setDestinationIp(const std::string &address) {
  if (_impl->frames->destinationIp() == address)
    return;
  _impl->frames->setDestinationIp(address);
  notifyPropertyChanged("destinationIp");
}

std::string PhPcapPlayerNode::sourceIp() const {
  return _impl->frames->sourceIp();
}
void PhPcapPlayerNode::setSourceIp(const std::string &address) {
  if (_impl->frames->sourceIp() == address)
    return;
  _impl->frames->setSourceIp(address);
  notifyPropertyChanged("sourceIp");
}

PhPcapFrameSink &PhPcapPlayerNode::frameSink() { return *_impl->frames; }
PhPcapDeviceList &PhPcapPlayerNode::devices() { return _impl->devices; }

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

void PhPcapPlayerNode::onLoad() {
  _impl->player.open();
  // So the choices are ready by the time a panel shows them.
  if (_impl->output == PhPcapOutput::Interface)
    _impl->devices.refresh();
}

void PhPcapPlayerNode::onUnload() {
  setArmed(false);
  _impl->player.close();
  _impl->frames->close();
}

void PhPcapPlayerNode::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhPcapPlayerNode::onStop() {
  setArmed(false);
  _impl->player.stop();
}

void PhPcapPlayerNode::process() {
  _impl->control.apply(*this, _impl->player);
  _impl->control.report(*this, _impl->player.playbackState(),
                        _impl->player.position());

  // A pulse with every step that played something, so the same bytes twice are
  // heard twice.
  if (std::string played = _impl->graph->take(); !played.empty()) {
    findOutput("data")->setValue(PhVariant(std::move(played)));
    trigger("played");
  }

  if (const uint64_t revision = _impl->devices.revision();
      revision != _impl->lastChoices) {
    _impl->lastChoices = revision;
    notifyPropertyChanged("interface");
  }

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
  // Stored in projects by name, so new values are appended, never inserted.
  PhEnum<PhPcapOutput>("PcapOutput")
      .module("Pcap")
      .value("Socket", PhPcapOutput::Socket)
      .value("Interface", PhPcapOutput::Interface)
      .value("Graph", PhPcapOutput::Graph);

  constexpr int kSocket = static_cast<int>(PhPcapOutput::Socket);
  constexpr int kInterface = static_cast<int>(PhPcapOutput::Interface);

  PhType<PhPcapPlayerNode>("PcapPlayerNode")
      .module("Pcap")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .method("deviceChoices", &PhPcapPlayerNode::deviceChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "path", [](const PhPcapPlayerNode &n) { return n.path(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap *.pcapng)")
      .meta(PhMeta::Description,
            "A capture, as this plugin, Wireshark or tcpdump records one "
            "(project:// works).")
      .property("output", &PhPcapPlayerNode::output,
                &PhPcapPlayerNode::setOutput)
      .meta(PhMeta::Description,
            "Socket sends the datagrams from an ordinary socket. Interface "
            "puts the frames onto a network interface, for equipment that "
            "needs them as they were. Graph sends nothing: the payloads only "
            "come out of the data pin, for a Serial Write or a TCP Client. "
            "They come out of it with the other two as well.")
      .property(
          "interface", [](const PhPcapPlayerNode &n) { return n.device(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setDevice(v); })
      .meta("options_method", "deviceChoices")
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description, "The network interface to send on.")
      .property(
          "armed", [](const PhPcapPlayerNode &n) { return n.armed(); },
          [](PhPcapPlayerNode &n, bool v) { n.setArmed(v); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "Really send onto the network. Off, frames are only counted, and "
            "the status says what would have gone. Never saved, and a scene "
            "that stops turns it off.")
      .property(
          "destinationMac",
          [](const PhPcapPlayerNode &n) { return n.destinationMac(); },
          [](PhPcapPlayerNode &n, const std::string &v) {
            n.setDestinationMac(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "The receiver's MAC address (aa:bb:cc:dd:ee:ff). A capture made on "
            "the computer receiving has that computer's, which nothing else "
            "will accept. Empty keeps what was recorded; multicast and "
            "broadcast always keep it.")
      .property(
          "sourceMac", [](const PhPcapPlayerNode &n) { return n.sourceMac(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setSourceMac(v); })
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "Empty keeps what was recorded, which stands in for the original "
            "sender. Give another if the original is on this network too: two "
            "senders of one address confuse its switches.")
      .property(
          "destinationIp",
          [](const PhPcapPlayerNode &n) { return n.destinationIp(); },
          [](PhPcapPlayerNode &n, const std::string &v) {
            n.setDestinationIp(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "The receiver's IP address. Empty keeps what was recorded; "
            "multicast and broadcast always keep it.")
      .property(
          "sourceIp", [](const PhPcapPlayerNode &n) { return n.sourceIp(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setSourceIp(v); })
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description, "Empty keeps what was recorded.")
      .property(
          "target", [](const PhPcapPlayerNode &n) { return n.target(); },
          [](PhPcapPlayerNode &n, const std::string &v) { n.setTarget(v); })
      .meta(PhMeta::EditorVisibleWhen, "output")
      .meta(PhMeta::EditorVisibleEquals, kSocket)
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
