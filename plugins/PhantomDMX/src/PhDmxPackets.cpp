#include "PhDmxPackets.hpp"

#include <core/PhCharset.hpp>

#include <algorithm>
#include <charconv>
#include <format>
#include <set>
#include <string_view>

namespace {

void put16(std::string &out, int v) {
  out.push_back(static_cast<char>(v >> 8 & 0xFF));
  out.push_back(static_cast<char>(v & 0xFF));
}

void put32(std::string &out, uint32_t v) {
  put16(out, static_cast<int>(v >> 16));
  put16(out, static_cast<int>(v & 0xFFFF));
}

void putLevels(std::string &out, const PhDmxUniverse &levels) {
  out.append(reinterpret_cast<const char *>(levels.data()), levels.size());
}

// An ACN layer starts with its length to the end of the packet, under flags.
class Layer {
public:
  Layer(std::string &out, uint32_t vector) : _out(out), _at(out.size()) {
    put16(out, 0);
    put32(out, vector);
  }
  // For DMP, whose vector is a byte.
  explicit Layer(std::string &out) : _out(out), _at(out.size()) {
    put16(out, 0);
  }
  void end() {
    const size_t length = 0x7000 | (_out.size() - _at);
    _out[_at] = static_cast<char>(length >> 8);
    _out[_at + 1] = static_cast<char>(length & 0xFF);
  }

private:
  std::string &_out;
  size_t _at;
};

void putPreamble(std::string &out) {
  put16(out, 0x0010);
  put16(out, 0);
  out.append("ASC-E1.17\0\0\0", 12);
}

// 64 bytes with a null at the end, not cut inside a character.
void putName(std::string &out, const std::string &name) {
  size_t length = std::min<size_t>(name.size(), 63);
  while (length > 0 && length < name.size() &&
         (static_cast<uint8_t>(name[length]) & 0xC0) == 0x80)
    --length;
  out.append(name, 0, length);
  out.append(64 - length, '\0');
}

void putId(std::string &out, const PhSacnSource &source) {
  out.append(reinterpret_cast<const char *>(source.id.data()),
             source.id.size());
}

} // namespace

namespace {

int at8(const std::string &packet, size_t at) {
  return static_cast<uint8_t>(packet[at]);
}
int at16(const std::string &packet, size_t at) {
  return at8(packet, at) << 8 | at8(packet, at + 1);
}
int at32(const std::string &packet, size_t at) {
  return at16(packet, at) << 16 | at16(packet, at + 2);
}

constexpr std::string_view kArtNetId("Art-Net\0", 8);

bool isArtNet(const std::string &packet, int opcode) {
  return packet.size() >= 10 && packet.starts_with(kArtNetId) &&
         (at8(packet, 8) | at8(packet, 9) << 8) == opcode;
}

// Fixed-width text of an Art-Net packet, always with a null at the end.
void putText(std::string &out, std::string_view text, size_t width) {
  text = text.substr(0, width - 1);
  while (!phIsValidUtf8(text))
    text.remove_suffix(1);
  out += text;
  out.append(width - text.size(), '\0');
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
    text.remove_suffix(1);
  return text;
}

bool readNumber(std::string_view text, int &number) {
  text = trimmed(text);
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), number);
  return error == std::errc() && end == text.data() + text.size() &&
         !text.empty();
}

// Enough for a wall of pixels; more is a slip of the finger.
constexpr size_t kMostUniverses = 512;

} // namespace

const char *phDmxNameOf(PhDmxProtocol protocol) {
  switch (protocol) {
  case PhDmxProtocol::ArtNet:
    return "Art-Net";
  case PhDmxProtocol::Sacn:
    return "sACN";
  case PhDmxProtocol::UsbPro:
    return "DMX USB Pro";
  }
  return "";
}

int phDmxFirstUniverse(PhDmxProtocol protocol) {
  return protocol == PhDmxProtocol::Sacn ? 1 : 0;
}

int phDmxLastUniverse(PhDmxProtocol protocol) {
  return protocol == PhDmxProtocol::ArtNet ? 32767 : 63999;
}

std::string phArtDmxPacket(int universe, uint8_t sequence,
                           const PhDmxUniverse &levels) {
  std::string out("Art-Net\0", 8);
  out.push_back(0x00); // OpDmx, 0x5000, little endian
  out.push_back(0x50);
  put16(out, 14); // protocol
  out.push_back(static_cast<char>(sequence));
  out.push_back(0); // physical port: informative
  out.push_back(static_cast<char>(universe & 0xFF));
  out.push_back(static_cast<char>(universe >> 8 & 0x7F));
  put16(out, kPhDmxChannels);
  putLevels(out, levels);
  return out;
}

std::string phSacnDataPacket(const PhSacnSource &source, int universe,
                             uint8_t sequence, const PhDmxUniverse &levels,
                             bool last) {
  std::string out;
  out.reserve(638);
  putPreamble(out);
  Layer root(out, 0x00000004); // VECTOR_ROOT_E131_DATA
  putId(out, source);
  Layer framing(out, 0x00000002); // VECTOR_E131_DATA_PACKET
  putName(out, source.name);
  out.push_back(static_cast<char>(std::clamp(source.priority, 0, 200)));
  put16(out, 0); // not synchronized
  out.push_back(static_cast<char>(sequence));
  out.push_back(last ? 0x40 : 0x00);
  put16(out, universe);
  Layer dmp(out);
  out.push_back(0x02);                    // VECTOR_DMP_SET_PROPERTY
  out.push_back(static_cast<char>(0xA1)); // address and data type
  put16(out, 0);                          // first property
  put16(out, 1);                          // increment
  put16(out, kPhDmxChannels + 1);
  out.push_back(0); // start code: levels
  putLevels(out, levels);
  dmp.end();
  framing.end();
  root.end();
  return out;
}

std::vector<std::string>
phSacnDiscoveryPackets(const PhSacnSource &source,
                       const std::vector<int> &universes) {
  constexpr size_t kPage = 512;
  std::vector<int> sorted = universes;
  std::sort(sorted.begin(), sorted.end());
  const size_t last = sorted.empty() ? 0 : (sorted.size() - 1) / kPage;
  std::vector<std::string> packets;
  for (size_t page = 0; page <= last; ++page) {
    std::string out;
    putPreamble(out);
    Layer root(out, 0x00000008); // VECTOR_ROOT_E131_EXTENDED
    putId(out, source);
    Layer framing(out, 0x00000002); // VECTOR_E131_EXTENDED_DISCOVERY
    putName(out, source.name);
    put32(out, 0);
    Layer list(out, 0x00000001); // VECTOR_UNIVERSE_DISCOVERY_UNIVERSE_LIST
    out.push_back(static_cast<char>(page));
    out.push_back(static_cast<char>(last));
    for (size_t i = page * kPage;
         i < std::min(sorted.size(), (page + 1) * kPage); ++i)
      put16(out, sorted[i]);
    list.end();
    framing.end();
    root.end();
    packets.push_back(std::move(out));
  }
  return packets;
}

PhIpAddress phSacnMulticastAddress(int universe) {
  const uint8_t bytes[4] = {239, 255, static_cast<uint8_t>(universe >> 8),
                            static_cast<uint8_t>(universe)};
  return PhIpAddress::fromBytes(PhIpAddress::Family::IPv4, bytes);
}

std::optional<PhDmxPacket> phArtDmxRead(const std::string &packet) {
  constexpr size_t kHeader = 18;
  if (!isArtNet(packet, 0x5000) || packet.size() < kHeader)
    return std::nullopt;
  PhDmxPacket out;
  out.count = std::min(at16(packet, 16), kPhDmxChannels);
  if (packet.size() < kHeader + static_cast<size_t>(out.count))
    return std::nullopt;
  if (const int sequence = at8(packet, 12); sequence != 0)
    out.sequence = sequence;
  out.universe = at8(packet, 14) | (at8(packet, 15) & 0x7F) << 8;
  std::copy_n(packet.begin() + kHeader, out.count, out.levels.begin());
  return out;
}

std::optional<PhDmxPacket> phSacnRead(const std::string &packet) {
  constexpr size_t kHeader = 126; // to the first channel
  if (packet.size() < kHeader ||
      packet.compare(4, 12, std::string_view("ASC-E1.17\0\0\0", 12)) != 0 ||
      at32(packet, 18) != 0x00000004 || at32(packet, 40) != 0x00000002 ||
      at8(packet, 117) != 0x02 || at8(packet, 118) != 0xA1)
    return std::nullopt;
  const int options = at8(packet, 112);
  if (options & 0x80) // a preview
    return std::nullopt;
  PhDmxPacket out;
  out.source = packet.substr(22, 16);
  out.name = phValidUtf8(std::string_view(packet).substr(44, 64));
  out.name.resize(std::min(out.name.size(), out.name.find('\0')));
  out.priority = std::min(at8(packet, 108), 200);
  out.sequence = at8(packet, 111);
  out.last = options & 0x40;
  out.universe = at16(packet, 113);
  if (out.last)
    return out; // what levels it has are not to be shown
  out.count = std::clamp(at16(packet, 123) - 1, 0, kPhDmxChannels);
  if (at8(packet, 125) != 0 ||
      packet.size() < kHeader + static_cast<size_t>(out.count))
    return std::nullopt;
  std::copy_n(packet.begin() + kHeader, out.count, out.levels.begin());
  return out;
}

bool phIsArtPoll(const std::string &packet) { return isArtNet(packet, 0x2000); }

std::vector<std::string>
phArtPollReplyPackets(const PhIpAddress &address, const std::string &name,
                      const std::vector<int> &universes) {
  std::vector<std::string> packets;
  for (size_t at = 0; at < universes.size();) {
    // Four ports of one net and sub-net: the universe is given in three parts.
    std::vector<int> ports;
    const int subNet = universes[at] >> 4;
    while (at < universes.size() && ports.size() < 4 &&
           universes[at] >> 4 == subNet)
      ports.push_back(universes[at++]);
    const auto ofPorts = [&](std::string &out, auto &&byte) {
      for (size_t i = 0; i < 4; ++i)
        out.push_back(i < ports.size() ? static_cast<char>(byte(ports[i]))
                                       : '\0');
    };
    std::string out(kArtNetId);
    out.push_back(0x00); // OpPollReply, 0x2100, little endian
    out.push_back(0x21);
    out.append(reinterpret_cast<const char *>(address.bytes().data()), 4);
    out.push_back(0x36); // the port, little endian
    out.push_back(0x19);
    put16(out, 0); // firmware
    out.push_back(static_cast<char>(subNet >> 4 & 0x7F));
    out.push_back(static_cast<char>(subNet & 0x0F));
    put16(out, 0x00FF); // OemUnknown
    out.push_back(0);   // UBEA
    out.push_back(0);   // status 1
    put16(out, 0);      // no manufacturer's code
    putText(out, name, 18);
    putText(out, name, 64);
    putText(out, "#0001 [0000] Power on tests successful", 64);
    put16(out, static_cast<int>(ports.size()));
    ofPorts(out, [](int) { return 0x80; }); // gives out DMX from the network
    out.append(4, '\0');                    // inputs: none
    ofPorts(out, [](int) { return 0x80; }); // is giving it out
    out.append(4, '\0');
    ofPorts(out, [](int universe) { return universe & 0x0F; });
    out.append(3, '\0');
    out.append(3, '\0');
    out.push_back(0);    // StNode
    out.append(6, '\0'); // no hardware address given
    out.append(reinterpret_cast<const char *>(address.bytes().data()), 4);
    out.push_back(static_cast<char>(std::min<size_t>(packets.size() + 1, 255)));
    out.push_back(0x08); // status 2: knows nets, not only sub-nets
    out.resize(239, '\0');
    packets.push_back(std::move(out));
  }
  return packets;
}

std::vector<int> phDmxReadUniverses(const std::string &text,
                                    PhDmxProtocol protocol, std::string &why) {
  std::set<int> universes;
  std::string_view rest = text;
  for (bool more = true; more;) {
    const size_t comma = rest.find(',');
    const std::string_view part = trimmed(rest.substr(0, comma));
    more = comma != std::string_view::npos;
    rest = more ? rest.substr(comma + 1) : std::string_view();
    if (part.empty())
      continue;
    const size_t dash = part.find('-', 1);
    int first = 0;
    int last = 0;
    if (!readNumber(part.substr(0, dash), first) ||
        !readNumber(dash == std::string_view::npos ? part
                                                   : part.substr(dash + 1),
                    last) ||
        last < first) {
      why = std::format("'{}' is no universe: write them as 1-4, 7.", part);
      return {};
    }
    if (first < phDmxFirstUniverse(protocol) ||
        last > phDmxLastUniverse(protocol)) {
      why = std::format("{} has universes {} to {}: '{}' is not one.",
                        phDmxNameOf(protocol), phDmxFirstUniverse(protocol),
                        phDmxLastUniverse(protocol), part);
      return {};
    }
    if (universes.size() + static_cast<size_t>(last - first) >=
        kMostUniverses) {
      why = std::format("Too many universes: {} at most.", kMostUniverses);
      return {};
    }
    for (int universe = first; universe <= last; ++universe)
      universes.insert(universe);
  }
  if (universes.empty())
    why = "Give the universes to listen to, such as 1-4, 7.";
  if (universes.size() > 1 && protocol == PhDmxProtocol::UsbPro) {
    why = "A DMX USB Pro hears one universe: give one number.";
    return {};
  }
  return {universes.begin(), universes.end()};
}
