#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The packets of MQTT 3.1.1 (OASIS, 2014), as a client writes and reads them.
// Nothing here touches the network.

struct PhMqttMessage {
  std::string topic;
  std::string payload; // any bytes
  int qos = 0;         // 0: at most once; 1: at least once
  // Published: the broker keeps it for who subscribes later. Received: it is
  // one that was kept, rather than one published just now.
  bool retain = false;

  bool operator==(const PhMqttMessage &) const = default;
};

enum class PhMqttPacketType : uint8_t {
  Connect = 1,
  Connack = 2,
  Publish = 3,
  Puback = 4,
  Subscribe = 8,
  Suback = 9,
  Unsubscribe = 10,
  Unsuback = 11,
  Pingreq = 12,
  Pingresp = 13,
  Disconnect = 14,
};

// What follows a packet's length, and the first byte split in two.
struct PhMqttPacket {
  PhMqttPacketType type = PhMqttPacketType::Connect;
  uint8_t flags = 0;
  std::string body;
};

struct PhMqttConnect {
  std::string clientId;
  std::string user; // empty: none
  std::optional<std::string> password;
  bool cleanSession = true;
  uint16_t keepAlive = 0; // seconds; 0: none
  std::optional<PhMqttMessage> will;
};

using PhMqttSubscriptions = std::vector<std::pair<std::string, int>>; // qos

std::string phMqttConnect(const PhMqttConnect &connect);
// `id` is written with QoS 1 only; `again` for one sent before on this session.
std::string phMqttPublish(const PhMqttMessage &message, uint16_t id = 0,
                          bool again = false);
std::string phMqttPuback(uint16_t id);
std::string phMqttSubscribe(uint16_t id, const PhMqttSubscriptions &filters);
std::string phMqttUnsubscribe(uint16_t id,
                              const std::vector<std::string> &filters);
// One with nothing in it: Pingreq, Disconnect.
std::string phMqttEmpty(PhMqttPacketType type);

struct PhMqttPublished {
  PhMqttMessage message;
  uint16_t id = 0; // to be answered with a Puback, with QoS 1
};
// Nothing when it is malformed, or of QoS 2, which this client never asks for.
std::optional<PhMqttPublished> phMqttReadPublish(const PhMqttPacket &packet);
// The packet id a Puback, Suback or Unsuback starts with; 0 when it has none.
uint16_t phMqttReadId(const PhMqttPacket &packet);

// Why it cannot be published to, or subscribed to; empty when it can.
std::string phMqttTopicError(std::string_view topic);
std::string phMqttFilterError(std::string_view filter);

// Whether all that `narrow` takes, `wide` takes too: "a/#" covers "a/+/b". A
// topic is a filter that takes only itself, so this is also whether `wide`
// takes a topic.
bool phMqttCovers(std::string_view wide, std::string_view narrow);
