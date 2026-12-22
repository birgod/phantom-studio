#include "PhDmxPackets.hpp"

#include <algorithm>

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

int phDmxFirstUniverse(PhDmxProtocol protocol) {
  return protocol == PhDmxProtocol::ArtNet ? 0 : 1;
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
