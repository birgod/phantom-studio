#include "graph/nodes/network/PhTuioSendNode.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "graph/PhGraphPort.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"

#include <optional>
#include <vector>

namespace {

constexpr int64_t kAgainNs = 1'000'000'000;

} // namespace

struct PhTuioSendNode::Impl {
  std::string host = "127.0.0.1";
  int port = kPhTuioPort;
  PhTuioProfile profile = PhTuioProfile::Cursors;
  std::string source = "PhantomStudio";
  PhTuioArea area;

  PhUdpSocket socket;
  PhEndpoint target;
  bool ready = false;
  std::optional<PhTuioWriter> writer; // while it runs
  int sequence = 0; // of the last frame, also of the runs before
  uint64_t seen = 0;
  int64_t sentNs = 0;

  bool send(const std::vector<PhTuioThing> &things) {
    sentNs = PhHostClock::now();
    bool ok = true;
    for (const std::string &packet : writer->frame(things, sentNs))
      ok = socket.sendTo(packet.data(), packet.size(), target) ==
               static_cast<long>(packet.size()) &&
           ok;
    sequence = writer->sequence();
    return ok;
  }

  // Of another kind, or by another name, they are others: those told of so
  // far are gone.
  void startWriter() {
    if (writer && ready)
      send({});
    writer.emplace(profile, source, sequence);
    sentNs = 0;
  }
};

PhTuioSendNode::PhTuioSendNode() : _impl(std::make_unique<Impl>()) {
  setName("TUIO Send");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("frame", "objectFrame");
  addOutput("success", "bool");
  addExecOutput("sent");
  addExecOutput("failed");
}

PhTuioSendNode::~PhTuioSendNode() = default;

const std::string &PhTuioSendNode::host() const { return _impl->host; }
void PhTuioSendNode::setHost(const std::string &host) {
  _impl->host = host;
  notifyPropertyChanged("host");
}
int PhTuioSendNode::port() const { return _impl->port; }
void PhTuioSendNode::setPort(int port) {
  _impl->port = port;
  notifyPropertyChanged("port");
}
PhTuioProfile PhTuioSendNode::profile() const { return _impl->profile; }
void PhTuioSendNode::setProfile(PhTuioProfile profile) {
  if (_impl->profile == profile)
    return;
  _impl->profile = profile;
  if (_impl->writer)
    _impl->startWriter();
  notifyPropertyChanged("profile");
}
const std::string &PhTuioSendNode::source() const { return _impl->source; }
void PhTuioSendNode::setSource(const std::string &source) {
  if (_impl->source == source)
    return;
  _impl->source = source;
  if (_impl->writer)
    _impl->startWriter();
  notifyPropertyChanged("source");
}
PhVector2f PhTuioSendNode::areaMin() const { return _impl->area.min; }
void PhTuioSendNode::setAreaMin(const PhVector2f &corner) {
  _impl->area.min = corner;
  notifyPropertyChanged("areaMin");
}
PhVector2f PhTuioSendNode::areaMax() const { return _impl->area.max; }
void PhTuioSendNode::setAreaMax(const PhVector2f &corner) {
  _impl->area.max = corner;
  notifyPropertyChanged("areaMax");
}

void PhTuioSendNode::onStart() {
  PhGraphNode::onStart();
  _impl->ready = false;
  _impl->writer.reset();
  _impl->seen = 0;
  PhIpAddress ip;
  if (auto literal = PhIpAddress::fromString(_impl->host)) {
    ip = *literal;
  } else {
    const auto resolved = PhIpAddress::resolve(_impl->host);
    if (resolved.empty()) {
      PH_LOG_WARN("TUIO Send: cannot find the host '{}'", _impl->host);
      return;
    }
    ip = resolved.front();
  }
  _impl->target = PhEndpoint(ip, static_cast<uint16_t>(_impl->port));
  _impl->ready = _impl->socket.open(ip.family());
  _impl->startWriter();
}

void PhTuioSendNode::onStop() {
  if (_impl->ready && _impl->writer)
    _impl->send({});
  _impl->writer.reset();
  _impl->socket.close();
  _impl->ready = false;
  PhGraphNode::onStop();
}

void PhTuioSendNode::process() {
  if (!_impl->ready || !_impl->writer)
    return;
  const auto *input = findInput("frame");
  const uint64_t revision = input->revision();
  const bool isNew = revision != _impl->seen;
  if (!isNew && PhHostClock::now() - _impl->sentNs < kAgainNs)
    return;
  _impl->seen = revision;

  std::vector<PhTuioThing> things;
  if (const auto frame = input->value().getAs<PhObjectFrame>())
    for (const PhTrackedObject &object : frame->objects)
      if (const auto thing = _impl->area.thing(object))
        things.push_back(*thing);
  const bool ok = _impl->send(things);
  findOutput("success")->setValue(ok);
  trigger(ok ? "sent" : "failed");
}

PH_REGISTRATION {
  PhEnum<PhTuioProfile>("TuioProfile")
      .module("Graph")
      .value("Cursors", PhTuioProfile::Cursors)
      .value("Objects", PhTuioProfile::Objects)
      .value("Blobs", PhTuioProfile::Blobs);

  using N = PhTuioSendNode;
  PhType<N>("TuioSendNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "TUIO Send")
      .typeMeta(PhMeta::Description,
                "Sends what an Object Sensor follows by TUIO, as a touch frame "
                "or a camera tracker would.")
      .property("host", &N::host, &N::setHost)
      .meta(PhMeta::Description, "Where to send: an address or a host name.")
      .property("port", &N::port, &N::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The UDP port the other listens on: 3333 as a rule.")
      .property("profile", &N::profile, &N::setProfile)
      .meta(PhMeta::Description,
            "What they are sent as: Cursors (fingers), Objects (markers, each "
            "by the number that is its label) or Blobs (with their size).")
      .property("source", &N::source, &N::setSource)
      .meta(PhMeta::Description,
            "What the sender calls itself, as a name or name@address. Empty: "
            "nothing.")
      .property("areaMin", &N::areaMin, &N::setAreaMin)
      .meta(PhMeta::Description,
            "x and z, in metres, of the surface's top-left corner.")
      .property("areaMax", &N::areaMax, &N::setAreaMax)
      .meta(PhMeta::Description,
            "x and z of its bottom-right corner. What is beside the surface "
            "is not sent.");
}
