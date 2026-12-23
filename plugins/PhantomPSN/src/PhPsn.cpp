#include "PhPsn.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>

namespace {

constexpr uint16_t kDataPacket = 0x6755;
constexpr uint16_t kInfoPacket = 0x6756;
constexpr uint16_t kOldDataPacket = 0x6754;

// In both kinds of packet.
constexpr uint16_t kHeader = 0;

constexpr uint16_t kDataTrackers = 1;
constexpr uint16_t kInfoSystem = 1;
constexpr uint16_t kInfoTrackers = 2;
constexpr uint16_t kInfoTrackerName = 0;

constexpr uint16_t kPosition = 0;
constexpr uint16_t kVelocity = 1;
constexpr uint16_t kOrientation = 2;
constexpr uint16_t kValidity = 3;
constexpr uint16_t kAcceleration = 4;
constexpr uint16_t kTarget = 5;
constexpr uint16_t kTimestamp = 6;

// The protocol allows 1500 bytes; this much is a whole datagram on an Ethernet
// without being cut in two on the way.
constexpr size_t kMostBytes = 1472;
// The packet's own chunk, its header and the list's.
constexpr size_t kFrameBytes = 4 + 4 + 12 + 4;
constexpr size_t kMostNameBytes = 255;
constexpr size_t kMostPackets = 255;

uint64_t number(std::string_view bytes) {
  uint64_t value = 0;
  for (size_t i = bytes.size(); i-- > 0;)
    value = value << 8 | static_cast<uint8_t>(bytes[i]);
  return value;
}

void put(std::string &out, uint64_t value, int bytes) {
  for (int i = 0; i < bytes; ++i)
    out.push_back(static_cast<char>(value >> (8 * i) & 0xFF));
}

struct Chunk {
  uint16_t id = 0;
  std::string_view data;
};

// The next chunk of `rest`, which moves past it.
std::optional<Chunk> take(std::string_view &rest) {
  if (rest.size() < 4)
    return std::nullopt;
  const auto header = static_cast<uint32_t>(number(rest.substr(0, 4)));
  const size_t length = header >> 16 & 0x7FFF;
  if (rest.size() - 4 < length)
    return std::nullopt;
  const Chunk chunk{static_cast<uint16_t>(header & 0xFFFF),
                    rest.substr(4, length)};
  rest.remove_prefix(4 + length);
  return chunk;
}

std::string chunkOf(uint16_t id, std::string_view data, bool holdsChunks) {
  std::string out;
  out.reserve(4 + data.size());
  put(out,
      id | static_cast<uint32_t>(data.size() & 0x7FFF) << 16 |
          (holdsChunks ? 0x80000000u : 0u),
      4);
  out += data;
  return out;
}

std::optional<float> readFloat(std::string_view data, size_t at = 0) {
  if (data.size() < at + 4)
    return std::nullopt;
  const auto value =
      std::bit_cast<float>(static_cast<uint32_t>(number(data.substr(at, 4))));
  return std::isfinite(value) ? std::optional(value) : std::nullopt;
}

std::optional<PhVector3f> readVector(std::string_view data) {
  const auto x = readFloat(data, 0);
  const auto y = readFloat(data, 4);
  const auto z = readFloat(data, 8);
  if (!x || !y || !z)
    return std::nullopt;
  return PhVector3f(*x, *y, *z);
}

void putFloat(std::string &out, float value) {
  put(out, std::bit_cast<uint32_t>(value), 4);
}

void putVector(std::string &out, uint16_t id,
               const std::optional<PhVector3f> &value) {
  if (!value)
    return;
  std::string data;
  putFloat(data, value->x());
  putFloat(data, value->y());
  putFloat(data, value->z());
  out += chunkOf(id, data, false);
}

// A name as it may be written with a zero at its end, or be nothing but those.
std::string readName(std::string_view data) {
  data = data.substr(0, data.find('\0'));
  std::string name(data);
  std::erase_if(name, [](char c) { return static_cast<uint8_t>(c) < 0x20; });
  return name;
}

std::string_view nameToSend(std::string_view name) {
  if (name.size() <= kMostNameBytes)
    return name;
  // Not in the middle of a letter of several bytes.
  size_t end = kMostNameBytes;
  while (end > 0 && (static_cast<uint8_t>(name[end]) & 0xC0) == 0x80)
    --end;
  return name.substr(0, end);
}

std::optional<PhPsnHeader> readHeader(std::string_view data) {
  if (data.size() < 12)
    return std::nullopt;
  PhPsnHeader header;
  header.timestampUs = number(data.substr(0, 8));
  header.versionHigh = static_cast<uint8_t>(data[8]);
  header.versionLow = static_cast<uint8_t>(data[9]);
  header.frameId = static_cast<uint8_t>(data[10]);
  header.packets = std::max<int>(1, static_cast<uint8_t>(data[11]));
  return header;
}

PhPsnTracker readTracker(const Chunk &chunk) {
  PhPsnTracker tracker;
  tracker.id = chunk.id;
  std::string_view rest = chunk.data;
  while (const auto field = take(rest))
    switch (field->id) {
    case kPosition:
      tracker.position = readVector(field->data);
      break;
    case kVelocity:
      tracker.velocity = readVector(field->data);
      break;
    case kOrientation:
      tracker.orientation = readVector(field->data);
      break;
    case kValidity:
      tracker.validity = readFloat(field->data);
      break;
    case kAcceleration:
      tracker.acceleration = readVector(field->data);
      break;
    case kTarget:
      tracker.target = readVector(field->data);
      break;
    case kTimestamp:
      if (field->data.size() >= 8)
        tracker.timestampUs = number(field->data.substr(0, 8));
      break;
    default:
      break;
    }
  return tracker;
}

std::string trackerChunk(const PhPsnTracker &tracker) {
  std::string data;
  putVector(data, kPosition, tracker.position);
  putVector(data, kVelocity, tracker.velocity);
  putVector(data, kOrientation, tracker.orientation);
  if (tracker.validity) {
    std::string value;
    putFloat(value, *tracker.validity);
    data += chunkOf(kValidity, value, false);
  }
  putVector(data, kAcceleration, tracker.acceleration);
  putVector(data, kTarget, tracker.target);
  if (tracker.timestampUs) {
    std::string value;
    put(value, *tracker.timestampUs, 8);
    data += chunkOf(kTimestamp, value, false);
  }
  return chunkOf(static_cast<uint16_t>(tracker.id), data, true);
}

// The trackers' chunks shared out among packets with `room` for them each. One
// at least: an empty list says that there is none.
std::vector<std::string> shareOut(const std::vector<std::string> &chunks,
                                  size_t room) {
  std::vector<std::string> lists(1);
  for (const auto &chunk : chunks) {
    if (!lists.back().empty() && lists.back().size() + chunk.size() > room) {
      if (lists.size() == kMostPackets)
        break;
      lists.emplace_back();
    }
    lists.back() += chunk;
  }
  return lists;
}

std::string headerChunk(const PhPsnHeader &header) {
  std::string data;
  put(data, header.timestampUs, 8);
  put(data, static_cast<uint64_t>(header.versionHigh), 1);
  put(data, static_cast<uint64_t>(header.versionLow), 1);
  put(data, static_cast<uint64_t>(header.frameId), 1);
  put(data, static_cast<uint64_t>(header.packets), 1);
  return chunkOf(kHeader, data, false);
}

} // namespace

std::optional<PhPsnPacket> phPsnRead(std::string_view datagram) {
  PhPsnPacket packet;
  if ((datagram.size() >= 2 &&
       number(datagram.substr(0, 2)) == kOldDataPacket) ||
      datagram.starts_with("<PSN>")) {
    packet.kind = PhPsnPacket::Kind::Old;
    packet.header.versionHigh = 1;
    return packet;
  }
  const auto root = take(datagram);
  if (!root || (root->id != kDataPacket && root->id != kInfoPacket))
    return std::nullopt;
  const bool isData = root->id == kDataPacket;
  packet.kind = isData ? PhPsnPacket::Kind::Data : PhPsnPacket::Kind::Info;
  bool headed = false;
  std::string_view rest = root->data;
  while (const auto chunk = take(rest)) {
    if (chunk->id == kHeader) {
      const auto header = readHeader(chunk->data);
      if (!header)
        return std::nullopt;
      packet.header = *header;
      headed = true;
    } else if (isData && chunk->id == kDataTrackers) {
      std::string_view list = chunk->data;
      while (const auto tracker = take(list))
        packet.trackers.push_back(readTracker(*tracker));
    } else if (!isData && chunk->id == kInfoSystem) {
      packet.system = readName(chunk->data);
    } else if (!isData && chunk->id == kInfoTrackers) {
      std::string_view list = chunk->data;
      while (const auto tracker = take(list)) {
        std::string_view fields = tracker->data;
        while (const auto field = take(fields))
          if (field->id == kInfoTrackerName)
            packet.names.emplace_back(tracker->id, readName(field->data));
      }
    }
  }
  if (!headed)
    return std::nullopt;
  return packet;
}

std::vector<std::string>
phPsnWriteData(PhPsnHeader header, const std::vector<PhPsnTracker> &trackers) {
  std::vector<std::string> chunks;
  chunks.reserve(trackers.size());
  for (const auto &tracker : trackers)
    chunks.push_back(trackerChunk(tracker));
  const auto lists = shareOut(chunks, kMostBytes - kFrameBytes);
  header.packets = static_cast<int>(lists.size());
  std::vector<std::string> packets;
  packets.reserve(lists.size());
  for (const auto &list : lists)
    packets.push_back(chunkOf(
        kDataPacket, headerChunk(header) + chunkOf(kDataTrackers, list, true),
        true));
  return packets;
}

std::vector<std::string>
phPsnWriteInfo(PhPsnHeader header, std::string_view system,
               const std::map<int, std::string> &names) {
  const std::string systemChunk =
      chunkOf(kInfoSystem, nameToSend(system), false);
  std::vector<std::string> chunks;
  chunks.reserve(names.size());
  for (const auto &[id, name] : names)
    chunks.push_back(chunkOf(static_cast<uint16_t>(id),
                             chunkOf(kInfoTrackerName, nameToSend(name), false),
                             true));
  const auto lists =
      shareOut(chunks, kMostBytes - kFrameBytes - systemChunk.size());
  header.packets = static_cast<int>(lists.size());
  std::vector<std::string> packets;
  packets.reserve(lists.size());
  for (const auto &list : lists)
    packets.push_back(chunkOf(kInfoPacket,
                              headerChunk(header) + systemChunk +
                                  chunkOf(kInfoTrackers, list, true),
                              true));
  return packets;
}

PhQuaternionf phPsnRotation(const PhVector3f &orientation) {
  const float angle = orientation.norm();
  if (!(angle > 1e-9f))
    return PhQuaternionf::Identity();
  return PhQuaternionf(orientation / angle, angle);
}

PhVector3f phPsnOrientation(const PhQuaternionf &rotation) {
  const Eigen::AngleAxisf turn(rotation.toEigen().normalized());
  return PhVector3f(Eigen::Vector3f(turn.axis() * turn.angle()));
}

PhPsnTrackerKey::PhPsnTrackerKey(std::string_view text) {
  const size_t from = text.find_first_not_of(" \t\r");
  if (from == std::string_view::npos)
    return;
  text = text.substr(from, text.find_last_not_of(" \t\r") - from + 1);
  int value = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (error == std::errc() && end == text.data() + text.size() && value >= 0 &&
      value <= kPhPsnMostTrackerId)
    id = value;
  else
    name = text;
}
