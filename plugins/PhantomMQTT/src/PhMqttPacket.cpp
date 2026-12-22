#include "PhMqttPacket.hpp"

#include <core/PhCharset.hpp>

#include <algorithm>
#include <format>

namespace {

constexpr size_t kLongestText = 65535;

void put16(std::string &out, size_t value) {
  out += static_cast<char>(value >> 8 & 0xFF);
  out += static_cast<char>(value & 0xFF);
}

// Texts and a will's bytes: their length first. Cut at what the length can
// say; topics are checked before (phMqttTopicError).
void putText(std::string &out, std::string_view text) {
  text = text.substr(0, kLongestText);
  put16(out, text.size());
  out += text;
}

size_t get16(std::string_view bytes, size_t at) {
  return static_cast<size_t>(static_cast<uint8_t>(bytes[at])) << 8 |
         static_cast<uint8_t>(bytes[at + 1]);
}

std::string packet(PhMqttPacketType type, int flags, std::string_view body) {
  std::string out;
  out.reserve(body.size() + 5);
  out += static_cast<char>(static_cast<int>(type) << 4 | flags);
  // Seven bits a byte, the lowest first.
  size_t left = body.size();
  do {
    const size_t digit = left % 128;
    left /= 128;
    out += static_cast<char>(digit | (left > 0 ? 0x80 : 0));
  } while (left > 0);
  out += body;
  return out;
}

std::string textError(std::string_view text, const char *what) {
  if (text.empty())
    return std::format("A {} cannot be empty.", what);
  if (text.size() > kLongestText)
    return std::format("The {} is too long.", what);
  if (!phIsValidUtf8(text) || text.find('\0') != std::string_view::npos)
    return std::format("The {} is not text.", what);
  return {};
}

// The next level of `rest`, which is left without it. False past the last.
bool nextLevel(std::string_view &rest, bool &more, std::string_view &level) {
  if (!more)
    return false;
  const size_t slash = rest.find('/');
  level = rest.substr(0, slash);
  more = slash != std::string_view::npos;
  rest = more ? rest.substr(slash + 1) : std::string_view();
  return true;
}

} // namespace

std::string phMqttConnect(const PhMqttConnect &c) {
  std::string body;
  putText(body, "MQTT");
  body += '\x04'; // 3.1.1
  int flags = c.cleanSession ? 0x02 : 0;
  if (c.will)
    flags |= 0x04 | c.will->qos << 3 | (c.will->retain ? 0x20 : 0);
  if (!c.user.empty())
    flags |= 0x80 | (c.password ? 0x40 : 0); // a password only with a user
  body += static_cast<char>(flags);
  put16(body, c.keepAlive);
  putText(body, c.clientId);
  if (c.will) {
    putText(body, c.will->topic);
    putText(body, c.will->payload);
  }
  if (!c.user.empty()) {
    putText(body, c.user);
    if (c.password)
      putText(body, *c.password);
  }
  return packet(PhMqttPacketType::Connect, 0, body);
}

std::string phMqttPublish(const PhMqttMessage &m, uint16_t id, bool again) {
  std::string body;
  body.reserve(m.topic.size() + m.payload.size() + 4);
  putText(body, m.topic);
  if (m.qos > 0)
    put16(body, id);
  body += m.payload;
  return packet(PhMqttPacketType::Publish,
                (again && m.qos > 0 ? 0x08 : 0) | m.qos << 1 |
                    (m.retain ? 0x01 : 0),
                body);
}

std::string phMqttPuback(uint16_t id) {
  std::string body;
  put16(body, id);
  return packet(PhMqttPacketType::Puback, 0, body);
}

std::string phMqttSubscribe(uint16_t id, const PhMqttSubscriptions &filters) {
  std::string body;
  put16(body, id);
  for (const auto &[filter, qos] : filters) {
    putText(body, filter);
    body += static_cast<char>(qos);
  }
  return packet(PhMqttPacketType::Subscribe, 0x02, body);
}

std::string phMqttUnsubscribe(uint16_t id,
                              const std::vector<std::string> &filters) {
  std::string body;
  put16(body, id);
  for (const auto &filter : filters)
    putText(body, filter);
  return packet(PhMqttPacketType::Unsubscribe, 0x02, body);
}

std::string phMqttEmpty(PhMqttPacketType type) { return packet(type, 0, {}); }

std::optional<PhMqttPublished> phMqttReadPublish(const PhMqttPacket &p) {
  PhMqttPublished out;
  out.message.qos = p.flags >> 1 & 3;
  out.message.retain = p.flags & 1;
  if (p.type != PhMqttPacketType::Publish || out.message.qos > 1 ||
      p.body.size() < 2)
    return std::nullopt;
  size_t at = 2 + get16(p.body, 0);
  if (at > p.body.size())
    return std::nullopt;
  out.message.topic = p.body.substr(2, at - 2);
  if (out.message.qos > 0) {
    if (at + 2 > p.body.size())
      return std::nullopt;
    out.id = static_cast<uint16_t>(get16(p.body, at));
    at += 2;
  }
  out.message.payload = p.body.substr(at);
  return out;
}

uint16_t phMqttReadId(const PhMqttPacket &p) {
  return p.body.size() < 2 ? uint16_t{0}
                           : static_cast<uint16_t>(get16(p.body, 0));
}

std::string phMqttTopicError(std::string_view topic) {
  if (auto why = textError(topic, "topic"); !why.empty())
    return why;
  if (topic.find_first_of("+#") != std::string_view::npos)
    return std::format("'{}' has a wildcard: only a subscription can.", topic);
  return {};
}

std::string phMqttFilterError(std::string_view filter) {
  if (auto why = textError(filter, "topic"); !why.empty())
    return why;
  if (filter.starts_with("$share/"))
    return "Shared subscriptions ($share) are not supported.";
  std::string_view rest = filter;
  std::string_view level;
  for (bool more = true; nextLevel(rest, more, level);) {
    if (level.find_first_of("+#") == std::string_view::npos)
      continue;
    if (level.size() > 1)
      return std::format("'{}': a wildcard stands for a whole level (a/+/b).",
                         filter);
    if (level == "#" && more)
      return std::format("'{}': # can only be the last level.", filter);
  }
  return {};
}

bool phMqttCovers(std::string_view wide, std::string_view narrow) {
  // A broker's own topics ($SYS/...) are not for wildcards that start one.
  if (narrow.starts_with('$') && !wide.starts_with('$'))
    return false;
  bool moreWide = true;
  bool moreNarrow = true;
  std::string_view w;
  std::string_view n;
  while (nextLevel(wide, moreWide, w)) {
    if (w == "#")
      return true; // "a/#" takes "a" too
    if (!nextLevel(narrow, moreNarrow, n) || n == "#" || (w != "+" && w != n))
      return false;
  }
  return !moreNarrow;
}
