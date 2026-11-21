#include "scene/graph/nodes/network/PhObjectOscSendNode.hpp"

#include "core/PhLog.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhOsc.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <sstream>
#include <vector>

namespace {

// A datagram over this goes in pieces, and a piece can be lost.
constexpr size_t kLargestPacket = 1400;

} // namespace

struct PhObjectOscSendNode::Impl {
  std::string host = "127.0.0.1";
  int port = 9000;
  std::string address = "/object";
  std::string arguments = "{id} {x} {z} {vx} {vz}";
  bool normalized = false;
  PhVector2f areaMin = PhVector2f(0.0f, 0.0f);
  PhVector2f areaMax = PhVector2f(1.0f, 1.0f);

  PhUdpSocket socket;
  PhEndpoint target;
  bool ready = false;
  uint64_t seen = 0;
};

PhObjectOscSendNode::PhObjectOscSendNode() : _impl(std::make_unique<Impl>()) {
  setName("Object OSC Send");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frame", "objectFrame");
  addOutput("success", "bool");
  addExecOutput("sent");
  addExecOutput("failed");
}

PhObjectOscSendNode::~PhObjectOscSendNode() = default;

#define PH_OBJECT_OSC(Type, Name, SetType, member, property)                   \
  Type PhObjectOscSendNode::get##Name() const { return _impl->member; }        \
  void PhObjectOscSendNode::set##Name(SetType given) {                         \
    _impl->member = given;                                                     \
    notifyPropertyChanged(property);                                           \
  }
PH_OBJECT_OSC(const std::string &, Host, const std::string &, host, "host")
PH_OBJECT_OSC(int, Port, int, port, "port")
PH_OBJECT_OSC(const std::string &, Address, const std::string &, address,
              "address")
PH_OBJECT_OSC(const std::string &, Arguments, const std::string &, arguments,
              "arguments")
PH_OBJECT_OSC(bool, Normalized, bool, normalized, "normalized")
PH_OBJECT_OSC(PhVector2f, AreaMin, const PhVector2f &, areaMin, "areaMin")
PH_OBJECT_OSC(PhVector2f, AreaMax, const PhVector2f &, areaMax, "areaMax")
#undef PH_OBJECT_OSC

void PhObjectOscSendNode::onStart() {
  _impl->ready = false;
  PhIpAddress ip;
  if (auto literal = PhIpAddress::fromString(_impl->host)) {
    ip = *literal;
  } else {
    const auto resolved = PhIpAddress::resolve(_impl->host);
    if (resolved.empty()) {
      PH_LOG_WARN("Object OSC Send: cannot find the host '{}'", _impl->host);
      return;
    }
    ip = resolved.front();
  }
  _impl->target = PhEndpoint(ip, static_cast<uint16_t>(_impl->port));
  _impl->ready = _impl->socket.open(ip.family());
}

void PhObjectOscSendNode::onStop() {
  _impl->socket.close();
  _impl->ready = false;
}

void PhObjectOscSendNode::process() {
  const auto frame = findInput("frame")->value().getAs<PhObjectFrame>();
  if (!frame || !_impl->ready || _impl->address.empty() ||
      _impl->address.front() != '/')
    return;

  // Across the area, on an axis: a position, or a length that has no offset.
  const float spanX = _impl->areaMax.x() - _impl->areaMin.x();
  const float spanZ = _impl->areaMax.y() - _impl->areaMin.y();
  const bool scaled = _impl->normalized && spanX != 0.0f && spanZ != 0.0f;
  const auto atX = [&](float x) {
    return scaled ? (x - _impl->areaMin.x()) / spanX : x;
  };
  const auto atZ = [&](float z) {
    return scaled ? (z - _impl->areaMin.y()) / spanZ : z;
  };
  const auto acrossX = [&](float x) { return scaled ? x / spanX : x; };
  const auto acrossZ = [&](float z) { return scaled ? z / spanZ : z; };

  std::vector<std::string> words;
  {
    std::istringstream stream(_impl->arguments);
    std::string word;
    while (stream >> word)
      words.push_back(word);
  }

  std::vector<PhOscMessage> messages;
  messages.reserve(frame->objects.size());
  for (const PhTrackedObject &object : frame->objects) {
    PhOscMessage message;
    message.address = _impl->address;
    for (const std::string &word : words) {
      if (word == "{id}")
        message.arguments.emplace_back(object.id);
      else if (word == "{x}")
        message.arguments.emplace_back(atX(object.position.x()));
      else if (word == "{z}")
        message.arguments.emplace_back(atZ(object.position.z()));
      else if (word == "{vx}")
        message.arguments.emplace_back(acrossX(object.velocity.x()));
      else if (word == "{vz}")
        message.arguments.emplace_back(acrossZ(object.velocity.z()));
      else if (word == "{width}")
        message.arguments.emplace_back(acrossX(object.width));
      else if (word == "{depth}")
        message.arguments.emplace_back(acrossZ(object.depth));
      else if (word == "{height}")
        message.arguments.emplace_back(object.height);
      else if (word == "{motion}")
        message.arguments.emplace_back(static_cast<int>(object.motion));
      else if (word == "{seen}")
        message.arguments.emplace_back(object.seen);
      else if (word == "{age}")
        message.arguments.emplace_back(object.age);
      else if (word == "{zone}")
        message.arguments.emplace_back(object.zone);
      else if (word == "{u}")
        message.arguments.emplace_back(object.spot.x());
      else if (word == "{v}")
        message.arguments.emplace_back(object.spot.y());
      else if (word == "{dwell}")
        message.arguments.emplace_back(object.dwell);
      else if (word == "{dwelling}")
        message.arguments.emplace_back(object.dwelling);
      else if (word == "{label}")
        message.arguments.emplace_back(object.label);
      else if (word == "{score}")
        message.arguments.emplace_back(object.score);
      else if (word == "{yaw}")
        message.arguments.emplace_back(object.yaw);
      else
        for (PhVariant &value : phOscParseArguments(word))
          message.arguments.push_back(std::move(value));
    }
    messages.push_back(std::move(message));
  }

  // Bundles of what fits in one datagram.
  bool ok = true;
  const auto sendPacket = [&](std::span<const PhOscMessage> part) {
    const std::string packet = phOscEncodeBundle(part);
    ok = _impl->socket.sendTo(packet.data(), packet.size(), _impl->target) ==
             static_cast<long>(packet.size()) &&
         ok;
  };
  size_t begin = 0;
  while (begin < messages.size()) {
    size_t end = begin + 1;
    while (
        end < messages.size() &&
        phOscEncodeBundle(std::span(messages).subspan(begin, end + 1 - begin))
                .size() <= kLargestPacket)
      ++end;
    sendPacket(std::span(messages).subspan(begin, end - begin));
    begin = end;
  }
  findOutput("success")->setValue(ok);
  if (!messages.empty())
    trigger(ok ? "sent" : "failed");
}

PH_REGISTRATION {
  PhType<PhObjectOscSendNode>("ObjectOscSendNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Object OSC Send"))
      .property(
          "host", [](const PhObjectOscSendNode &n) { return n.getHost(); },
          [](PhObjectOscSendNode &n, const std::string &v) { n.setHost(v); })
      .meta(PhMeta::Description, "Where to send: an address or a host name.")
      .property("port", &PhObjectOscSendNode::getPort,
                &PhObjectOscSendNode::setPort)
      .property(
          "address",
          [](const PhObjectOscSendNode &n) { return n.getAddress(); },
          [](PhObjectOscSendNode &n, const std::string &v) { n.setAddress(v); })
      .meta(PhMeta::Description, "The OSC address of each message: /object.")
      .property(
          "arguments",
          [](const PhObjectOscSendNode &n) { return n.getArguments(); },
          [](PhObjectOscSendNode &n, const std::string &v) {
            n.setArguments(v);
          })
      .meta(PhMeta::Description,
            "What is in a message, as words: {id} {x} {z} {vx} {vz} {width} "
            "{depth} {height} {motion} {seen} {age}, and of its zone {zone} "
            "{u} {v} {dwell} {dwelling}, and of what it is {label} {score} "
            "{yaw}. Anything else goes as it is.")
      .property("normalized", &PhObjectOscSendNode::getNormalized,
                &PhObjectOscSendNode::setNormalized)
      .meta(PhMeta::Description,
            "Positions, speeds and sizes as parts of the area, 0 to 1.")
      .property("areaMin", &PhObjectOscSendNode::getAreaMin,
                &PhObjectOscSendNode::setAreaMin)
      .meta(PhMeta::Description, "x and z of the corner that is 0, 0.")
      .property("areaMax", &PhObjectOscSendNode::getAreaMax,
                &PhObjectOscSendNode::setAreaMax)
      .meta(PhMeta::Description, "x and z of the corner that is 1, 1.");
}
