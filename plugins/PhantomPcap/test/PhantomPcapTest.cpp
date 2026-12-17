#include <graph/PhGraphPort.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/PhSceneTransport.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <PhPcapApi.hpp>
#include <PhPcapCapture.hpp>
#include <PhPcapDeviceList.hpp>
#include <PhPcapFrameSink.hpp>
#include <PhPcapIndex.hpp>
#include <PhPcapPacket.hpp>
#include <PhPcapPlayer.hpp>
#include <PhPcapPlayerNode.hpp>
#include <PhPcapReader.hpp>
#include <PhPcapRecorder.hpp>
#include <PhPcapRecorderNode.hpp>
#include <PhPcapRewriter.hpp>
#include <PhPcapUdpFrame.hpp>
#include <PhPcapUdpSink.hpp>
#include <PhPcapWriteNode.hpp>
#include <PhPcapWriter.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <pcap/dlt.h>

#ifndef _WIN32
#include <csignal>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// No network card and, but for one test, no Npcap: captures are written here
// and played back over loopback, and recording goes through a stand-in for
// libpcap's capturing half.

namespace {

using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;

constexpr int64_t kStartNs = 1'700'000'000'123'456'789;
constexpr int64_t kMs = 1'000'000;

Bytes text(const std::string &s) { return Bytes(s.begin(), s.end()); }

void append(Bytes &out, const Bytes &more) {
  out.insert(out.end(), more.begin(), more.end());
}

void put16(Bytes &out, uint16_t v) {
  out.push_back(uint8_t(v >> 8));
  out.push_back(uint8_t(v));
}

Bytes udp(uint16_t destination, const Bytes &payload, uint16_t source = 5000) {
  Bytes out;
  put16(out, source);
  put16(out, destination);
  put16(out, uint16_t(8 + payload.size()));
  put16(out, 0);
  append(out, payload);
  return out;
}

Bytes ipv4(uint8_t protocol, const Bytes &body, uint16_t id = 1,
           uint16_t fragmentField = 0x4000) {
  Bytes out = {0x45, 0};
  put16(out, uint16_t(20 + body.size()));
  put16(out, id);
  put16(out, fragmentField);
  out.push_back(64);
  out.push_back(protocol);
  put16(out, 0);
  append(out, {192, 168, 1, 200});
  append(out, {192, 168, 1, 102});
  append(out, body);
  return out;
}

Bytes ipv6(uint8_t next, const Bytes &body) {
  Bytes out = {0x60, 0, 0, 0};
  put16(out, uint16_t(body.size()));
  out.push_back(next);
  out.push_back(64);
  for (int i = 0; i < 16; ++i)
    out.push_back(uint8_t(0x20 + i)); // source
  for (int i = 0; i < 16; ++i)
    out.push_back(uint8_t(0x40 + i)); // destination
  append(out, body);
  return out;
}

Bytes ethernet(uint16_t type, const Bytes &body) {
  Bytes out(12, 0x11);
  put16(out, type);
  append(out, body);
  return out;
}

Bytes udpFrame(uint16_t destination, const Bytes &payload) {
  return ethernet(0x0800, ipv4(17, udp(destination, payload)));
}

PhPcapFrame frameOf(const Bytes &bytes, int linkType = DLT_EN10MB,
                    int64_t timeNs = kStartNs) {
  PhPcapFrame frame;
  frame.timeNs = timeNs;
  frame.linkType = linkType;
  frame.data = bytes.data();
  frame.captured = bytes.size();
  frame.wireLength = bytes.size();
  return frame;
}

Bytes payloadOf(const PhPcapDatagram &datagram) {
  return Bytes(datagram.payload, datagram.payload + datagram.size);
}

std::filesystem::path scratchFile(const std::string &name) {
  const auto dir = std::filesystem::temp_directory_path() / "PhantomPcapTest";
  std::filesystem::create_directories(dir);
  return dir / name;
}

std::string pathText(const std::filesystem::path &path) {
  return PhFilePath::toUtf8(path);
}

struct TimedFrame {
  int64_t offsetMs;
  Bytes bytes;
};

std::filesystem::path writeCapture(const std::string &name,
                                   const std::vector<TimedFrame> &frames,
                                   int linkType = DLT_EN10MB) {
  const auto path = scratchFile(name);
  PhPcapWriter writer;
  std::string why;
  EXPECT_TRUE(writer.open(path, linkType, why)) << why;
  for (const auto &[offsetMs, bytes] : frames)
    EXPECT_TRUE(writer.write(kStartNs + offsetMs * kMs, bytes.data(),
                             bytes.size(), bytes.size()));
  writer.close();
  EXPECT_EQ(writer.packets(), frames.size());
  return path;
}

// A file with `count` frames `everyMs` apart, each saying its index.
std::filesystem::path writeNumbered(const std::string &name, int count,
                                    int everyMs, uint16_t port = 2368) {
  std::vector<TimedFrame> frames;
  for (int i = 0; i < count; ++i)
    frames.push_back({i * everyMs, udpFrame(port, text(std::to_string(i)))});
  return writeCapture(name, frames);
}

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = 5000ms) {
  const auto giveUp = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < giveUp) {
    if (condition())
      return true;
    std::this_thread::sleep_for(1ms);
  }
  return condition();
}

// Remembers what arrived and when.
class MemorySink : public PhPcapSink {
public:
  struct Arrival {
    std::string payload;
    std::chrono::steady_clock::time_point at;
  };

  void deliver(const PhPcapFrame &frame) override {
    PhPcapDatagram datagram;
    std::string payload;
    if (_parser.parse(frame, datagram) == PhPcapParse::Datagram)
      payload.assign(reinterpret_cast<const char *>(datagram.payload),
                     datagram.size);
    std::lock_guard lock(_mutex);
    _arrivals.push_back({payload, std::chrono::steady_clock::now()});
  }
  void reset() override {
    std::lock_guard lock(_mutex);
    ++_resets;
  }

  std::vector<Arrival> arrivals() const {
    std::lock_guard lock(_mutex);
    return _arrivals;
  }
  size_t count() const {
    std::lock_guard lock(_mutex);
    return _arrivals.size();
  }
  int resets() const {
    std::lock_guard lock(_mutex);
    return _resets;
  }
  std::vector<std::string> payloads() const {
    std::vector<std::string> out;
    for (const Arrival &arrival : arrivals())
      out.push_back(arrival.payload);
    return out;
  }
  void clear() {
    std::lock_guard lock(_mutex);
    _arrivals.clear();
  }

private:
  PhPcapDatagramParser _parser;
  mutable std::mutex _mutex;
  std::vector<Arrival> _arrivals;
  int _resets = 0;
};

// A player with a sink, on `path`.
struct Playing {
  std::shared_ptr<MemorySink> sink = std::make_shared<MemorySink>();
  PhPcapPlayer player;

  explicit Playing(const std::filesystem::path &path) {
    player.setSink(sink);
    player.setPath(pathText(path));
    player.open();
    EXPECT_TRUE(waitFor([&] { return player.isCued(); }));
  }
};

double msBetween(std::chrono::steady_clock::time_point a,
                 std::chrono::steady_clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

using Strings = std::vector<std::string>;

} // namespace

// ── Taking a frame apart ──────────────────────────────────────────────────

TEST(PhantomPcapParser, ReadsUdpOverEthernet) {
  const Bytes bytes = udpFrame(2368, text("hello"));
  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  ASSERT_EQ(parser.parse(frameOf(bytes), out), PhPcapParse::Datagram);
  EXPECT_EQ(out.ipVersion, 4);
  EXPECT_EQ(out.sourcePort, 5000);
  EXPECT_EQ(out.destinationPort, 2368);
  EXPECT_EQ(payloadOf(out), text("hello"));
  EXPECT_EQ(out.source[0], 192);
  EXPECT_EQ(out.destination[3], 102);
}

TEST(PhantomPcapParser, ReadsThroughVlanTags) {
  Bytes tagged(12, 0x11);
  put16(tagged, 0x88A8); // the outer tag
  append(tagged, {0, 1});
  put16(tagged, 0x8100);
  append(tagged, {0, 2});
  put16(tagged, 0x0800);
  append(tagged, ipv4(17, udp(9000, text("tagged"))));

  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  ASSERT_EQ(parser.parse(frameOf(tagged), out), PhPcapParse::Datagram);
  EXPECT_EQ(payloadOf(out), text("tagged"));
}

TEST(PhantomPcapParser, ReadsEveryLinkLayerACaptureComesIn) {
  const Bytes ip = ipv4(17, udp(9000, text("x")));
  const auto check = [&](const Bytes &bytes, int linkType) {
    PhPcapDatagramParser parser;
    PhPcapDatagram out;
    ASSERT_EQ(parser.parse(frameOf(bytes, linkType), out),
              PhPcapParse::Datagram)
        << linkType;
    EXPECT_EQ(payloadOf(out), text("x")) << linkType;
  };
  check(ip, DLT_RAW);
  check(ip, DLT_IPV4);

  Bytes loopback = {2, 0, 0, 0}; // AF_INET, little endian: Npcap's adapter
  append(loopback, ip);
  check(loopback, DLT_NULL);
  check(loopback, DLT_LOOP);

  Bytes cooked(14, 0);
  put16(cooked, 0x0800);
  append(cooked, ip);
  check(cooked, DLT_LINUX_SLL);

  Bytes cooked2;
  put16(cooked2, 0x0800);
  append(cooked2, Bytes(18, 0));
  append(cooked2, ip);
  check(cooked2, DLT_LINUX_SLL2);
}

TEST(PhantomPcapParser, ReadsIpv6AndItsExtensions) {
  PhPcapDatagramParser parser;
  PhPcapDatagram out;

  const Bytes plain = ethernet(0x86DD, ipv6(17, udp(9000, text("six"))));
  ASSERT_EQ(parser.parse(frameOf(plain), out), PhPcapParse::Datagram);
  EXPECT_EQ(out.ipVersion, 6);
  EXPECT_EQ(out.source[0], 0x20);
  EXPECT_EQ(out.destination[15], 0x4f);
  EXPECT_EQ(payloadOf(out), text("six"));

  Bytes options = {17, 0, 0, 0, 0, 0, 0, 0}; // destination options, then UDP
  append(options, udp(9000, text("opt")));
  const Bytes extended = ethernet(0x86DD, ipv6(60, options));
  ASSERT_EQ(parser.parse(frameOf(extended), out), PhPcapParse::Datagram);
  EXPECT_EQ(payloadOf(out), text("opt"));
}

TEST(PhantomPcapParser, LeavesOutEthernetPadding) {
  Bytes bytes = udpFrame(9000, text("a"));
  bytes.resize(60, 0); // what a short frame is padded to
  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  ASSERT_EQ(parser.parse(frameOf(bytes), out), PhPcapParse::Datagram);
  EXPECT_EQ(payloadOf(out), text("a"));
}

TEST(PhantomPcapParser, SaysWhatAFrameIsWhenItIsNoDatagram) {
  PhPcapDatagramParser parser;
  PhPcapDatagram out;

  const Bytes tcp = ethernet(0x0800, ipv4(6, Bytes(20, 0)));
  EXPECT_EQ(parser.parse(frameOf(tcp), out), PhPcapParse::NotUdp);
  const Bytes icmp6 = ethernet(0x86DD, ipv6(58, Bytes(8, 0)));
  EXPECT_EQ(parser.parse(frameOf(icmp6), out), PhPcapParse::NotUdp);
  const Bytes arp = ethernet(0x0806, Bytes(28, 0));
  EXPECT_EQ(parser.parse(frameOf(arp), out), PhPcapParse::NotIp);
  EXPECT_EQ(parser.parse(frameOf(arp, DLT_IEEE802_11), out),
            PhPcapParse::NotIp);

  Bytes cut = udpFrame(9000, text("this is longer than what was kept"));
  cut.resize(50);
  EXPECT_EQ(parser.parse(frameOf(cut), out), PhPcapParse::Truncated);

  Bytes shortHeader = udpFrame(9000, text("x"));
  shortHeader[14] = 0x41; // an IP header of four bytes
  EXPECT_EQ(parser.parse(frameOf(shortHeader), out), PhPcapParse::Malformed);

  Bytes shortUdp = udpFrame(9000, text("x"));
  shortUdp[14 + 20 + 4] = 0;
  shortUdp[14 + 20 + 5] = 3; // a UDP length shorter than its header
  EXPECT_EQ(parser.parse(frameOf(shortUdp), out), PhPcapParse::Malformed);

  Bytes badVersion = udpFrame(9000, text("x"));
  badVersion[14] = 0x75;
  EXPECT_EQ(parser.parse(frameOf(badVersion), out), PhPcapParse::Malformed);
}

// A capture is a file from anywhere: no length in it is to be believed.
TEST(PhantomPcapParser, SurvivesEveryTruncation) {
  Bytes fragmented = ethernet(0x86DD, ipv6(44, Bytes{17, 0, 0, 1, 0, 0, 0, 9}));
  Bytes options = {17, 0, 0, 0, 0, 0, 0, 0};
  append(options, udp(9000, text("opt")));
  const std::vector<Bytes> frames = {
      udpFrame(9000, text("payload")),
      ethernet(0x86DD, ipv6(60, options)),
      fragmented,
      ethernet(0x0800, ipv4(17, Bytes(16, 0), 7, 0x2000)),
  };
  for (const Bytes &whole : frames)
    for (const int linkType :
         {DLT_EN10MB, DLT_RAW, DLT_NULL, DLT_LINUX_SLL, DLT_LINUX_SLL2}) {
      PhPcapDatagramParser parser;
      for (size_t length = 0; length <= whole.size(); ++length) {
        Bytes cut(whole.begin(), whole.begin() + length);
        PhPcapDatagram out;
        const PhPcapParse result = parser.parse(frameOf(cut, linkType), out);
        if (result == PhPcapParse::Datagram)
          EXPECT_LE(out.payload + out.size, cut.data() + cut.size());
      }
    }
}

namespace {
// `payload` as a UDP datagram in IPv4 fragments of `piece` bytes, in order.
std::vector<Bytes> ipv4Fragments(const Bytes &payload, size_t piece,
                                 uint16_t id = 42) {
  const Bytes whole = udp(9000, payload);
  std::vector<Bytes> frames;
  for (size_t at = 0; at < whole.size(); at += piece) {
    const size_t size = std::min(piece, whole.size() - at);
    const bool more = at + size < whole.size();
    const Bytes part(whole.begin() + at, whole.begin() + at + size);
    frames.push_back(ethernet(
        0x0800, ipv4(17, part, id,
                     uint16_t((more ? 0x2000 : 0) | ((at / 8) & 0x1fff)))));
  }
  return frames;
}

Bytes longPayload(size_t size) {
  Bytes payload(size);
  for (size_t i = 0; i < size; ++i)
    payload[i] = uint8_t(i * 7);
  return payload;
}
} // namespace

TEST(PhantomPcapParser, PutsFragmentsBackTogether) {
  const Bytes payload = longPayload(4000);
  auto frames = ipv4Fragments(payload, 1480);
  ASSERT_GT(frames.size(), 2u);

  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  for (size_t i = 0; i + 1 < frames.size(); ++i)
    EXPECT_EQ(parser.parse(frameOf(frames[i]), out), PhPcapParse::Pending);
  ASSERT_EQ(parser.parse(frameOf(frames.back()), out), PhPcapParse::Datagram);
  EXPECT_EQ(out.destinationPort, 9000);
  EXPECT_EQ(payloadOf(out), payload);
  // Network cards reorder them, and senders do on purpose.
  std::reverse(frames.begin(), frames.end());
  for (size_t i = 0; i + 1 < frames.size(); ++i)
    EXPECT_EQ(parser.parse(frameOf(frames[i]), out), PhPcapParse::Pending);
  ASSERT_EQ(parser.parse(frameOf(frames.back()), out), PhPcapParse::Datagram);
  EXPECT_EQ(payloadOf(out), payload);
}

TEST(PhantomPcapParser, PutsIpv6FragmentsBackTogether) {
  const Bytes payload = longPayload(3000);
  const Bytes whole = udp(9000, payload);
  constexpr size_t kPiece = 1280;
  std::vector<Bytes> frames;
  for (size_t at = 0; at < whole.size(); at += kPiece) {
    const size_t size = std::min(kPiece, whole.size() - at);
    const bool more = at + size < whole.size();
    Bytes body = {17, 0};
    put16(body, uint16_t(at | (more ? 1 : 0)));
    append(body, {0, 0, 0, 9}); // the identification
    body.insert(body.end(), whole.begin() + at, whole.begin() + at + size);
    frames.push_back(ethernet(0x86DD, ipv6(44, body)));
  }
  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  for (size_t i = 0; i + 1 < frames.size(); ++i)
    EXPECT_EQ(parser.parse(frameOf(frames[i]), out), PhPcapParse::Pending);
  ASSERT_EQ(parser.parse(frameOf(frames.back()), out), PhPcapParse::Datagram);
  EXPECT_EQ(out.ipVersion, 6);
  EXPECT_EQ(payloadOf(out), payload);
}

TEST(PhantomPcapParser, ToleratesARepeatedFragmentButNotAContradiction) {
  const Bytes payload = longPayload(4000);
  const auto frames = ipv4Fragments(payload, 1480);
  PhPcapDatagramParser parser;
  PhPcapDatagram out;

  EXPECT_EQ(parser.parse(frameOf(frames[0]), out), PhPcapParse::Pending);
  EXPECT_EQ(parser.parse(frameOf(frames[0]), out), PhPcapParse::Pending);
  for (size_t i = 1; i + 1 < frames.size(); ++i)
    EXPECT_EQ(parser.parse(frameOf(frames[i]), out), PhPcapParse::Pending);
  EXPECT_EQ(parser.parse(frameOf(frames.back()), out), PhPcapParse::Datagram);

  // Half of the first fragment's range again, from a shifted offset.
  EXPECT_EQ(parser.parse(frameOf(frames[0]), out), PhPcapParse::Pending);
  const Bytes overlapping = ethernet(
      0x0800, ipv4(17, Bytes(1480, 0), 42, uint16_t(0x2000 | (800 / 8))));
  EXPECT_EQ(parser.parse(frameOf(overlapping), out), PhPcapParse::Malformed);

  // Past what an IP datagram can hold.
  const Bytes huge =
      ethernet(0x0800, ipv4(17, Bytes(1000, 0), 43, uint16_t(0x1fff)));
  EXPECT_EQ(parser.parse(frameOf(huge), out), PhPcapParse::Malformed);

  // A middle fragment that is not a multiple of eight.
  const Bytes odd =
      ethernet(0x0800, ipv4(17, Bytes(13, 0), 44, uint16_t(0x2000)));
  EXPECT_EQ(parser.parse(frameOf(odd), out), PhPcapParse::Malformed);
}

TEST(PhantomPcapParser, ForgetsFragmentsOnResetAndWithTime) {
  const Bytes payload = longPayload(4000);
  const auto frames = ipv4Fragments(payload, 1480);
  PhPcapDatagramParser parser;
  PhPcapDatagram out;

  // After a reset the second half finds nothing to complete.
  EXPECT_EQ(parser.parse(frameOf(frames[0]), out), PhPcapParse::Pending);
  parser.reset();
  for (size_t i = 1; i < frames.size(); ++i)
    EXPECT_EQ(parser.parse(frameOf(frames[i]), out), PhPcapParse::Pending);

  // And likewise for pieces left over from long ago in the capture.
  PhPcapDatagramParser later;
  EXPECT_EQ(later.parse(frameOf(frames[0], DLT_EN10MB, 0), out),
            PhPcapParse::Pending);
  const int64_t muchLater = 60'000 * kMs;
  for (size_t i = 1; i < frames.size(); ++i)
    EXPECT_EQ(later.parse(frameOf(frames[i], DLT_EN10MB, muchLater), out),
              PhPcapParse::Pending);
}

// A capture that never finishes its fragments costs a bounded amount: each new
// one pushes the oldest out, and those are still there to be finished until
// then.
TEST(PhantomPcapParser, BoundsWhatFragmentsMayHold) {
  PhPcapDatagramParser parser;
  PhPcapDatagram out;
  const Bytes piece(1480, 0);
  for (uint32_t id = 0; id < 5000; ++id) {
    const Bytes frame =
        ethernet(0x0800, ipv4(17, piece, uint16_t(id), uint16_t(0x2000)));
    EXPECT_EQ(parser.parse(frameOf(frame), out), PhPcapParse::Pending);
  }
  // The first long gone: its last piece has nothing to join.
  const Bytes lastOfFirst =
      ethernet(0x0800, ipv4(17, Bytes(8, 0), 0, uint16_t(1480 / 8)));
  EXPECT_EQ(parser.parse(frameOf(lastOfFirst), out), PhPcapParse::Pending);
  // The most recent still there.
  const Bytes lastOfRecent =
      ethernet(0x0800, ipv4(17, Bytes(8, 0), 4999, uint16_t(1480 / 8)));
  EXPECT_NE(parser.parse(frameOf(lastOfRecent), out), PhPcapParse::Pending);
}

// ── Files ─────────────────────────────────────────────────────────────────

TEST(PhantomPcapFile, WhatIsWrittenReadsBackToTheNanosecond) {
  const Bytes first = udpFrame(2368, text("first"));
  const Bytes second = udpFrame(2369, text("second"));
  const auto path = scratchFile("roundtrip.pcap");
  {
    PhPcapWriter writer;
    std::string why;
    ASSERT_TRUE(writer.open(path, DLT_EN10MB, why)) << why;
    EXPECT_TRUE(writer.isOpen());
    EXPECT_TRUE(
        writer.write(kStartNs, first.data(), first.size(), first.size()));
    // Kept short of what was on the wire, as a snap length does.
    EXPECT_TRUE(writer.write(kStartNs + 1, second.data(), second.size(),
                             second.size() + 100));
    writer.close();
    EXPECT_FALSE(writer.isOpen());
    EXPECT_EQ(writer.packets(), 2u);
    EXPECT_EQ(writer.bytes(), first.size() + second.size());
    EXPECT_EQ(writer.dropped(), 0u);
    EXPECT_TRUE(writer.error().empty());
  }

  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  EXPECT_EQ(reader.linkType(), DLT_EN10MB);
  EXPECT_TRUE(reader.canSeek());

  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, kStartNs);
  EXPECT_EQ(Bytes(frame.data, frame.data + frame.captured), first);
  EXPECT_EQ(frame.wireLength, first.size());

  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, kStartNs + 1);
  EXPECT_EQ(frame.captured, second.size());
  EXPECT_EQ(frame.wireLength, second.size() + 100);

  EXPECT_FALSE(reader.next(frame));
  EXPECT_TRUE(reader.damage().empty());
}

// The engine's paths are UTF-8 and the system's code page is not.
TEST(PhantomPcapFile, ReadsAndWritesAPathInAnyLanguage) {
  const std::filesystem::path path =
      scratchFile(reinterpret_cast<const char *>(u8"取込み")) /
      reinterpret_cast<const char8_t *>(u8"テイク.pcap");
  std::filesystem::remove_all(path.parent_path());
  const Bytes bytes = udpFrame(2368, text("x"));
  {
    PhPcapWriter writer;
    std::string why;
    ASSERT_TRUE(writer.open(path, DLT_EN10MB, why)) << why;
    writer.write(kStartNs, bytes.data(), bytes.size(), bytes.size());
  }
  EXPECT_TRUE(std::filesystem::exists(path));
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  EXPECT_TRUE(reader.next(frame));
}

// libpcap's writer takes any length, and its reader refuses the file at a frame
// longer than it believes in.
TEST(PhantomPcapFile, CutsAFrameTooLongToReadBack) {
  const Bytes huge(PhPcapWriter::kMaxSnapLength + 5000, 0x5a);
  const auto path = scratchFile("huge.pcap");
  {
    PhPcapWriter writer;
    std::string why;
    ASSERT_TRUE(writer.open(path, DLT_EN10MB, why)) << why;
    EXPECT_TRUE(writer.write(kStartNs, huge.data(), huge.size(), huge.size()));
    const Bytes small = udpFrame(2368, text("after"));
    writer.write(kStartNs + 1, small.data(), small.size(), small.size());
  }
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.captured, size_t(PhPcapWriter::kMaxSnapLength));
  EXPECT_EQ(frame.wireLength, huge.size());
  ASSERT_TRUE(reader.next(frame));
  EXPECT_TRUE(reader.damage().empty());
}

TEST(PhantomPcapFile, DropsAndCountsWhenTheQueueIsFull) {
  const Bytes bytes(1000, 1);
  const auto path = scratchFile("full.pcap");
  PhPcapWriter writer;
  std::string why;
  ASSERT_TRUE(writer.open(path, DLT_EN10MB, why, PhPcapWriter::kMaxSnapLength,
                          512)); // too small for even one
  EXPECT_FALSE(
      writer.write(kStartNs, bytes.data(), bytes.size(), bytes.size()));
  EXPECT_EQ(writer.dropped(), 1u);
  writer.close();
  EXPECT_EQ(writer.packets(), 0u);
  EXPECT_FALSE(
      writer.write(kStartNs, bytes.data(), bytes.size(), bytes.size()));
}

// Whether the stream's buffer, which libpcap turned off and this turned back
// on, loses or reorders anything over more than it holds.
TEST(PhantomPcapFile, KeepsEveryFrameThroughItsBuffer) {
  constexpr int kFrames = 200000;
  const auto path = scratchFile("many.pcap");
  {
    PhPcapWriter writer;
    std::string why;
    ASSERT_TRUE(writer.open(path, DLT_EN10MB, why)) << why;
    Bytes bytes = udpFrame(2368, Bytes(100, 0));
    for (int i = 0; i < kFrames; ++i) {
      std::memcpy(bytes.data() + bytes.size() - 4, &i, 4);
      while (
          !writer.write(kStartNs + i, bytes.data(), bytes.size(), bytes.size()))
        std::this_thread::yield();
    }
    writer.close();
    EXPECT_EQ(writer.packets(), uint64_t(kFrames));
  }
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  int count = 0;
  while (reader.next(frame)) {
    int value = -1;
    std::memcpy(&value, frame.data + frame.captured - 4, 4);
    ASSERT_EQ(value, count);
    ASSERT_EQ(frame.timeNs, kStartNs + count);
    ++count;
  }
  EXPECT_EQ(count, kFrames);
  EXPECT_TRUE(reader.damage().empty());
}

namespace {
void put32Le(Bytes &out, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out.push_back(uint8_t(v >> (8 * i)));
}
void put16Le(Bytes &out, uint16_t v) {
  out.push_back(uint8_t(v));
  out.push_back(uint8_t(v >> 8));
}
void writeFile(const std::filesystem::path &path, const Bytes &bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(bytes.data()),
            std::streamsize(bytes.size()));
}

// tcpdump's own format: microseconds.
Bytes classicMicroseconds(
    const std::vector<std::pair<uint32_t, Bytes>> &frames) {
  Bytes out;
  put32Le(out, 0xa1b2c3d4);
  put16Le(out, 2);
  put16Le(out, 4);
  put32Le(out, 0);
  put32Le(out, 0);
  put32Le(out, 65535);
  put32Le(out, DLT_EN10MB);
  for (const auto &[usec, frame] : frames) {
    put32Le(out, 1700000000);
    put32Le(out, usec);
    put32Le(out, uint32_t(frame.size()));
    put32Le(out, uint32_t(frame.size()));
    append(out, frame);
  }
  return out;
}

// What Wireshark writes: a section header, an interface, packets at its default
// of microseconds.
Bytes pcapng(const std::vector<std::pair<uint64_t, Bytes>> &frames) {
  Bytes out;
  put32Le(out, 0x0A0D0D0A);
  put32Le(out, 28);
  put32Le(out, 0x1A2B3C4D);
  put16Le(out, 1);
  put16Le(out, 0);
  put32Le(out, 0xffffffff);
  put32Le(out, 0xffffffff);
  put32Le(out, 28);

  put32Le(out, 1);
  put32Le(out, 20);
  put16Le(out, DLT_EN10MB);
  put16Le(out, 0);
  put32Le(out, 65535);
  put32Le(out, 20);

  for (const auto &[usec, frame] : frames) {
    const uint32_t padded = uint32_t((frame.size() + 3) & ~size_t(3));
    const uint32_t length = 32 + padded;
    put32Le(out, 6);
    put32Le(out, length);
    put32Le(out, 0);
    put32Le(out, uint32_t(usec >> 32));
    put32Le(out, uint32_t(usec));
    put32Le(out, uint32_t(frame.size()));
    put32Le(out, uint32_t(frame.size()));
    append(out, frame);
    out.resize(out.size() + (padded - frame.size()), 0);
    put32Le(out, length);
  }
  return out;
}
} // namespace

TEST(PhantomPcapFile, ReadsMicrosecondCapturesInNanoseconds) {
  const auto path = scratchFile("micro.pcap");
  writeFile(path, classicMicroseconds({{250, udpFrame(2368, text("a"))}}));
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  EXPECT_TRUE(reader.canSeek());
  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, 1700000000LL * 1000000000 + 250000);
}

TEST(PhantomPcapFile, ReadsPcapngAndStartsItOver) {
  const auto path = scratchFile("wireshark.pcapng");
  const uint64_t base = 1700000000ULL * 1000000;
  writeFile(path, pcapng({{base, udpFrame(2368, text("zero"))},
                          {base + 100, udpFrame(2368, text("one"))}}));
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  EXPECT_FALSE(reader.canSeek());
  EXPECT_EQ(reader.tell(), -1);

  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, int64_t(base) * 1000);
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, int64_t(base + 100) * 1000);
  EXPECT_FALSE(reader.next(frame));

  ASSERT_TRUE(reader.rewind(why)) << why;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, int64_t(base) * 1000);
}

// What a crash leaves.
TEST(PhantomPcapFile, ACutOffRecordingIsGoodUpToTheCut) {
  const auto path = writeNumbered("cut.pcap", 3, 1);
  const auto size = std::filesystem::file_size(path);
  std::filesystem::resize_file(path, size - 2);

  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  EXPECT_TRUE(reader.next(frame));
  EXPECT_TRUE(reader.next(frame));
  EXPECT_FALSE(reader.next(frame));
  EXPECT_FALSE(reader.damage().empty());
}

TEST(PhantomPcapFile, SaysWhyItCannotRead) {
  PhPcapReader reader;
  std::string why;
  EXPECT_FALSE(reader.open(scratchFile("no-such-file.pcap"), why));
  EXPECT_FALSE(why.empty());

  const auto garbage = scratchFile("garbage.pcap");
  writeFile(garbage, text("this is no capture at all, whatever its name says"));
  why.clear();
  EXPECT_FALSE(reader.open(garbage, why));
  EXPECT_FALSE(why.empty());

  // libpcap's name for the standard streams, which would wait for ever.
  why.clear();
  EXPECT_FALSE(reader.open("-", why));
  EXPECT_FALSE(why.empty());
  PhPcapWriter writer;
  why.clear();
  EXPECT_FALSE(writer.open("-", DLT_EN10MB, why));
  EXPECT_FALSE(why.empty());
}

TEST(PhantomPcapFile, JumpsToAPositionItToldOf) {
  const auto path = writeNumbered("seek.pcap", 5, 1);
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  ASSERT_TRUE(reader.next(frame));
  const int64_t third = reader.tell();
  ASSERT_GT(third, 0);
  ASSERT_TRUE(reader.next(frame));
  const int64_t thirdTime = frame.timeNs;
  while (reader.next(frame)) {
  }
  // From the end of the file, too.
  ASSERT_TRUE(reader.seek(third));
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, thirdTime);
  ASSERT_TRUE(reader.rewind(why)) << why;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, kStartNs);
}

TEST(PhantomPcapFilter, ChoosesFrames) {
  const Bytes wanted = udpFrame(2368, text("x"));
  const Bytes other = udpFrame(9000, text("x"));
  const Bytes tcp = ethernet(0x0800, ipv4(6, Bytes(20, 0)));

  PhPcapFilter filter;
  std::string why;
  EXPECT_TRUE(filter.matches(frameOf(other))); // none yet
  ASSERT_TRUE(filter.compile("udp port 2368", DLT_EN10MB, why)) << why;
  EXPECT_TRUE(filter.matches(frameOf(wanted)));
  EXPECT_FALSE(filter.matches(frameOf(other)));
  EXPECT_FALSE(filter.matches(frameOf(tcp)));

  ASSERT_TRUE(filter.compile("", DLT_EN10MB, why));
  EXPECT_TRUE(filter.matches(frameOf(other)));

  EXPECT_FALSE(filter.compile("not a filter at all (", DLT_EN10MB, why));
  EXPECT_FALSE(why.empty());
}

TEST(PhantomPcapIndex, FindsMomentsAndTheLength) {
  // Two seconds apart, so each gets an entry of its own.
  const auto path = writeNumbered("index.pcap", 4, 2000);
  PhPcapIndex index;
  index.start(path);
  ASSERT_TRUE(waitFor([&] { return index.complete(); }));
  EXPECT_EQ(index.durationNs(), 6000 * kMs);

  EXPECT_FALSE(index.find(kStartNs - 1).has_value());
  const auto first = index.find(kStartNs);
  ASSERT_TRUE(first);
  EXPECT_EQ(first->timeNs, kStartNs);

  const auto third = index.find(kStartNs + 5000 * kMs);
  ASSERT_TRUE(third);
  EXPECT_EQ(third->timeNs, kStartNs + 4000 * kMs);

  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  ASSERT_TRUE(reader.seek(third->position));
  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(frame.timeNs, kStartNs + 4000 * kMs);

  index.stop();
  EXPECT_FALSE(index.complete());
  EXPECT_FALSE(index.find(kStartNs).has_value());
}

TEST(PhantomPcapIndex, TimeNeverRunsBackwards) {
  const auto path =
      writeCapture("disorder.pcap", {{0, udpFrame(1, text("a"))},
                                     {3000, udpFrame(1, text("b"))},
                                     {1000, udpFrame(1, text("c"))}});
  PhPcapIndex index;
  index.start(path);
  ASSERT_TRUE(waitFor([&] { return index.complete(); }));
  EXPECT_EQ(index.durationNs(), 3000 * kMs);
}

TEST(PhantomPcapIndex, APcapngHasALengthAndNoPlacesToJumpTo) {
  const auto path = scratchFile("index.pcapng");
  const uint64_t base = 1700000000ULL * 1000000;
  writeFile(path, pcapng({{base, udpFrame(2368, text("a"))},
                          {base + 500000, udpFrame(2368, text("b"))}}));
  PhPcapIndex index;
  index.start(path);
  ASSERT_TRUE(waitFor([&] { return index.complete(); }));
  EXPECT_EQ(index.durationNs(), 500 * kMs);
  EXPECT_FALSE(index.find(int64_t(base) * 1000 + 1).has_value());
}

// ── Playing ───────────────────────────────────────────────────────────────

TEST(PhantomPcapPlayer, PlaysAtTheRecordedPaceToTheEnd) {
  Playing take(writeNumbered("pace.pcap", 4, 100));
  ASSERT_TRUE(waitFor([&] { return take.player.duration() > 0.0; }));
  EXPECT_DOUBLE_EQ(take.player.duration(), 0.3);
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Stopped);

  const auto asked = std::chrono::steady_clock::now();
  take.player.play();
  EXPECT_TRUE(take.player.isPlaying());
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));

  const auto arrivals = take.sink->arrivals();
  ASSERT_EQ(arrivals.size(), 4u);
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1", "2", "3"}));
  // Never early, counted from when it was told to play; late only by what a
  // busy machine costs.
  for (size_t i = 0; i < arrivals.size(); ++i)
    EXPECT_GE(msBetween(asked, arrivals[i].at), 100.0 * double(i)) << i;
  EXPECT_LT(msBetween(asked, arrivals.back().at), 600.0);
  EXPECT_EQ(take.player.delivered(), 4u);
  EXPECT_NEAR(take.player.position(), 0.3, 1e-9);

  // Played again from the start, as every player does.
  take.sink->clear();
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1", "2", "3"}));
}

TEST(PhantomPcapPlayer, RateChangesThePace) {
  Playing take(writeNumbered("rate.pcap", 3, 200));
  take.player.setRate(4.0);
  EXPECT_DOUBLE_EQ(take.player.rate(), 4.0);
  const auto asked = std::chrono::steady_clock::now();
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  const auto arrivals = take.sink->arrivals();
  ASSERT_EQ(arrivals.size(), 3u);
  const double total = msBetween(asked, arrivals.back().at);
  EXPECT_GE(total, 100.0); // 400 ms of capture
  EXPECT_LT(total, 350.0);

  take.player.setRate(0.0);
  EXPECT_DOUBLE_EQ(take.player.rate(), 0.01);
  take.player.setRate(1000.0);
  EXPECT_DOUBLE_EQ(take.player.rate(), 100.0);
}

TEST(PhantomPcapPlayer, PausesAndGoesOnFromThere) {
  Playing take(writeNumbered("pause.pcap", 5, 100));
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 2; }));
  take.player.pause();
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Paused);
  const double heldAt = take.player.position();
  const size_t heardSoFar = take.sink->count();
  std::this_thread::sleep_for(150ms);
  EXPECT_EQ(take.sink->count(), heardSoFar);
  EXPECT_DOUBLE_EQ(take.player.position(), heldAt);

  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1", "2", "3", "4"}));
}

TEST(PhantomPcapPlayer, SeeksFromAnyState) {
  // Two seconds apart, so the index has a place for each.
  Playing take(writeNumbered("seek-player.pcap", 5, 2000));
  ASSERT_TRUE(waitFor([&] { return take.player.duration() > 0.0; }));

  take.player.seek(5.0);
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Paused);
  EXPECT_DOUBLE_EQ(take.player.position(), 5.0);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  const int resetsBefore = take.sink->resets();
  EXPECT_GE(resetsBefore, 1);

  // The next frame at or after there is the one at 6 s, a second away.
  take.player.seek(5.95);
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 1; }, 1000ms));
  EXPECT_EQ(take.sink->payloads().front(), "3");

  // While playing, it carries on from there.
  take.player.seek(7.95);
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 2; }, 1000ms));
  EXPECT_EQ(take.sink->payloads().back(), "4");
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));

  // Past the end there is nothing left.
  take.sink->clear();
  take.player.seek(100.0);
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->count(), 0u);
}

TEST(PhantomPcapPlayer, SeeksInAPcapng) {
  const auto path = scratchFile("seek.pcapng");
  const uint64_t base = 1700000000ULL * 1000000;
  writeFile(path, pcapng({{base, udpFrame(2368, text("0"))},
                          {base + 1000000, udpFrame(2368, text("1"))},
                          {base + 1050000, udpFrame(2368, text("2"))}}));
  Playing take(path);
  take.player.seek(0.95);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"1", "2"}));

  // Backwards means starting over, which it can.
  take.sink->clear();
  take.player.seek(0.0);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  take.player.setRate(100.0);
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1", "2"}));
}

TEST(PhantomPcapPlayer, StopGoesBackToTheStart) {
  Playing take(writeNumbered("stop.pcap", 4, 100));
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 2; }));
  take.player.stop();
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Stopped);
  EXPECT_DOUBLE_EQ(take.player.position(), 0.0);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));

  take.sink->clear();
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1", "2", "3"}));
}

TEST(PhantomPcapPlayer, LoopsWithoutLosingTime) {
  Playing take(writeNumbered("loop.pcap", 3, 50));
  take.player.setLoop(true);
  EXPECT_TRUE(take.player.loop());
  const auto asked = std::chrono::steady_clock::now();
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 9; }));
  EXPECT_TRUE(take.player.isPlaying());
  take.player.stop();

  const auto arrivals = take.sink->arrivals();
  // Round again each time, and each round told to the sink.
  const auto payloads = take.sink->payloads();
  ASSERT_GE(payloads.size(), 9u);
  EXPECT_EQ(Strings(payloads.begin(), payloads.begin() + 3),
            (Strings{"0", "1", "2"}));
  EXPECT_EQ(payloads[3], "0");
  EXPECT_EQ(payloads[6], "0");
  EXPECT_GE(take.sink->resets(), 2);
  // The frame that ends a round and the one that begins the next are one
  // moment: it takes 100 ms a round, however long the going round.
  const double rounds = msBetween(asked, arrivals[6].at);
  EXPECT_GE(rounds, 200.0);
  EXPECT_LT(rounds, 400.0);
}

// One frame, or all stamped alike, has no length to go by: flooding the network
// with it would be the worst thing it could do.
TEST(PhantomPcapPlayer, ACaptureWithNoLengthDoesNotFloodWhenLooped) {
  Playing take(writeNumbered("single.pcap", 1, 0));
  take.player.setLoop(true);
  take.player.setRate(100.0); // a round every 10 ms: still no flood
  take.player.play();
  std::this_thread::sleep_for(100ms);
  take.player.stop();
  EXPECT_GE(take.sink->count(), 2u);
  EXPECT_LT(take.sink->count(), 30u);
}

TEST(PhantomPcapPlayer, TheClockRunsMutedAndNothingIsSent) {
  Playing take(writeNumbered("mute.pcap", 3, 50));
  take.player.setMute(true);
  EXPECT_TRUE(take.player.mute());
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->count(), 0u);
  EXPECT_NEAR(take.player.position(), 0.1, 1e-9);

  take.player.setMute(false);
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->count(), 3u);
}

TEST(PhantomPcapPlayer, AFilterChoosesWhatIsHeard) {
  const auto path = writeCapture("filter.pcap",
                                 {{0, udpFrame(2368, text("wanted"))},
                                  {10, udpFrame(9000, text("other"))},
                                  {20, ethernet(0x0800, ipv4(6, Bytes(20, 0)))},
                                  {30, udpFrame(2368, text("again"))}});
  Playing take(path);
  take.player.setFilter("udp port 2368");
  EXPECT_EQ(take.player.filter(), "udp port 2368");
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"wanted", "again"}));
  // The filter says what is sent, and does not shorten the take.
  EXPECT_NEAR(take.player.position(), 0.03, 1e-9);

  // One that does not compile sends nothing, and says so.
  take.sink->clear();
  take.player.setFilter("not a filter (");
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->count(), 0u);
  EXPECT_NE(take.player.status().find("not a filter"), std::string::npos);

  // Mended, it sends again, a capture of a different link layer or not.
  take.player.setFilter("");
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->count(), 4u);
}

TEST(PhantomPcapPlayer, CuesThenStartsOnTheMixClock) {
  Playing take(writeNumbered("cue.pcap", 3, 1000));
  std::atomic<double> mix{10.0};
  take.player.setMixClock([&] { return mix.load(); });

  take.player.cue(1.0);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Paused);
  EXPECT_EQ(take.sink->count(), 0u);

  // A moment 200 ms ahead on the mix clock: at it the frame at 1 s goes.
  const auto asked = std::chrono::steady_clock::now();
  take.player.playAt(10.2, 1.0);
  EXPECT_TRUE(take.player.isPlaying());
  EXPECT_DOUBLE_EQ(take.player.position(), 1.0); // not yet moving
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 1; }, 1000ms));
  EXPECT_EQ(take.sink->payloads().front(), "1");
  const double waited = msBetween(asked, take.sink->arrivals().front().at);
  EXPECT_GE(waited, 195.0);
  EXPECT_LT(waited, 500.0);
  take.player.stop();
}

// Told too late, a player starts where it would have been by now, so it is
// still with whatever was told in time.
TEST(PhantomPcapPlayer, ToldToStartTooLateItIsWhereItWouldHaveBeen) {
  Playing take(writeNumbered("late.pcap", 5, 200));
  take.player.setMixClock([] { return 10.5; });
  take.player.playAt(10.0, 0.0); // half a second ago
  EXPECT_GE(take.player.position(), 0.5);
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  // 0.0, 0.2 and 0.4 have gone by.
  EXPECT_EQ(take.sink->payloads(), (Strings{"3", "4"}));
}

TEST(PhantomPcapPlayer, SaysWhyItCannotPlay) {
  PhPcapPlayer player;
  player.open();
  EXPECT_EQ(player.status(), "Choose a capture to play.");
  player.play();
  ASSERT_TRUE(waitFor(
      [&] { return player.playbackState() == PhPlaybackState::Stopped; }));

  player.setPath(pathText(scratchFile("still-no-such-file.pcap")));
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  player.play();
  ASSERT_TRUE(waitFor(
      [&] { return player.playbackState() == PhPlaybackState::Stopped; }));
  EXPECT_NE(player.status().find("still-no-such-file"), std::string::npos);

  // Pointed at something it can play, it plays.
  player.setPath(pathText(writeNumbered("recovered.pcap", 1, 0)));
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  auto sink = std::make_shared<MemorySink>();
  player.setSink(sink);
  player.play();
  ASSERT_TRUE(waitFor([&] { return sink->count() == 1; }));
}

TEST(PhantomPcapPlayer, PlaysACutOffRecordingAndSaysSo) {
  const auto path = writeNumbered("cut-player.pcap", 3, 10);
  std::filesystem::resize_file(path, std::filesystem::file_size(path) - 2);
  Playing take(path);
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1"}));
  EXPECT_NE(take.player.status().find("stops early"), std::string::npos);
}

TEST(PhantomPcapPlayer, ChangingTheFileStartsOver) {
  Playing take(writeNumbered("first.pcap", 3, 1000));
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 1; }));
  take.player.setPath(pathText(writeNumbered("second.pcap", 2, 10)));
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Stopped);
  EXPECT_DOUBLE_EQ(take.player.position(), 0.0);
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  take.sink->clear();
  take.player.play();
  ASSERT_TRUE(waitFor(
      [&] { return take.player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_EQ(take.sink->payloads(), (Strings{"0", "1"}));
}

TEST(PhantomPcapPlayer, ClosesFromAnyStateAndOpensAgain) {
  Playing take(writeNumbered("close.pcap", 3, 60000));
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 1; }));
  // In the middle of waiting a minute for the next frame.
  const auto before = std::chrono::steady_clock::now();
  take.player.close();
  EXPECT_LT(msBetween(before, std::chrono::steady_clock::now()), 500.0);
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Stopped);
  take.player.close();

  take.sink->clear();
  take.player.open();
  ASSERT_TRUE(waitFor([&] { return take.player.isCued(); }));
  take.player.play();
  ASSERT_TRUE(waitFor([&] { return take.sink->count() >= 1; }));
  EXPECT_EQ(take.sink->payloads().front(), "0");

  PhPcapPlayer::stopAll();
  EXPECT_EQ(take.player.playbackState(), PhPlaybackState::Stopped);
}

// ── Onto the network ──────────────────────────────────────────────────────

namespace {
// A socket on a free loopback port, drained without blocking.
struct Listener {
  PhUdpSocket socket;
  uint16_t port = 0;

  Listener() {
    EXPECT_TRUE(socket.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
    socket.setBlocking(false);
    port = socket.localEndpoint().port();
  }

  std::vector<std::string> hear(size_t count) {
    std::vector<std::string> heard;
    waitFor([&] {
      char buffer[65536];
      PhEndpoint from;
      long n;
      while ((n = socket.receiveFrom(buffer, sizeof(buffer), from)) > 0)
        heard.emplace_back(buffer, size_t(n));
      return heard.size() >= count;
    });
    return heard;
  }
};
} // namespace

TEST(PhantomPcapUdpSink, SendsTheDatagramInAFrameToTheCapturedPort) {
  Listener listener;
  const Bytes frame = udpFrame(listener.port, text("to the port"));
  PhPcapUdpSink sink;
  EXPECT_EQ(sink.target(), "127.0.0.1");
  sink.deliver(frameOf(frame));
  EXPECT_EQ(listener.hear(1), (Strings{"to the port"}));
  EXPECT_EQ(sink.stats().sent, 1u);
}

TEST(PhantomPcapUdpSink, MapsPortsItIsToldToAndNoOthers) {
  Listener mapped;
  Listener direct;
  PhPcapUdpSink sink;
  sink.setPortMap(std::format("2368={}", mapped.port));
  EXPECT_EQ(sink.portMap(), std::format("2368={}", mapped.port));

  const Bytes toMapped = udpFrame(2368, text("mapped"));
  const Bytes toDirect = udpFrame(direct.port, text("direct"));
  sink.deliver(frameOf(toMapped));
  sink.deliver(frameOf(toDirect));
  EXPECT_EQ(mapped.hear(1), (Strings{"mapped"}));
  EXPECT_EQ(direct.hear(1), (Strings{"direct"}));
}

TEST(PhantomPcapUdpSink, SaysWhatItCouldNotReadOfAPortMap) {
  Listener good;
  PhPcapUdpSink sink;
  sink.setPortMap(std::format("nonsense, 99999=1, 2368={}", good.port));
  const Bytes frame = udpFrame(2368, text("x"));
  sink.deliver(frameOf(frame));
  EXPECT_EQ(good.hear(1), (Strings{"x"}));
  EXPECT_NE(sink.describe().find("nonsense"), std::string::npos);

  sink.setPortMap("");
  const Bytes more = udpFrame(good.port, text("y"));
  sink.deliver(frameOf(more));
  EXPECT_EQ(good.hear(1), (Strings{"y"}));
  EXPECT_EQ(sink.describe().find("nonsense"), std::string::npos);
}

TEST(PhantomPcapUdpSink, CountsWhatItCannotSend) {
  PhPcapUdpSink sink;
  const Bytes tcp = ethernet(0x0800, ipv4(6, Bytes(20, 0)));
  sink.deliver(frameOf(tcp));
  Bytes cut = udpFrame(9000, text("this is longer than what was kept"));
  cut.resize(50);
  sink.deliver(frameOf(cut));
  Bytes bad = udpFrame(9000, text("x"));
  bad[14] = 0x41;
  sink.deliver(frameOf(bad));
  const auto stats = sink.stats();
  EXPECT_EQ(stats.sent, 0u);
  EXPECT_EQ(stats.skipped, 1u);
  EXPECT_EQ(stats.truncated, 1u);
  EXPECT_EQ(stats.malformed, 1u);
  const std::string said = sink.describe();
  EXPECT_NE(said.find("not UDP"), std::string::npos);
  EXPECT_NE(said.find("cut short"), std::string::npos);
  EXPECT_NE(said.find("malformed"), std::string::npos);

  sink.setTarget("no-such-host.invalid");
  const Bytes frame = udpFrame(9000, text("x"));
  sink.deliver(frameOf(frame));
  EXPECT_EQ(sink.stats().failed, 1u);
  EXPECT_NE(sink.describe().find("no-such-host.invalid"), std::string::npos);
}

// A datagram bigger than the capture's frames: it has to arrive whole.
TEST(PhantomPcapUdpSink, SendsAFragmentedDatagramOnceWhole) {
  Listener listener;
  const Bytes payload = longPayload(4000);
  const Bytes whole = udp(listener.port, payload);
  PhPcapUdpSink sink;
  size_t at = 0;
  const size_t piece = 1480;
  while (at < whole.size()) {
    const size_t size = std::min(piece, whole.size() - at);
    const bool more = at + size < whole.size();
    const Bytes part(whole.begin() + at, whole.begin() + at + size);
    const Bytes frame = ethernet(
        0x0800, ipv4(17, part, 7, uint16_t((more ? 0x2000 : 0) | (at / 8))));
    sink.deliver(frameOf(frame));
    at += size;
  }
  const auto heard = listener.hear(1);
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(Bytes(heard[0].begin(), heard[0].end()), payload);
}

// The whole way: a file, the player, a socket, and something listening.
TEST(PhantomPcapPlayer, ItsDatagramsArriveOverTheNetworkInOrder) {
  Listener listener;
  std::vector<TimedFrame> frames;
  for (int i = 0; i < 20; ++i)
    frames.push_back({i * 5, udpFrame(2368, text(std::to_string(i)))});
  const auto path = writeCapture("network.pcap", frames);

  auto sink = std::make_shared<PhPcapUdpSink>();
  sink->setPortMap(std::format("2368={}", listener.port));
  PhPcapPlayer player;
  player.setSink(sink);
  player.setPath(pathText(path));
  player.open();
  player.play();
  const auto heard = listener.hear(frames.size());
  ASSERT_EQ(heard.size(), frames.size());
  for (size_t i = 0; i < heard.size(); ++i)
    EXPECT_EQ(heard[i], std::to_string(i));
  ASSERT_TRUE(waitFor(
      [&] { return player.playbackState() == PhPlaybackState::Ended; }));
  EXPECT_NE(player.status().find("20 sent to 127.0.0.1"), std::string::npos);
}

// ── The node ──────────────────────────────────────────────────────────────

namespace {
struct LoadedNode : PhPcapPlayerNode {
  using PhPcapPlayerNode::onLoad;
  using PhPcapPlayerNode::onStart;
  using PhPcapPlayerNode::onStop;
  using PhPcapPlayerNode::onUnload;
};

// Each one a new value: an input only counts as pulsed when it changes.
void pulse(PhGraphNode &node, const char *pin) {
  static int count = 0;
  node.findInput(pin)->setValue(PhVariant(++count));
}
} // namespace

TEST(PhantomPcapNode, ItsSettingsSurviveAProject) {
  PhPcapPlayerNode saved;
  saved.setPath("project://take.pcap");
  saved.setTarget("192.168.1.50");
  saved.setPortMap("2368=12368");
  saved.setFilter("udp port 2368");
  saved.setLoop(true);
  saved.setRate(2.0);
  saved.setPlayOnStart(true);
  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  EXPECT_FALSE(archive.has("status"));

  PhPcapPlayerNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_EQ(loaded.path(), "project://take.pcap");
  EXPECT_EQ(loaded.target(), "192.168.1.50");
  EXPECT_EQ(loaded.portMap(), "2368=12368");
  EXPECT_EQ(loaded.filter(), "udp port 2368");
  EXPECT_TRUE(loaded.loop());
  EXPECT_DOUBLE_EQ(loaded.rate(), 2.0);
  EXPECT_TRUE(loaded.playOnStart());
}

// What a timeline and a Transport node find it by.
TEST(PhantomPcapNode, OffersItsTransport) {
  PhPcapPlayerNode node;
  EXPECT_NE(node.transport(), nullptr);
  EXPECT_EQ(phFindTransport(&node), node.transport());
}

TEST(PhantomPcapNode, ItsPinsDriveThePlayerAndReportIt) {
  Listener listener;
  std::vector<TimedFrame> frames;
  for (int i = 0; i < 3; ++i)
    frames.push_back({i * 20, udpFrame(2368, text(std::to_string(i)))});

  LoadedNode node;
  node.setPath(pathText(writeCapture("node.pcap", frames)));
  node.setPortMap(std::format("2368={}", listener.port));
  node.onLoad();
  node.onStart();
  node.process();
  EXPECT_FALSE(node.transport()->isPlaying()); // waits for its trigger

  pulse(node, "play");
  node.process();
  EXPECT_TRUE(node.transport()->isPlaying());
  EXPECT_TRUE(node.findOutput("playing")->value().toBool());

  EXPECT_EQ(listener.hear(3), (Strings{"0", "1", "2"}));
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return node.transport()->playbackState() == PhPlaybackState::Ended;
  }));
  EXPECT_FALSE(node.findOutput("playing")->value().toBool());
  EXPECT_NEAR(node.findOutput("position")->value().toReal(), 0.04, 1e-9);
  EXPECT_NE(node.status().find("3 sent"), std::string::npos);
  node.onStop();
  node.onUnload();
}

namespace {
// Plays a take through the node and gathers what came out of its data pin.
struct PlayedToTheGraph {
  std::string data;
  int pulses = 0;
};
PlayedToTheGraph playToTheGraph(LoadedNode &node) {
  PlayedToTheGraph out;
  auto *played = node.findOutput("played");
  uint64_t seen = played->revision();
  node.onLoad();
  node.onStart();
  pulse(node, "play");
  node.process();
  waitFor([&] {
    node.process();
    if (played->revision() != seen) {
      seen = played->revision();
      out.data += node.findOutput("data")->value().toString();
      ++out.pulses;
    }
    return node.transport()->playbackState() == PhPlaybackState::Ended;
  });
  node.process(); // what came with the end
  if (played->revision() != seen) {
    out.data += node.findOutput("data")->value().toString();
    ++out.pulses;
  }
  node.onStop();
  node.onUnload();
  return out;
}
} // namespace

// A serial or a TCP take goes back into the graph -- to a Serial Write -- and
// nowhere else.
TEST(PhantomPcapNode, GraphGivesThePayloadsToTheGraphAndSendsNothing) {
  Listener listener;
  const auto path =
      writeCapture("graph.pcap", {{0, udpFrame(2368, text("ab"))},
                                  {30, udpFrame(2368, text("cd"))},
                                  {60, udpFrame(2368, text("ab"))}});
  LoadedNode node;
  node.setPath(pathText(path));
  node.setPortMap(std::format("2368={}", listener.port));
  node.setOutput(PhPcapOutput::Graph);
  const PlayedToTheGraph out = playToTheGraph(node);
  EXPECT_EQ(out.data, "abcdab");
  EXPECT_GE(out.pulses, 2); // 30 ms apart: not all in one step
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_TRUE(listener.hear(0).empty());

  // The output is kept by name.
  PhPcapPlayerNode saved;
  saved.setOutput(PhPcapOutput::Graph);
  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  EXPECT_EQ(archive.find("output")->asString(), "Graph");
  PhPcapPlayerNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_EQ(loaded.output(), PhPcapOutput::Graph);
}

TEST(PhantomPcapNode, ASocketTakeComesOutOfTheDataPinToo) {
  Listener listener;
  const auto path =
      writeCapture("both.pcap", {{0, udpFrame(2368, text("x"))},
                                 {20, udpFrame(2368, text("y"))}});
  LoadedNode node;
  node.setPath(pathText(path));
  node.setPortMap(std::format("2368={}", listener.port));
  const PlayedToTheGraph out = playToTheGraph(node);
  EXPECT_EQ(out.data, "xy");
  EXPECT_EQ(listener.hear(2), (Strings{"x", "y"}));
}

TEST(PhantomPcapNode, PlaysOnStartWhenAskedTo) {
  LoadedNode node;
  node.setPath(pathText(writeNumbered("onstart.pcap", 2, 60000)));
  node.setPlayOnStart(true);
  node.onLoad();
  node.onStart();
  EXPECT_TRUE(node.transport()->isPlaying());
  node.onStop();
  EXPECT_EQ(node.transport()->playbackState(), PhPlaybackState::Stopped);
  node.onUnload();
}

// ── Recording ─────────────────────────────────────────────────────────────
// Capturing takes a driver and privileges no test machine can be counted on to
// have, so libpcap's capturing half is stood in for here, through the same
// table the real one comes in. One test at the end uses the real one, where it
// is.

namespace {

// A network interface and libpcap's view of it, in one.
struct FakeLive {
  struct Queued {
    int64_t timeNs;
    Bytes bytes;
    uint32_t wire;
  };

  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Queued> frames;
  bool breakPending = false;
  bool nonBlocking = false;

  // How it behaves.
  bool blockUntilAsked = false;   // reads wait with no timeout, as Linux's can
  bool holdUntilDraining = false; // frames stay in the kernel until the end
  bool endless = false;           // there is always another frame
  bool failReads = false;
  bool refuseCreate = false;
  bool refuseFilter = false;
  bool refuseSend = false;
  int activateResult = 0;
  int precision = PCAP_TSTAMP_PRECISION_NANO;
  std::chrono::milliseconds activateTakes{0};
  pcap_stat stats{};
  std::vector<std::string> deviceLines; // name, description, name, ...

  // What it was asked.
  std::string opened;
  std::string filter;
  int snapLength = 0;
  int promiscuous = -1;
  int bufferBytes = 0;
  int timeoutMs = 0;
  int askedPrecision = -1;
  int programsFreed = 0;
  int closed = 0;
  std::vector<Bytes> sentFrames;

  // What it hands out.
  pcap_pkthdr header{};
  Bytes current;
  std::vector<pcap_if_t> deviceList;

  void push(int64_t timeNs, const Bytes &bytes, uint32_t wire = 0) {
    {
      std::lock_guard lock(mutex);
      frames.push_back({timeNs, bytes, wire ? wire : uint32_t(bytes.size())});
    }
    wake.notify_all();
  }
};

FakeLive *gFake = nullptr;
pcap_t *fakeHandle() { return reinterpret_cast<pcap_t *>(gFake); }

const PhPcapApi kFakeApi = {
    // findalldevs
    [](pcap_if_t **all, char *) -> int {
      auto &list = gFake->deviceList;
      list.assign(gFake->deviceLines.size() / 2, pcap_if_t{});
      for (size_t i = 0; i < list.size(); ++i) {
        list[i].name = gFake->deviceLines[i * 2].data();
        list[i].description = gFake->deviceLines[i * 2 + 1].empty()
                                  ? nullptr
                                  : gFake->deviceLines[i * 2 + 1].data();
        list[i].next = i + 1 < list.size() ? &list[i + 1] : nullptr;
      }
      *all = list.empty() ? nullptr : list.data();
      return 0;
    },
    // freealldevs
    [](pcap_if_t *) {},
    // create
    [](const char *device, char *error) -> pcap_t * {
      if (gFake->refuseCreate) {
        std::strcpy(error, "no such thing");
        return nullptr;
      }
      gFake->opened = device;
      return fakeHandle();
    },
    // set_snaplen
    [](pcap_t *, int bytes) -> int {
      gFake->snapLength = bytes;
      return 0;
    },
    // set_promisc
    [](pcap_t *, int on) -> int {
      gFake->promiscuous = on;
      return 0;
    },
    // set_timeout
    [](pcap_t *, int ms) -> int {
      gFake->timeoutMs = ms;
      return 0;
    },
    // set_buffer_size
    [](pcap_t *, int bytes) -> int {
      gFake->bufferBytes = bytes;
      return 0;
    },
    // set_tstamp_type
    [](pcap_t *, int) -> int { return 0; },
    // set_tstamp_precision
    [](pcap_t *, int precision) -> int {
      gFake->askedPrecision = precision;
      return 0;
    },
    // get_tstamp_precision
    [](pcap_t *) -> int { return gFake->precision; },
    // activate
    [](pcap_t *) -> int {
      std::this_thread::sleep_for(gFake->activateTakes);
      return gFake->activateResult;
    },
    // geterr
    [](pcap_t *) -> char * {
      static char text[] = "what the fake says went wrong";
      return text;
    },
    // statustostr
    [](int status) -> const char * {
      return status > 0 ? "a warning" : "a failure";
    },
    // close
    [](pcap_t *) { ++gFake->closed; },
    // datalink
    [](pcap_t *) -> int { return DLT_EN10MB; },
    // compile
    [](pcap_t *, bpf_program *, const char *text, int, bpf_u_int32) -> int {
      if (gFake->refuseFilter)
        return PCAP_ERROR;
      gFake->filter = text;
      return 0;
    },
    // setfilter
    [](pcap_t *, bpf_program *) -> int { return 0; },
    // freecode
    [](bpf_program *) { ++gFake->programsFreed; },
    // next_ex
    [](pcap_t *, pcap_pkthdr **header, const u_char **data) -> int {
      FakeLive &fake = *gFake;
      std::unique_lock lock(fake.mutex);
      const auto ready = [&] {
        return fake.breakPending || fake.failReads || fake.endless ||
               !fake.frames.empty();
      };
      if (fake.blockUntilAsked && !fake.nonBlocking)
        fake.wake.wait(lock, ready);
      else if (!fake.nonBlocking)
        fake.wake.wait_for(lock, 5ms, ready);
      if (fake.breakPending) {
        fake.breakPending = false;
#ifdef _WIN32
        // What Npcap's read does with the batch it has just taken from the
        // driver, when it wakes to find itself told to break.
        fake.frames.clear();
#endif
        return PCAP_ERROR_BREAK;
      }
      if (fake.failReads)
        return PCAP_ERROR;
      if (fake.holdUntilDraining && !fake.nonBlocking)
        return 0;
      if (fake.endless)
        fake.frames.push_back(
            {kStartNs, udpFrame(2368, text("again and again")), 57});
      if (fake.frames.empty())
        return 0;

      const FakeLive::Queued next = std::move(fake.frames.front());
      fake.frames.pop_front();
      fake.current = next.bytes;
      const int64_t perSecond =
          fake.precision == PCAP_TSTAMP_PRECISION_NANO ? 1000000000 : 1000000;
      const int64_t units =
          next.timeNs /
          (fake.precision == PCAP_TSTAMP_PRECISION_NANO ? 1 : 1000);
      fake.header.ts.tv_sec =
          static_cast<decltype(fake.header.ts.tv_sec)>(units / perSecond);
      fake.header.ts.tv_usec =
          static_cast<decltype(fake.header.ts.tv_usec)>(units % perSecond);
      fake.header.caplen = static_cast<bpf_u_int32>(fake.current.size());
      fake.header.len = next.wire;
      *header = &fake.header;
      *data = fake.current.data();
      return 1;
    },
    // breakloop
    [](pcap_t *) {
      {
        std::lock_guard lock(gFake->mutex);
        gFake->breakPending = true;
      }
      gFake->wake.notify_all();
    },
    // setnonblock
    [](pcap_t *, int on, char *) -> int {
      {
        std::lock_guard lock(gFake->mutex);
        gFake->nonBlocking = on != 0;
      }
      gFake->wake.notify_all();
      return 0;
    },
    // stats
    [](pcap_t *, pcap_stat *out) -> int {
      std::lock_guard lock(gFake->mutex);
      *out = gFake->stats;
      return 0;
    },
    // sendpacket
    [](pcap_t *, const u_char *frame, int size) -> int {
      std::lock_guard lock(gFake->mutex);
      if (gFake->refuseSend)
        return PCAP_ERROR;
      gFake->sentFrames.emplace_back(frame, frame + size);
      return 0;
    },
};

struct ReadBack {
  int linkType = 0;
  std::vector<int64_t> times;
  std::vector<std::string> payloads;
  std::vector<size_t> wireLengths;
  std::string damage;
};

ReadBack readBack(const std::filesystem::path &path) {
  ReadBack out;
  PhPcapReader reader;
  std::string why;
  EXPECT_TRUE(reader.open(path, why)) << why;
  out.linkType = reader.linkType();
  PhPcapDatagramParser parser;
  PhPcapFrame frame;
  while (reader.next(frame)) {
    out.times.push_back(frame.timeNs);
    out.wireLengths.push_back(frame.wireLength);
    PhPcapDatagram datagram;
    out.payloads.push_back(
        parser.parse(frame, datagram) == PhPcapParse::Datagram
            ? std::string(reinterpret_cast<const char *>(datagram.payload),
                          datagram.size)
            : std::string());
  }
  out.damage = reader.damage();
  return out;
}

class PhantomPcapRecorderTest : public ::testing::Test {
protected:
  void SetUp() override {
    gFake = &fake;
    std::error_code ignored;
    std::filesystem::remove_all(dir(), ignored);
    std::filesystem::create_directories(dir());
    recorder.setApi(&kFakeApi);
    settings.device = "eth7";
    settings.path = pathText(dir() / "take.pcap");
    settings.filter = "udp";
  }
  void TearDown() override {
    recorder.close();
    gFake = nullptr;
  }

  static std::filesystem::path dir() { return scratchFile("recorded"); }

  bool becomes(PhPcapRecorder::State state, PhPcapRecorder &who) {
    return waitFor([&] { return who.state() == state; });
  }
  bool becomes(PhPcapRecorder::State state) { return becomes(state, recorder); }

  void take(const std::vector<std::string> &payloads) {
    recorder.start(settings);
    ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording)) << recorder.status();
    int64_t at = kStartNs;
    for (const std::string &payload : payloads)
      fake.push(at++, udpFrame(2368, text(payload)));
    recorder.stop();
    ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  }

  FakeLive fake;
  PhPcapRecorder recorder;
  PhPcapRecorder::Settings settings;
};

} // namespace

TEST_F(PhantomPcapRecorderTest, WhatCrossesTheInterfaceIsInTheFile) {
  EXPECT_EQ(recorder.status(), "Not recording.");
  EXPECT_FALSE(recorder.isActive());

  recorder.start(settings);
  EXPECT_TRUE(recorder.isActive());
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording)) << recorder.status();

  fake.push(kStartNs, udpFrame(2368, text("first")));
  fake.push(kStartNs + 7, udpFrame(2369, text("second")), 4000);
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 2; }));
  EXPECT_NE(recorder.status().find("Recording to"), std::string::npos);
  EXPECT_NE(recorder.status().find("2 packets"), std::string::npos);

  recorder.stop();
  EXPECT_FALSE(recorder.isActive());
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_NE(recorder.status().find("Saved"), std::string::npos);
  EXPECT_EQ(recorder.dropped(), 0u);
  EXPECT_EQ(fake.closed, 1);

  const ReadBack file = readBack(PhFilePath::fromUtf8(recorder.file()));
  EXPECT_EQ(file.linkType, DLT_EN10MB);
  EXPECT_EQ(file.payloads, (Strings{"first", "second"}));
  EXPECT_EQ(file.times, (std::vector<int64_t>{kStartNs, kStartNs + 7}));
  EXPECT_EQ(file.wireLengths[1], 4000u);
  EXPECT_TRUE(file.damage.empty());
}

TEST_F(PhantomPcapRecorderTest, OpensTheInterfaceAsAsked) {
  settings.device = "\\Device\\NPF_{ABC}";
  settings.filter = "udp port 2368";
  settings.snapLength = 2000;
  settings.promiscuous = true;
  settings.bufferBytes = 8 * 1024 * 1024;
  take({});
  EXPECT_EQ(fake.opened, "\\Device\\NPF_{ABC}");
  EXPECT_EQ(fake.filter, "udp port 2368");
  EXPECT_EQ(fake.snapLength, 2000);
  EXPECT_EQ(fake.promiscuous, 1);
  EXPECT_EQ(fake.bufferBytes, 8 * 1024 * 1024);
  EXPECT_GT(fake.timeoutMs, 0);
  EXPECT_EQ(fake.askedPrecision, PCAP_TSTAMP_PRECISION_NANO);
  EXPECT_EQ(fake.programsFreed, 1);
}

// No filter is no filter, not a filter that matches nothing.
TEST_F(PhantomPcapRecorderTest, AnEmptyFilterTakesEverything) {
  settings.filter.clear();
  take({"x"});
  EXPECT_TRUE(fake.filter.empty());
  EXPECT_EQ(fake.programsFreed, 0);
  EXPECT_EQ(recorder.packets(), 1u);
}

// A driver that cannot do nanoseconds gives microseconds, and says so.
TEST_F(PhantomPcapRecorderTest, TakesTheStampInWhateverResolutionItComes) {
  fake.precision = PCAP_TSTAMP_PRECISION_MICRO;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  fake.push(1'700'000'000'123'456'000, udpFrame(2368, text("x")));
  recorder.stop();
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  const ReadBack file = readBack(PhFilePath::fromUtf8(recorder.file()));
  EXPECT_EQ(file.times, (std::vector<int64_t>{1'700'000'000'123'456'000}));
}

TEST_F(PhantomPcapRecorderTest, NeverWritesOverATake) {
  take({"one"});
  const auto first = PhFilePath::fromUtf8(recorder.file());
  EXPECT_EQ(first.filename(), "take.pcap");
  take({"two"});
  const auto second = PhFilePath::fromUtf8(recorder.file());
  EXPECT_EQ(second.filename(), "take-001.pcap");
  take({"three"});
  EXPECT_EQ(PhFilePath::fromUtf8(recorder.file()).filename(), "take-002.pcap");

  EXPECT_EQ(readBack(first).payloads, (Strings{"one"}));
  EXPECT_EQ(readBack(second).payloads, (Strings{"two"}));
}

TEST_F(PhantomPcapRecorderTest, MakesTheFoldersItIsToldToSaveIn) {
  settings.path = pathText(dir() / "a" / "b" / "take.pcap");
  take({"x"});
  EXPECT_TRUE(std::filesystem::exists(dir() / "a" / "b" / "take.pcap"));
}

TEST_F(PhantomPcapRecorderTest, SaysWhatItStillNeeds) {
  settings.device.clear();
  recorder.start(settings);
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("interface"), std::string::npos);

  settings.device = "eth7";
  settings.path.clear();
  recorder.start(settings);
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("where to save"), std::string::npos);
}

TEST_F(PhantomPcapRecorderTest, SaysWhyItCannotCapture) {
  const auto saysWhenRefused = [&](int status, const char *word) {
    fake.activateResult = status;
    recorder.start(settings);
    ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
    EXPECT_FALSE(recorder.isActive());
    EXPECT_NE(recorder.status().find(word), std::string::npos)
        << recorder.status();
  };
  saysWhenRefused(PCAP_ERROR_PERM_DENIED, "No permission");
  saysWhenRefused(PCAP_ERROR_PROMISC_PERM_DENIED, "No permission");
  saysWhenRefused(PCAP_ERROR_NO_SUCH_DEVICE, "no interface");
  saysWhenRefused(PCAP_ERROR_IFACE_NOT_UP, "not up");
  saysWhenRefused(PCAP_ERROR, "what the fake says");
  fake.activateResult = 0;

  fake.refuseFilter = true;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_NE(recorder.status().find("Filter \"udp\""), std::string::npos);
  fake.refuseFilter = false;

  fake.refuseCreate = true;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_NE(recorder.status().find("no such thing"), std::string::npos);

  // None of it left a file saying otherwise.
  EXPECT_FALSE(std::filesystem::exists(dir() / "take.pcap"));
  EXPECT_TRUE(recorder.file().empty());
}

TEST_F(PhantomPcapRecorderTest, AWarningGoesOnAndIsSaid) {
  fake.activateResult = PCAP_WARNING_PROMISC_NOTSUP;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  EXPECT_NE(recorder.status().find("a warning"), std::string::npos);
  recorder.close();
}

// Opening an interface can take a moment, and the caller is stepping a scene.
TEST_F(PhantomPcapRecorderTest, StartingTakesItsTimeElsewhere) {
  fake.activateTakes = 300ms;
  const auto before = std::chrono::steady_clock::now();
  recorder.start(settings);
  EXPECT_LT(msBetween(before, std::chrono::steady_clock::now()), 100.0);
  EXPECT_EQ(recorder.state(), PhPcapRecorder::State::Starting);
  EXPECT_EQ(recorder.status(), "Starting.");
  EXPECT_TRUE(recorder.isActive());
  // Told to stop meanwhile, it stops when it can.
  recorder.stop();
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_FALSE(recorder.isActive());
}

#ifndef _WIN32
// On Linux a read with no traffic may wait for ever, timeout or not. (On
// Windows the timeout always holds, and being told to break would lose frames.)
TEST_F(PhantomPcapRecorderTest, StopsAReadThatIsWaitingForNothing) {
  fake.blockUntilAsked = true;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  std::this_thread::sleep_for(20ms); // well into that read
  const auto before = std::chrono::steady_clock::now();
  recorder.stop();
  EXPECT_LT(msBetween(before, std::chrono::steady_clock::now()), 100.0);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_LT(msBetween(before, std::chrono::steady_clock::now()), 2000.0);
}
#endif

// What arrived before the stop but was still in the kernel belongs to the take.
TEST_F(PhantomPcapRecorderTest, TakesWhatIsLeftWhenItStops) {
  fake.holdUntilDraining = true;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  Strings expected;
  for (int i = 0; i < 500; ++i) {
    expected.push_back(std::to_string(i));
    fake.push(kStartNs + i, udpFrame(2368, text(expected.back())));
  }
  std::this_thread::sleep_for(20ms);
  EXPECT_EQ(recorder.packets(), 0u); // all of them still unread
  recorder.stop();
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(recorder.file())).payloads, expected);
}

// A stream that does not pause must not be able to hold up the end of a take.
TEST_F(PhantomPcapRecorderTest, ATrafficThatNeverEndsDoesNotHoldItUp) {
  fake.endless = true;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  ASSERT_TRUE(waitFor([&] { return recorder.packets() > 100; }));
  recorder.stop();
  ASSERT_TRUE(waitFor(
      [&] { return recorder.state() == PhPcapRecorder::State::Idle; }, 5000ms));
  const ReadBack file = readBack(PhFilePath::fromUtf8(recorder.file()));
  EXPECT_FALSE(file.payloads.empty());
  EXPECT_TRUE(file.damage.empty());
  EXPECT_EQ(file.payloads.size(), recorder.packets());
}

TEST_F(PhantomPcapRecorderTest, ACableThatGoesLeavesWhatWasRecorded) {
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  fake.push(kStartNs, udpFrame(2368, text("before")));
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 1; }));
  {
    std::lock_guard lock(fake.mutex);
    fake.failReads = true;
  }
  fake.wake.notify_all();

  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_FALSE(recorder.isActive());
  const std::string status = recorder.status();
  EXPECT_NE(status.find("The capture stopped"), std::string::npos) << status;
  EXPECT_NE(status.find("What was recorded"), std::string::npos) << status;
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(recorder.file())).payloads,
            (Strings{"before"}));
}

TEST_F(PhantomPcapRecorderTest, CountsWhatWasLostWhoeverLostIt) {
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  {
    std::lock_guard lock(fake.mutex);
    fake.stats.ps_drop = 5;
    fake.stats.ps_ifdrop = 2;
  }
  ASSERT_TRUE(waitFor([&] { return recorder.dropped() == 7; }));
  EXPECT_NE(recorder.status().find("7 lost"), std::string::npos);
  recorder.stop();
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_NE(recorder.status().find("7 lost"), std::string::npos);
}

namespace {
// Where writing fails partway, as on a disk that fills up: a pipe whose other
// end goes away, or Linux's device for exactly this (macOS has none).
class FailingTarget {
public:
  FailingTarget() {
#ifdef _WIN32
    const std::wstring name = L"\\\\.\\pipe\\PhantomPcapTest-" +
                              std::to_wstring(GetCurrentProcessId());
    _server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND,
                               PIPE_TYPE_BYTE, 1, 1 << 20, 1 << 20, 0, nullptr);
    EXPECT_NE(_server, INVALID_HANDLE_VALUE);
    path = name;
#elif defined(__APPLE__)
    path = std::filesystem::temp_directory_path() /
           ("PhantomPcapTest-" + std::to_string(getpid()));
    std::filesystem::remove(path);
    EXPECT_EQ(mkfifo(path.c_str(), 0600), 0);
    // Opened first, so that the writer's open does not wait for one.
    _reader = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
    EXPECT_GE(_reader, 0);
    // A write with no reader left fails with EPIPE, after raising this.
    std::signal(SIGPIPE, SIG_IGN);
#else
    path = "/dev/full";
#endif
  }
  ~FailingTarget() {
    startFailing();
#ifdef __APPLE__
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
#endif
  }

  void startFailing() {
#ifdef _WIN32
    if (_server != INVALID_HANDLE_VALUE)
      CloseHandle(_server);
    _server = INVALID_HANDLE_VALUE;
#elif defined(__APPLE__)
    if (_reader >= 0)
      ::close(_reader);
    _reader = -1;
#endif
  }

  std::filesystem::path path;

private:
#ifdef _WIN32
  HANDLE _server = INVALID_HANDLE_VALUE;
#elif defined(__APPLE__)
  int _reader = -1;
#endif
};
} // namespace

TEST(PhantomPcapFile, SaysWhenWritingFails) {
  FailingTarget target;
  PhPcapWriter writer;
  std::string why;
  ASSERT_TRUE(writer.open(target.path, DLT_EN10MB, why)) << why;
  target.startFailing();
  const Bytes bytes = udpFrame(2368, text("x"));
  ASSERT_TRUE(waitFor([&] {
    writer.write(kStartNs, bytes.data(), bytes.size(), bytes.size());
    return !writer.error().empty();
  }));
  EXPECT_NE(writer.error().find("disk"), std::string::npos);
  // From here it refuses rather than pretending.
  const uint64_t droppedBefore = writer.dropped();
  EXPECT_FALSE(
      writer.write(kStartNs, bytes.data(), bytes.size(), bytes.size()));
  EXPECT_EQ(writer.dropped(), droppedBefore + 1);
  writer.close();
  EXPECT_FALSE(writer.error().empty());
}

TEST_F(PhantomPcapRecorderTest, AFullDiskEndsTheTakeAndSaysSo) {
  FailingTarget target;
  settings.path = pathText(target.path);
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording)) << recorder.status();
  target.startFailing();
  fake.endless = true;
  fake.wake.notify_all();
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("disk"), std::string::npos)
      << recorder.status();
}

TEST_F(PhantomPcapRecorderTest, RecordsAgainAfterAFailure) {
  fake.activateResult = PCAP_ERROR;
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Idle));
  fake.activateResult = 0;
  take({"second try"});
  EXPECT_NE(recorder.status().find("Saved"), std::string::npos);
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(recorder.file())).payloads,
            (Strings{"second try"}));
}

TEST_F(PhantomPcapRecorderTest, StartingTwiceIsOneTake) {
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  const std::string file = recorder.file();
  recorder.start(settings);
  EXPECT_EQ(recorder.file(), file);
  EXPECT_TRUE(recorder.isActive());
  recorder.close();
  EXPECT_EQ(fake.closed, 1);
}

TEST_F(PhantomPcapRecorderTest, EveryRecorderStopsWhenThePluginGoes) {
  recorder.start(settings);
  ASSERT_TRUE(becomes(PhPcapRecorder::State::Recording));
  PhPcapRecorder::stopAll();
  EXPECT_EQ(recorder.state(), PhPcapRecorder::State::Idle);
  EXPECT_NE(recorder.status().find("Saved"), std::string::npos);
}

// The choices are asked for on the scene's thread, so they can only ever be
// what was last found out.
TEST_F(PhantomPcapRecorderTest, OffersInterfacesWithoutWaitingForThem) {
  fake.deviceLines = {"eth0", "Wired\tOne", "wlan0", ""};
  PhPcapDeviceList list;
  list.setApi(&kFakeApi);
  const std::string first = list.choices("");
  EXPECT_EQ(first.substr(0, 1), "\t"); // nothing chosen is a choice
  ASSERT_TRUE(waitFor(
      [&] { return list.choices("").find("eth0") != std::string::npos; }));
  EXPECT_GE(list.revision(), 1u);

  const std::string choices = list.choices("eth0");
  // One line each, a name and a label: no stray tab from the description, and
  // the name where there is no description.
  EXPECT_NE(choices.find("\neth0\tWired One"), std::string::npos) << choices;
  EXPECT_NE(choices.find("\nwlan0\twlan0"), std::string::npos) << choices;
  EXPECT_EQ(choices.find("not here"), std::string::npos);

  // Saved on another computer, or unplugged: still what is set, and shown so.
  const std::string gone = list.choices("eth9");
  EXPECT_NE(gone.find("eth9\teth9 (not here)"), std::string::npos) << gone;
}

// The whole way round: an interface, a file, the player, a socket.
TEST_F(PhantomPcapRecorderTest, WhatIsRecordedPlaysBackOverTheNetwork) {
  Listener listener;
  take({"zero", "one", "two"});

  auto sink = std::make_shared<PhPcapUdpSink>();
  sink->setPortMap(std::format("2368={}", listener.port));
  PhPcapPlayer player;
  player.setSink(sink);
  player.setPath(recorder.file());
  player.open();
  player.play();
  EXPECT_EQ(listener.hear(3), (Strings{"zero", "one", "two"}));
}

TEST(PhantomPcapLive, SaysWhatIsMissingWithoutNpcap) {
#ifndef _WIN32
  GTEST_SKIP() << "only Windows needs anything installed";
#else
  std::string why;
  if (phPcapLiveApi(why))
    GTEST_SKIP() << "Npcap is installed here";
  EXPECT_NE(why.find("npcap.com"), std::string::npos) << why;

  PhPcapRecorder recorder;
  PhPcapRecorder::Settings settings;
  settings.device = "whatever";
  settings.path = pathText(scratchFile("no-npcap.pcap"));
  recorder.start(settings);
  ASSERT_TRUE(
      waitFor([&] { return recorder.state() == PhPcapRecorder::State::Idle; }));
  EXPECT_NE(recorder.status().find("npcap.com"), std::string::npos);
  EXPECT_FALSE(std::filesystem::exists(scratchFile("no-npcap.pcap")));
  // And nothing to choose from is not a failure.
  PhPcapDeviceList list;
  EXPECT_EQ(list.choices(""), "\tChoose an interface");
#endif
}

// The one test of the real thing: datagrams sent to this computer, caught on
// its loopback interface. Where capturing is not possible (no Npcap, no
// privileges) it says why and passes for skipped.
TEST(PhantomPcapLive, RecordsWhatCrossesTheLoopback) {
  std::string why;
  const PhPcapApi *api = phPcapLiveApi(why);
  if (!api)
    GTEST_SKIP() << why;
  const auto devices = phPcapDevices(*api, why);
  const auto loopback =
      std::find_if(devices.begin(), devices.end(),
                   [](const PhPcapDevice &d) { return d.loopback; });
  if (loopback == devices.end())
    GTEST_SKIP() << "no loopback interface to capture on. " << why;

  const auto path = scratchFile("live") / "loopback.pcap";
  std::error_code ignored;
  std::filesystem::remove_all(path.parent_path(), ignored);

  // A port of its own, so only this test's traffic is kept.
  Listener listener;
  PhPcapRecorder recorder;
  PhPcapRecorder::Settings settings;
  settings.device = loopback->name;
  settings.path = pathText(path);
  settings.filter = std::format("udp port {}", listener.port);
  recorder.start(settings);
  ASSERT_TRUE(waitFor(
      [&] { return recorder.state() != PhPcapRecorder::State::Starting; }));
  if (recorder.state() != PhPcapRecorder::State::Recording)
    GTEST_SKIP() << recorder.status();

  PhUdpSocket sender;
  ASSERT_TRUE(sender.open());
  const PhEndpoint to(PhIpAddress::loopback(), listener.port);
  const std::string payload = "caught on the wire";
  // Over a little while: a capture just opened is not always listening yet.
  ASSERT_TRUE(waitFor([&] {
    sender.sendTo(payload.data(), payload.size(), to);
    std::this_thread::sleep_for(20ms);
    return recorder.packets() >= 1;
  }));
  const uint64_t sentAt =
      uint64_t(std::chrono::duration_cast<std::chrono::seconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count());
  recorder.stop();
  ASSERT_TRUE(
      waitFor([&] { return recorder.state() == PhPcapRecorder::State::Idle; }));

  const ReadBack file = readBack(path);
  ASSERT_FALSE(file.payloads.empty()) << recorder.status();
  EXPECT_EQ(file.payloads.front(), payload);
  // Stamped by the system clock, within reason.
  const int64_t stampSeconds = file.times.front() / 1000000000;
  EXPECT_LT(std::llabs(int64_t(sentAt) - stampSeconds), 30);
  EXPECT_TRUE(file.damage.empty());
}

// Stopping in the middle of a burst, with frames just read into libpcap's
// buffer. The driver counts them as received whatever becomes of them after
// that, so only the file can tell.
TEST(PhantomPcapLive, KeepsTheLastFramesOfABurst) {
  std::string why;
  const PhPcapApi *api = phPcapLiveApi(why);
  if (!api)
    GTEST_SKIP() << why;
  const auto devices = phPcapDevices(*api, why);
  const auto loopback =
      std::find_if(devices.begin(), devices.end(),
                   [](const PhPcapDevice &d) { return d.loopback; });
  if (loopback == devices.end())
    GTEST_SKIP() << "no loopback interface to capture on. " << why;

  const auto dir = scratchFile("live-burst");
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);

  Listener listener;
  PhUdpSocket sender;
  ASSERT_TRUE(sender.open());
  const PhEndpoint to(PhIpAddress::loopback(), listener.port);
  for (int round = 0; round < 5; ++round) {
    PhPcapRecorder recorder;
    PhPcapRecorder::Settings settings;
    settings.device = loopback->name;
    settings.path = pathText(dir / "burst.pcap");
    settings.filter = std::format("udp port {}", listener.port);
    recorder.start(settings);
    ASSERT_TRUE(waitFor(
        [&] { return recorder.state() != PhPcapRecorder::State::Starting; }));
    if (recorder.state() != PhPcapRecorder::State::Recording)
      GTEST_SKIP() << recorder.status();

    constexpr int kFrames = 5000;
    char payload[1200] = {};
    char drain[2048];
    PhEndpoint from;
    for (int i = 0; i < kFrames; ++i) {
      ASSERT_GT(sender.sendTo(payload, sizeof(payload), to), 0);
      if (i % 16 == 0)
        while (listener.socket.receiveFrom(drain, sizeof(drain), from) > 0) {
        }
    }
    recorder.stop(); // straight after the last one
    ASSERT_TRUE(waitFor(
        [&] { return recorder.state() == PhPcapRecorder::State::Idle; }));
    EXPECT_EQ(recorder.packets(), uint64_t(kFrames))
        << "round " << round << ": " << recorder.status();
    EXPECT_EQ(recorder.dropped(), 0u) << recorder.status();
  }
}

// ── The recorder node ─────────────────────────────────────────────────────

namespace {
struct RecorderNode : PhPcapRecorderNode {
  using PhPcapRecorderNode::onLoad;
  using PhPcapRecorderNode::onStart;
  using PhPcapRecorderNode::onStop;
  using PhPcapRecorderNode::onUnload;
  using PhPcapRecorderNode::recorder;
};

class PhantomPcapRecorderNodeTest : public ::testing::Test {
protected:
  void SetUp() override {
    gFake = &fake;
    std::error_code ignored;
    std::filesystem::remove_all(scratchFile("recorded-node"), ignored);
    node.recorder().setApi(&kFakeApi);
    node.setDevice("eth7");
    node.setPath(pathText(scratchFile("recorded-node") / "take.pcap"));
  }
  void TearDown() override {
    node.recorder().close();
    gFake = nullptr;
  }

  bool isState(PhPcapRecorder::State state) {
    return waitFor([&] { return node.recorder().state() == state; });
  }

  FakeLive fake;
  RecorderNode node;
};
} // namespace

TEST(PhantomPcapRecorderNode, ItsSettingsSurviveAProject) {
  PhPcapRecorderNode saved;
  saved.setPath("project://take.pcap");
  saved.setDevice("eth3");
  saved.setFilter("udp port 2368");
  saved.setSnapLength(2000);
  saved.setPromiscuous(true);
  saved.setBufferMegabytes(256);
  saved.setRecordOnStart(true);
  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  EXPECT_TRUE(archive.has("interface"));
  // What is happening now is not a setting.
  EXPECT_FALSE(archive.has("recording"));
  EXPECT_FALSE(archive.has("status"));
  EXPECT_FALSE(archive.has("lastFile"));

  PhPcapRecorderNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_EQ(loaded.path(), "project://take.pcap");
  EXPECT_EQ(loaded.device(), "eth3");
  EXPECT_EQ(loaded.filter(), "udp port 2368");
  EXPECT_EQ(loaded.snapLength(), 2000);
  EXPECT_TRUE(loaded.promiscuous());
  EXPECT_EQ(loaded.bufferMegabytes(), 256);
  EXPECT_TRUE(loaded.recordOnStart());
  EXPECT_FALSE(loaded.recording());
}

// What a new node starts with is what the design promises: nothing chosen for
// the user, and only the traffic that can be played back.
TEST(PhantomPcapRecorderNode, StartsNarrow) {
  PhPcapRecorderNode node;
  EXPECT_TRUE(node.device().empty());
  EXPECT_EQ(node.filter(), "udp");
  EXPECT_FALSE(node.promiscuous());
  EXPECT_FALSE(node.recordOnStart());

  node.setSnapLength(1);
  EXPECT_EQ(node.snapLength(), 64);
  node.setSnapLength(1 << 30);
  EXPECT_EQ(node.snapLength(), PhPcapWriter::kMaxSnapLength);
  node.setBufferMegabytes(0);
  EXPECT_EQ(node.bufferMegabytes(), 1);
  node.setBufferMegabytes(100000); // past what libpcap's int can say in bytes
  EXPECT_EQ(node.bufferMegabytes(), 2047);
}

// The panel finds the choices by the name in the property's metadata.
TEST(PhantomPcapRecorderNode, ThePanelCanAskForTheInterfaces) {
  PhPcapRecorderNode node;
  auto *type = node.getTypeInfo();
  ASSERT_NE(type, nullptr);
  auto *property = type->getProperty("interface");
  ASSERT_NE(property, nullptr);
  ASSERT_TRUE(property->hasMetadata("options_method"));
  const PhVariant method = property->getMetadata("options_method");
  const PhVariant choices = type->invoke(method.toString(), &node);
  ASSERT_TRUE(choices.isString());
  EXPECT_EQ(choices.toString().substr(0, 1), "\t");
}

TEST_F(PhantomPcapRecorderNodeTest, ItsPinsDriveAndReportATake) {
  node.onLoad();
  node.onStart();
  node.process();
  EXPECT_FALSE(node.recording()); // waits for its trigger

  pulse(node, "record");
  node.process();
  EXPECT_TRUE(node.recording());
  EXPECT_TRUE(node.findOutput("recording")->value().toBool());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Recording));

  fake.push(kStartNs, udpFrame(2368, text("pinned")));
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return node.findOutput("packets")->value().toReal() == 1.0;
  }));
  EXPECT_EQ(node.findOutput("lost")->value().toReal(), 0.0);

  pulse(node, "stop");
  node.process();
  EXPECT_FALSE(node.recording());
  EXPECT_FALSE(node.findOutput("recording")->value().toBool());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Idle));
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(node.lastFile())).payloads,
            (Strings{"pinned"}));
  EXPECT_NE(node.status().find("Saved"), std::string::npos);
  node.onUnload();
}

TEST_F(PhantomPcapRecorderNodeTest, TheRecordingPropertyDrivesItToo) {
  node.setRecording(true);
  EXPECT_TRUE(node.recording());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Recording));
  node.setRecording(false);
  EXPECT_FALSE(node.recording());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Idle));
}

TEST_F(PhantomPcapRecorderNodeTest, ASceneThatStopsEndsItsTake) {
  node.setRecordOnStart(true);
  node.onLoad();
  node.onStart();
  EXPECT_TRUE(node.recording());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Recording));
  fake.push(kStartNs, udpFrame(2368, text("in the scene")));

  node.onStop();
  EXPECT_FALSE(node.recording());
  ASSERT_TRUE(isState(PhPcapRecorder::State::Idle));
  node.onUnload();
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(node.lastFile())).payloads,
            (Strings{"in the scene"}));
}

// Closing with a take running finishes it: this is what a project closing does.
TEST_F(PhantomPcapRecorderNodeTest, UnloadingFinishesATake) {
  node.setRecording(true);
  ASSERT_TRUE(isState(PhPcapRecorder::State::Recording));
  fake.push(kStartNs, udpFrame(2368, text("kept")));
  node.onUnload();
  EXPECT_EQ(node.recorder().state(), PhPcapRecorder::State::Idle);
  EXPECT_EQ(readBack(PhFilePath::fromUtf8(node.lastFile())).payloads,
            (Strings{"kept"}));
}

// It can end by itself, and whoever watches the property has to hear of it.
TEST_F(PhantomPcapRecorderNodeTest, AFailureTurnsRecordingOff) {
  fake.activateResult = PCAP_ERROR_PERM_DENIED;
  node.setRecording(true);
  ASSERT_TRUE(isState(PhPcapRecorder::State::Idle));
  node.process();
  EXPECT_FALSE(node.recording());
  EXPECT_FALSE(node.findOutput("recording")->value().toBool());
  EXPECT_NE(node.status().find("No permission"), std::string::npos);
}

// ── Changing a frame for the wire ─────────────────────────────────────────

namespace {

constexpr size_t kIp = 14;   // after Ethernet
constexpr size_t kUdp4 = 34; // after IPv4
constexpr size_t kUdp6 = 54; // after IPv6
constexpr size_t kSource4 = kIp + 12;
constexpr size_t kSource6 = kIp + 8;

// The checks here are the receiver's, not the writer's: a good checksum makes
// the whole sum come to all ones, whatever way it was worked out.
uint32_t sumWords(const uint8_t *data, size_t size, uint32_t sum = 0) {
  for (size_t i = 0; i < size; i += 2)
    sum += (uint32_t(data[i]) << 8) | (i + 1 < size ? data[i + 1] : 0);
  return sum;
}
bool allOnes(uint32_t sum) {
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return sum == 0xffff;
}
bool ipv4HeaderIsGood(const Bytes &frame, size_t ip = kIp) {
  return allOnes(sumWords(frame.data() + ip, size_t(frame[ip] & 0x0f) * 4));
}
bool udpIsGood(const uint8_t *addresses, size_t addressBytes,
               const uint8_t *udp, size_t length) {
  uint32_t sum = sumWords(addresses, addressBytes);
  sum += 17;
  sum += uint32_t(length);
  return allOnes(sumWords(udp, length, sum));
}
bool udp4IsGood(const Bytes &frame) {
  return udpIsGood(frame.data() + kSource4, 8, frame.data() + kUdp4,
                   frame.size() - kUdp4);
}
uint16_t udpField(const Bytes &frame, size_t udp) {
  return uint16_t((frame[udp + 6] << 8) | frame[udp + 7]);
}

// A datagram as a sending computer's capture has it: its checksum not filled in
// but not zero either, and addressed to one machine.
Bytes outgoing(uint16_t port, const std::string &payload) {
  Bytes frame = udpFrame(port, text(payload));
  frame[0] = 0x02; // the group bit clear
  frame[kUdp4 + 6] = 0xBE;
  frame[kUdp4 + 7] = 0xEF;
  return frame;
}

Bytes outgoing6(uint16_t port, const std::string &payload) {
  Bytes frame = ethernet(0x86DD, ipv6(17, udp(port, text(payload))));
  frame[0] = 0x02;
  return frame;
}

constexpr std::array<uint8_t, 6> kMacA = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
constexpr std::array<uint8_t, 6> kMacB = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02};

PhIpAddress ip(const char *text) { return *PhIpAddress::fromString(text); }

// A datagram with a good checksum, as a receiver's capture has it.
Bytes goodUdp4(uint16_t port, const Bytes &payload) {
  Bytes datagram = udp(port, payload);
  const uint8_t addresses[8] = {192, 168, 1, 200, 192, 168, 1, 102};
  uint32_t sum = sumWords(addresses, 8);
  sum += 17;
  sum += uint32_t(datagram.size());
  sum = sumWords(datagram.data(), datagram.size(), sum);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  const uint16_t checksum = uint16_t(~sum);
  datagram[6] = uint8_t(checksum >> 8);
  datagram[7] = uint8_t(checksum);
  return datagram;
}

} // namespace

// A worked example from outside this code (Wikipedia, "IPv4 header checksum").
TEST(PhantomPcapRewriter, WorksOutAKnownHeaderChecksum) {
  Bytes frame = ethernet(0x0800, ipv4(17, udp(9000, Bytes(87, 0))));
  const uint8_t header[20] = {0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40,
                              0x00, 0x40, 0x11, 0x00, 0x00, 0xc0, 0xa8,
                              0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7};
  std::memcpy(frame.data() + kIp, header, 20);
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(frame), {}, out), PhPcapRewrite::Send);
  EXPECT_EQ(out[kIp + 10], 0xb8);
  EXPECT_EQ(out[kIp + 11], 0x61);
}

// What a receiver would otherwise drop, as Npcap's loopback showed it does.
TEST(PhantomPcapRewriter, FillsInTheChecksumsACaptureLeftOut) {
  const Bytes frame = outgoing(2368, "hello");
  ASSERT_FALSE(udp4IsGood(frame));
  ASSERT_FALSE(ipv4HeaderIsGood(frame));

  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(frame), {}, out), PhPcapRewrite::Send);
  EXPECT_TRUE(ipv4HeaderIsGood(out));
  EXPECT_TRUE(udp4IsGood(out));
  // And touches nothing else.
  ASSERT_EQ(out.size(), frame.size());
  for (size_t i = 0; i < frame.size(); ++i)
    if (i != kIp + 10 && i != kIp + 11 && i != kUdp4 + 6 && i != kUdp4 + 7)
      EXPECT_EQ(out[i], frame[i]) << i;
}

TEST(PhantomPcapRewriter, LeavesIpv4sNoChecksumAsItIs) {
  Bytes frame = udpFrame(2368, text("x"));
  frame[0] = 0x02;
  PhPcapRewriteRules rules;
  rules.destinationIp = ip("10.0.0.9");
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
  EXPECT_EQ(udpField(out, kUdp4), 0);
  EXPECT_TRUE(ipv4HeaderIsGood(out));
}

TEST(PhantomPcapRewriter, ChangesMacAddresses) {
  PhPcapRewriteRules rules;
  rules.destinationMac = kMacA;
  rules.sourceMac = kMacB;
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(outgoing(2368, "x")), rules, out),
            PhPcapRewrite::Send);
  EXPECT_TRUE(std::equal(kMacA.begin(), kMacA.end(), out.begin()));
  EXPECT_TRUE(std::equal(kMacB.begin(), kMacB.end(), out.begin() + 6));
}

// A rule naming one machine is not for traffic meant for many.
TEST(PhantomPcapRewriter, LeavesGroupDestinationsAlone) {
  PhPcapRewriteRules rules;
  rules.destinationMac = kMacA;
  rules.sourceMac = kMacB;
  rules.destinationIp = ip("10.0.0.9");
  rules.sourceIp = ip("10.0.0.1");

  const auto check = [&](const Bytes &frame) {
    Bytes out;
    ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
    EXPECT_TRUE(std::equal(out.begin(), out.begin() + 6, frame.begin()));
    EXPECT_TRUE(std::equal(out.begin() + kSource4 + 4,
                           out.begin() + kSource4 + 8,
                           frame.begin() + kSource4 + 4));
    // Who it comes from still changes, and its checksums stay right.
    EXPECT_TRUE(std::equal(kMacB.begin(), kMacB.end(), out.begin() + 6));
    EXPECT_EQ(out[kSource4], 10);
    EXPECT_TRUE(ipv4HeaderIsGood(out));
    EXPECT_TRUE(udp4IsGood(out));
  };

  // Broadcast, by its MAC and its address.
  Bytes broadcast = outgoing(2368, "x");
  std::fill(broadcast.begin(), broadcast.begin() + 6, uint8_t(0xff));
  std::fill(broadcast.begin() + kSource4 + 4, broadcast.begin() + kSource4 + 8,
            uint8_t(0xff));
  check(broadcast);

  // Multicast, by its MAC.
  Bytes multicast = outgoing(2368, "x");
  multicast[0] = 0x01;
  check(multicast);

  // Multicast, by its address alone.
  Bytes byAddress = outgoing(2368, "x");
  byAddress[kSource4 + 4] = 239;
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(byAddress), rules, out), PhPcapRewrite::Send);
  EXPECT_EQ(out[kSource4 + 4], 239);
  EXPECT_EQ(out[0], 0x02);
}

TEST(PhantomPcapRewriter, ChangesAddressesAndPortsWithChecksumsToMatch) {
  PhPcapRewriteRules rules;
  rules.destinationIp = ip("10.0.0.9");
  rules.sourceIp = ip("10.0.0.1");
  rules.ports[2368] = 12368;
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(outgoing(2368, "payload")), rules, out),
            PhPcapRewrite::Send);
  const uint8_t expected[8] = {10, 0, 0, 1, 10, 0, 0, 9};
  EXPECT_EQ(std::memcmp(out.data() + kSource4, expected, 8), 0);
  EXPECT_EQ((out[kUdp4 + 2] << 8) | out[kUdp4 + 3], 12368);
  EXPECT_EQ((out[kUdp4] << 8) | out[kUdp4 + 1], 5000); // who sent it stays
  EXPECT_TRUE(ipv4HeaderIsGood(out));
  EXPECT_TRUE(udp4IsGood(out));

  // A port it was not told of goes where it was going.
  ASSERT_EQ(phPcapRewrite(frameOf(outgoing(9000, "x")), rules, out),
            PhPcapRewrite::Send);
  EXPECT_EQ((out[kUdp4 + 2] << 8) | out[kUdp4 + 3], 9000);
}

TEST(PhantomPcapRewriter, FindsTheHeadersBehindAVlanTagAndKeepsPadding) {
  Bytes tagged(12, 0);
  tagged[0] = 0x02;
  put16(tagged, 0x8100);
  append(tagged, {0, 5});
  put16(tagged, 0x0800);
  append(tagged, ipv4(17, udp(2368, text("x"))));
  tagged.resize(64, 0); // padded to Ethernet's shortest
  tagged[tagged.size() - 1] = 0x7f;

  PhPcapRewriteRules rules;
  rules.destinationIp = ip("10.0.0.9");
  rules.destinationMac = kMacA;
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(tagged), rules, out), PhPcapRewrite::Send);
  ASSERT_EQ(out.size(), tagged.size());
  EXPECT_EQ(out.back(), 0x7f);
  EXPECT_EQ(out[12], 0x81); // the tag where it was
  EXPECT_EQ(out[18 + 16], 10);
  EXPECT_TRUE(ipv4HeaderIsGood(out, 18));
}

TEST(PhantomPcapRewriter, HandlesIpv6WhereAChecksumIsNotOptional) {
  const Bytes frame = outgoing6(2368, "six");
  ASSERT_EQ(udpField(frame, kUdp6), 0);
  PhPcapRewriteRules rules;
  rules.destinationIp = ip("2001:db8::9");
  rules.sourceIp = ip("2001:db8::1");
  rules.ports[2368] = 12368;
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
  const auto expected = ip("2001:db8::9").bytes();
  EXPECT_EQ(std::memcmp(out.data() + kSource6 + 16, expected.data(), 16), 0);
  EXPECT_NE(udpField(out, kUdp6), 0);
  EXPECT_TRUE(udpIsGood(out.data() + kSource6, 32, out.data() + kUdp6,
                        out.size() - kUdp6));

  // With options before the UDP header.
  Bytes options = {17, 0, 0, 0, 0, 0, 0, 0};
  append(options, udp(2368, text("opt")));
  Bytes extended = ethernet(0x86DD, ipv6(60, options));
  extended[0] = 0x02;
  ASSERT_EQ(phPcapRewrite(frameOf(extended), rules, out), PhPcapRewrite::Send);
  EXPECT_TRUE(udpIsGood(out.data() + kSource6, 32, out.data() + kUdp6 + 8,
                        out.size() - kUdp6 - 8));

  // Multicast is a matter of the address's first byte here.
  Bytes multicast = outgoing6(2368, "x");
  multicast[kSource6 + 16] = 0xff;
  ASSERT_EQ(phPcapRewrite(frameOf(multicast), rules, out), PhPcapRewrite::Send);
  EXPECT_EQ(out[kSource6 + 16], 0xff);
}

// An address of the other version cannot go in, and sending the frame unchanged
// would not be what was asked either.
TEST(PhantomPcapRewriter, RefusesAnAddressOfTheOtherIpVersion) {
  PhPcapRewriteRules six;
  six.destinationIp = ip("2001:db8::9");
  Bytes out;
  EXPECT_EQ(phPcapRewrite(frameOf(outgoing(2368, "x")), six, out),
            PhPcapRewrite::WrongVersion);
  PhPcapRewriteRules four;
  four.sourceIp = ip("10.0.0.1");
  EXPECT_EQ(phPcapRewrite(frameOf(outgoing6(2368, "x")), four, out),
            PhPcapRewrite::WrongVersion);

  // A group destination takes no address, so it is not in the way there.
  Bytes multicast = outgoing(2368, "x");
  multicast[0] = 0x01;
  EXPECT_EQ(phPcapRewrite(frameOf(multicast), six, out), PhPcapRewrite::Send);
}

// A fragment's UDP checksum covers bytes in other frames, so it can only be
// carried along. Whoever puts the pieces together has to find it right.
TEST(PhantomPcapRewriter, CarriesAFragmentsChecksumAcrossTheChange) {
  const Bytes whole = goodUdp4(2368, longPayload(3000));
  ASSERT_TRUE(udpIsGood(
      std::array<uint8_t, 8>{192, 168, 1, 200, 192, 168, 1, 102}.data(), 8,
      whole.data(), whole.size()));

  PhPcapRewriteRules rules;
  rules.destinationIp = ip("10.0.0.9");
  rules.sourceIp = ip("10.0.0.1");
  rules.ports[2368] = 12368;

  Bytes rebuilt;
  constexpr size_t kPiece = 1480;
  for (size_t at = 0; at < whole.size(); at += kPiece) {
    const size_t size = std::min(kPiece, whole.size() - at);
    const bool more = at + size < whole.size();
    Bytes frame = ethernet(
        0x0800, ipv4(17, Bytes(whole.begin() + at, whole.begin() + at + size),
                     42, uint16_t((more ? 0x2000 : 0) | ((at / 8) & 0x1fff))));
    frame[0] = 0x02;
    Bytes out;
    ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
    EXPECT_TRUE(ipv4HeaderIsGood(out));
    EXPECT_EQ(out[kSource4 + 4], 10);
    rebuilt.insert(rebuilt.end(), out.begin() + kUdp4, out.end());
  }
  ASSERT_EQ(rebuilt.size(), whole.size());
  EXPECT_EQ((rebuilt[2] << 8) | rebuilt[3], 12368);
  const uint8_t addresses[8] = {10, 0, 0, 1, 10, 0, 0, 9};
  EXPECT_TRUE(udpIsGood(addresses, 8, rebuilt.data(), rebuilt.size()));
}

TEST(PhantomPcapRewriter, CarriesAnIpv6FragmentsChecksumToo) {
  // A datagram with a good checksum, in two pieces.
  Bytes whole = udp(2368, longPayload(2000));
  Bytes source;
  Bytes destination;
  for (int i = 0; i < 16; ++i) {
    source.push_back(uint8_t(0x20 + i));
    destination.push_back(uint8_t(0x40 + i));
  }
  uint32_t sum = sumWords(source.data(), 16);
  sum = sumWords(destination.data(), 16, sum);
  sum += 17;
  sum += uint32_t(whole.size());
  sum = sumWords(whole.data(), whole.size(), sum);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  whole[6] = uint8_t(uint16_t(~sum) >> 8);
  whole[7] = uint8_t(uint16_t(~sum));

  PhPcapRewriteRules rules;
  rules.destinationIp = ip("2001:db8::9");
  Bytes rebuilt;
  Bytes rewrittenAddresses;
  constexpr size_t kPiece = 1280;
  for (size_t at = 0; at < whole.size(); at += kPiece) {
    const size_t size = std::min(kPiece, whole.size() - at);
    const bool more = at + size < whole.size();
    Bytes body = {17, 0};
    put16(body, uint16_t(at | (more ? 1 : 0)));
    append(body, {0, 0, 0, 9});
    body.insert(body.end(), whole.begin() + at, whole.begin() + at + size);
    Bytes frame = ethernet(0x86DD, ipv6(44, body));
    frame[0] = 0x02;
    Bytes out;
    ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
    rewrittenAddresses.assign(out.begin() + kSource6,
                              out.begin() + kSource6 + 32);
    rebuilt.insert(rebuilt.end(), out.begin() + kUdp6 + 8, out.end());
  }
  ASSERT_EQ(rebuilt.size(), whole.size());
  EXPECT_TRUE(
      udpIsGood(rewrittenAddresses.data(), 32, rebuilt.data(), rebuilt.size()));
}

TEST(PhantomPcapRewriter, OnlyUdpGoesAndNotDhcp) {
  Bytes out;
  const auto kindOf = [&](const Bytes &frame) {
    return phPcapRewrite(frameOf(frame), {}, out);
  };
  EXPECT_EQ(kindOf(ethernet(0x0800, ipv4(6, Bytes(20, 0)))),
            PhPcapRewrite::NotUdp);
  EXPECT_EQ(kindOf(ethernet(0x0806, Bytes(28, 0))), PhPcapRewrite::NotUdp);
  EXPECT_EQ(kindOf(ethernet(0x86DD, ipv6(58, Bytes(8, 0)))),
            PhPcapRewrite::NotUdp);
  EXPECT_EQ(phPcapRewrite(frameOf(Bytes(40, 0), DLT_IEEE802_11), {}, out),
            PhPcapRewrite::NotUdp);

  for (const uint16_t port : {67, 68, 546, 547}) {
    EXPECT_EQ(kindOf(outgoing(port, "x")), PhPcapRewrite::Control) << port;
    EXPECT_EQ(kindOf(ethernet(0x0800, ipv4(17, udp(9000, text("x"), port)))),
              PhPcapRewrite::Control)
        << port;
    EXPECT_EQ(kindOf(outgoing6(port, "x")), PhPcapRewrite::Control) << port;
  }
}

TEST(PhantomPcapRewriter, DoesNotSendWhatTheCaptureDidNotKeep) {
  Bytes out;
  // Cut by a snap length: it knows the frame was longer.
  const Bytes whole = outgoing(2368, "this is longer than what was kept");
  PhPcapFrame cut = frameOf(whole);
  cut.captured = 40;
  EXPECT_EQ(phPcapRewrite(cut, {}, out), PhPcapRewrite::Truncated);
  // Cut some other way: its own lengths say so.
  const Bytes shorter(whole.begin(), whole.begin() + 45);
  EXPECT_EQ(phPcapRewrite(frameOf(shorter), {}, out), PhPcapRewrite::Truncated);
  // Headers that contradict themselves.
  Bytes badUdp = outgoing(2368, "x");
  badUdp[kUdp4 + 4] = 0;
  badUdp[kUdp4 + 5] = 3;
  EXPECT_EQ(phPcapRewrite(frameOf(badUdp), {}, out), PhPcapRewrite::Malformed);
}

// A capture is a file from anywhere: no length in it is to be believed.
TEST(PhantomPcapRewriter, SurvivesEveryTruncation) {
  PhPcapRewriteRules rules;
  rules.destinationIp = ip("10.0.0.9");
  rules.ports[2368] = 1;
  Bytes options = {17, 0, 0, 0, 0, 0, 0, 0};
  append(options, udp(2368, text("opt")));
  const std::vector<Bytes> frames = {
      outgoing(2368, "payload"),
      outgoing6(2368, "payload"),
      ethernet(0x86DD, ipv6(60, options)),
      ethernet(0x86DD, ipv6(44, Bytes{17, 0, 0, 1, 0, 0, 0, 9, 1, 2, 3, 4, 5, 6,
                                      7, 8})),
      ethernet(0x0800, ipv4(17, Bytes(16, 0), 7, 0x2000)),
  };
  Bytes out;
  for (const Bytes &whole : frames)
    for (const int linkType :
         {DLT_EN10MB, DLT_RAW, DLT_NULL, DLT_LINUX_SLL, DLT_LINUX_SLL2}) {
      for (size_t length = 0; length <= whole.size(); ++length) {
        const Bytes cut(whole.begin(), whole.begin() + length);
        // Asserted by surviving it, and not growing the frame.
        if (phPcapRewrite(frameOf(cut, linkType), rules, out) ==
            PhPcapRewrite::Send)
          EXPECT_EQ(out.size(), cut.size());
      }
    }
}

TEST(PhantomPcapRewriter, ReadsMacAddresses) {
  const std::array<uint8_t, 6> expected = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03};
  EXPECT_EQ(phPcapReadMac("aa:bb:cc:01:02:03"), expected);
  EXPECT_EQ(phPcapReadMac("AA-BB-CC-01-02-03"), expected);
  for (const char *bad : {"", "aa:bb:cc:01:02", "aa:bb:cc:01:02:03:04",
                          "aa:bb:cc:01:02:zz", "aabbcc010203", "a:b:c:d:e:f"})
    EXPECT_FALSE(phPcapReadMac(bad).has_value()) << bad;
}

// ── Sending frames ────────────────────────────────────────────────────────

namespace {
class PhantomPcapFrameSinkTest : public ::testing::Test {
protected:
  void SetUp() override {
    gFake = &fake;
    sink.setApi(&kFakeApi);
    sink.setDevice("eth7");
  }
  void TearDown() override {
    sink.close();
    gFake = nullptr;
  }

  void send(const Bytes &frame) { sink.deliver(frameOf(frame)); }
  size_t sent() {
    std::lock_guard lock(fake.mutex);
    return fake.sentFrames.size();
  }

  FakeLive fake;
  PhPcapFrameSink sink;
};
} // namespace

TEST_F(PhantomPcapFrameSinkTest, NothingGoesUntilItIsArmed) {
  EXPECT_FALSE(sink.armed());
  const Bytes frame = outgoing(2368, "x");
  send(frame);
  send(frame);
  EXPECT_EQ(sent(), 0u);
  EXPECT_EQ(sink.stats().rehearsed, 2u);
  EXPECT_NE(
      sink.describe().find("Not armed: 2 frames would have gone out on eth7"),
      std::string::npos)
      << sink.describe();
  // A rehearsal finds out whether the interface will do.
  EXPECT_EQ(fake.opened, "eth7");
}

TEST_F(PhantomPcapFrameSinkTest, ArmedTheFramesGoChanged) {
  sink.setDestinationMac("aa:bb:cc:dd:ee:01");
  sink.setDestinationIp("10.0.0.9");
  sink.setPortMap("2368=12368");
  sink.setArmed(true);
  send(outgoing(2368, "payload"));
  ASSERT_EQ(sent(), 1u);
  const Bytes &frame = fake.sentFrames[0];
  EXPECT_TRUE(std::equal(kMacA.begin(), kMacA.end(), frame.begin()));
  EXPECT_EQ(frame[kSource4 + 4], 10);
  EXPECT_EQ((frame[kUdp4 + 2] << 8) | frame[kUdp4 + 3], 12368);
  EXPECT_TRUE(ipv4HeaderIsGood(frame));
  EXPECT_TRUE(udp4IsGood(frame));
  EXPECT_NE(sink.describe().find("Armed on eth7: 1 frames sent"),
            std::string::npos)
      << sink.describe();
}

TEST_F(PhantomPcapFrameSinkTest, DisarmingTakesEffectAtOnce) {
  const Bytes frame = outgoing(2368, "x");
  sink.setArmed(true);
  send(frame);
  sink.setArmed(false);
  send(frame);
  EXPECT_EQ(sent(), 1u);
  EXPECT_EQ(sink.stats().rehearsed, 1u);
  EXPECT_NE(sink.describe().find("1 were sent while armed"), std::string::npos);
}

// The opened handle is for sending: it should not sit collecting traffic.
TEST_F(PhantomPcapFrameSinkTest, ItsHandleReceivesNothing) {
  send(outgoing(2368, "x"));
  EXPECT_EQ(fake.filter, "less 0");
  EXPECT_LE(fake.snapLength, 128);
  EXPECT_LE(fake.bufferBytes, 1024 * 1024);
  EXPECT_EQ(fake.promiscuous, 0);
}

// Sending without them would be the very thing they were written to prevent.
TEST_F(PhantomPcapFrameSinkTest, RulesThatCannotBeReadStopEverything) {
  const Bytes frame = outgoing(2368, "x");
  sink.setArmed(true);
  const auto refused = [&](const char *word) {
    const uint64_t before = sink.stats().blocked;
    send(frame);
    EXPECT_EQ(sent(), 0u) << word;
    EXPECT_EQ(sink.stats().blocked, before + 1) << word;
    EXPECT_NE(sink.describe().find(word), std::string::npos) << sink.describe();
    EXPECT_NE(sink.describe().find("Sending nothing"), std::string::npos);
  };
  sink.setDestinationMac("not a mac");
  refused("not a mac");
  sink.setDestinationMac("");
  sink.setSourceMac("aa:bb");
  refused("aa:bb");
  sink.setSourceMac("");
  sink.setDestinationIp("device.local");
  refused("device.local");
  sink.setDestinationIp("");
  sink.setSourceIp("999.1.1.1");
  refused("999.1.1.1");
  sink.setSourceIp("");
  sink.setPortMap("2368");
  refused("2368");
  sink.setPortMap("");

  // Mended, it goes.
  send(frame);
  EXPECT_EQ(sent(), 1u);
  EXPECT_EQ(sink.describe().find("Sending nothing"), std::string::npos);
}

TEST_F(PhantomPcapFrameSinkTest, SendsOnlyUdpAndNeverDhcp) {
  sink.setArmed(true);
  send(ethernet(0x0806, Bytes(28, 0)));
  send(ethernet(0x0800, ipv4(6, Bytes(20, 0))));
  send(outgoing(67, "dhcp"));
  send(outgoing(68, "dhcp"));
  EXPECT_EQ(sent(), 0u);
  EXPECT_EQ(sink.stats().skipped, 4u);
  EXPECT_NE(sink.describe().find("not being UDP or being DHCP"),
            std::string::npos);
}

TEST_F(PhantomPcapFrameSinkTest, CountsWhatItWillNotSend) {
  sink.setArmed(true);
  sink.setDestinationIp("2001:db8::9");
  send(outgoing(2368, "x"));
  EXPECT_EQ(sink.stats().wrongVersion, 1u);
  EXPECT_NE(sink.describe().find("other IP version"), std::string::npos);
  sink.setDestinationIp("");

  const Bytes whole = outgoing(2368, "this is longer than what was kept");
  PhPcapFrame cut = frameOf(whole);
  cut.captured = 40;
  sink.deliver(cut);
  EXPECT_EQ(sink.stats().truncated, 1u);

  Bytes bad = outgoing(2368, "x");
  bad[kIp] = 0x41;
  send(bad);
  EXPECT_EQ(sink.stats().malformed, 1u);
  EXPECT_EQ(sent(), 0u);
}

TEST_F(PhantomPcapFrameSinkTest, AFileOfAnotherLinkTypeCannotBeSent) {
  sink.setArmed(true);
  Bytes loopback = {2, 0, 0, 0};
  append(loopback, ipv4(17, udp(2368, text("x"))));
  sink.deliver(frameOf(loopback, DLT_NULL));
  EXPECT_EQ(sent(), 0u);
  EXPECT_EQ(sink.stats().wrongLink, 1u);
  const std::string said = sink.describe();
  EXPECT_NE(said.find("none of it can be sent"), std::string::npos) << said;
  EXPECT_NE(said.find("EN10MB"), std::string::npos) << said;
}

TEST_F(PhantomPcapFrameSinkTest, SaysWhyTheDriverWouldNot) {
  fake.refuseSend = true;
  sink.setArmed(true);
  send(outgoing(2368, "x"));
  EXPECT_EQ(sink.stats().failed, 1u);
  EXPECT_NE(sink.describe().find("what the fake says"), std::string::npos);

  fake.refuseSend = false;
  send(outgoing(2368, "x"));
  EXPECT_EQ(sent(), 1u);
}

TEST_F(PhantomPcapFrameSinkTest, NeedsAnInterface) {
  sink.setDevice("");
  sink.setArmed(true);
  send(outgoing(2368, "x"));
  EXPECT_EQ(sent(), 0u);
  EXPECT_EQ(sink.stats().failed, 1u);
  EXPECT_NE(sink.describe().find("Choose an interface"), std::string::npos);
  EXPECT_TRUE(fake.opened.empty());
}

TEST_F(PhantomPcapFrameSinkTest, AnInterfaceThatWillNotOpenIsAskedAgainLater) {
  fake.activateResult = PCAP_ERROR_PERM_DENIED;
  sink.setArmed(true);
  send(outgoing(2368, "x"));
  EXPECT_EQ(sent(), 0u);
  EXPECT_EQ(sink.stats().failed, 1u);
  EXPECT_NE(sink.describe().find("No permission"), std::string::npos);

  // Not for every frame.
  const int closedBefore = fake.closed;
  send(outgoing(2368, "x"));
  EXPECT_EQ(fake.closed, closedBefore);

  fake.activateResult = 0;
  std::this_thread::sleep_for(1100ms);
  send(outgoing(2368, "x"));
  EXPECT_EQ(sent(), 1u);
  EXPECT_EQ(sink.describe().find("No permission"), std::string::npos);
}

TEST_F(PhantomPcapFrameSinkTest, AnotherInterfaceIsOpenedInstead) {
  send(outgoing(2368, "x"));
  EXPECT_EQ(fake.opened, "eth7");
  sink.setDevice("eth8");
  send(outgoing(2368, "x"));
  EXPECT_EQ(fake.opened, "eth8");
  EXPECT_EQ(fake.closed, 1);
}

TEST_F(PhantomPcapFrameSinkTest, SaysHowMuchItIsPuttingOnTheWire) {
  sink.setArmed(true);
  const Bytes frame = outgoing(2368, std::string(1000, 'x'));
  const auto until = std::chrono::steady_clock::now() + 1200ms;
  while (std::chrono::steady_clock::now() < until) {
    send(frame);
    std::this_thread::sleep_for(1ms);
  }
  const std::string said = sink.describe();
  EXPECT_NE(said.find("Mbit/s"), std::string::npos);
  EXPECT_EQ(said.find(" 0.0 Mbit/s"), std::string::npos) << said;
}

// At the recorded pace, like any other way of playing.
TEST_F(PhantomPcapFrameSinkTest, APlayerDrivesItAtThePaceOfTheCapture) {
  std::vector<TimedFrame> frames;
  for (int i = 0; i < 5; ++i)
    frames.push_back({i * 50, outgoing(2368, std::to_string(i))});
  auto shared = std::make_shared<PhPcapFrameSink>();
  shared->setApi(&kFakeApi);
  shared->setDevice("eth7");
  shared->setArmed(true);
  PhPcapPlayer player;
  player.setSink(shared);
  player.setPath(pathText(writeCapture("frames.pcap", frames)));
  player.open();
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  const auto asked = std::chrono::steady_clock::now();
  player.play();
  ASSERT_TRUE(waitFor(
      [&] { return player.playbackState() == PhPlaybackState::Ended; }));
  const double took = msBetween(asked, std::chrono::steady_clock::now());
  EXPECT_EQ(sent(), 5u);
  EXPECT_GE(took, 200.0);
  EXPECT_LT(took, 700.0);
  EXPECT_NE(player.status().find("5 frames sent"), std::string::npos)
      << player.status();
  player.close();
  shared->close();
}

// ── The player node, on an interface ──────────────────────────────────────

namespace {
struct SendingNode : PhPcapPlayerNode {
  using PhPcapPlayerNode::frameSink;
  using PhPcapPlayerNode::onLoad;
  using PhPcapPlayerNode::onStart;
  using PhPcapPlayerNode::onStop;
  using PhPcapPlayerNode::onUnload;
};

class PhantomPcapSendingNodeTest : public ::testing::Test {
protected:
  void SetUp() override {
    gFake = &fake;
    node.frameSink().setApi(&kFakeApi);
    node.setOutput(PhPcapOutput::Interface);
    node.setDevice("eth7");
    std::vector<TimedFrame> frames;
    for (int i = 0; i < 3; ++i)
      frames.push_back({i * 20, outgoing(2368, std::to_string(i))});
    node.setPath(pathText(writeCapture("node-frames.pcap", frames)));
  }
  void TearDown() override {
    node.onUnload();
    gFake = nullptr;
  }

  size_t sent() {
    std::lock_guard lock(fake.mutex);
    return fake.sentFrames.size();
  }
  bool ended() {
    return waitFor([&] {
      return node.transport()->playbackState() == PhPlaybackState::Ended;
    });
  }

  FakeLive fake;
  SendingNode node;
};
} // namespace

// An existing project goes on behaving as it did.
TEST(PhantomPcapNode, UsesASocketUntilToldOtherwise) {
  PhPcapPlayerNode node;
  EXPECT_EQ(node.output(), PhPcapOutput::Socket);
  EXPECT_FALSE(node.armed());
  EXPECT_TRUE(node.device().empty());
  node.setArmed(true);
  EXPECT_FALSE(node.armed()); // nothing to arm

  // And asks nothing of Npcap for a choice it does not offer.
  EXPECT_EQ(node.deviceChoices(), "\tChoose an interface");
}

TEST(PhantomPcapNode, ArmingIsNeverSaved) {
  PhPcapPlayerNode saved;
  saved.setOutput(PhPcapOutput::Interface);
  saved.setDevice("eth3");
  saved.setDestinationMac("aa:bb:cc:dd:ee:01");
  saved.setSourceMac("aa:bb:cc:dd:ee:02");
  saved.setDestinationIp("10.0.0.9");
  saved.setSourceIp("10.0.0.1");
  saved.setPortMap("2368=12368");
  saved.setArmed(true);
  ASSERT_TRUE(saved.armed());

  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  EXPECT_FALSE(archive.has("armed"));
  // By name, so a value added later cannot change what a project meant.
  EXPECT_EQ(archive.find("output")->asString(), "Interface");

  PhPcapPlayerNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_FALSE(loaded.armed());
  EXPECT_EQ(loaded.output(), PhPcapOutput::Interface);
  EXPECT_EQ(loaded.device(), "eth3");
  EXPECT_EQ(loaded.destinationMac(), "aa:bb:cc:dd:ee:01");
  EXPECT_EQ(loaded.sourceMac(), "aa:bb:cc:dd:ee:02");
  EXPECT_EQ(loaded.destinationIp(), "10.0.0.9");
  EXPECT_EQ(loaded.sourceIp(), "10.0.0.1");
  EXPECT_EQ(loaded.portMap(), "2368=12368");
}

TEST(PhantomPcapNode, ThePanelCanAskForTheInterfacesToSendOn) {
  PhPcapPlayerNode node;
  auto *type = node.getTypeInfo();
  auto *property = type->getProperty("interface");
  ASSERT_NE(property, nullptr);
  const PhVariant method = property->getMetadata("options_method");
  EXPECT_EQ(method.toString(), "deviceChoices");
  EXPECT_TRUE(type->invoke(method.toString(), &node).isString());
}

TEST_F(PhantomPcapSendingNodeTest, UnarmedItOnlyGoesThroughTheMotions) {
  node.onLoad();
  node.transport()->play();
  ASSERT_TRUE(ended());
  EXPECT_EQ(sent(), 0u);
  EXPECT_NE(node.status().find("Not armed: 3 frames"), std::string::npos)
      << node.status();
}

// The way a project comes to life on its own must not reach a network.
TEST_F(PhantomPcapSendingNodeTest, PlayingOnStartDoesNotArmIt) {
  node.setPlayOnStart(true);
  node.onLoad();
  node.onStart();
  EXPECT_TRUE(node.transport()->isPlaying());
  EXPECT_FALSE(node.armed());
  ASSERT_TRUE(ended());
  EXPECT_EQ(sent(), 0u);
}

TEST_F(PhantomPcapSendingNodeTest, ArmedItSends) {
  node.setDestinationIp("10.0.0.9");
  node.onLoad();
  node.setArmed(true);
  EXPECT_TRUE(node.armed());
  node.transport()->play();
  ASSERT_TRUE(ended());
  ASSERT_EQ(sent(), 3u);
  EXPECT_EQ(fake.sentFrames[0][kSource4 + 4], 10);
  EXPECT_NE(node.status().find("3 frames sent"), std::string::npos)
      << node.status();
}

TEST_F(PhantomPcapSendingNodeTest, ASceneThatStopsDisarmsIt) {
  node.onLoad();
  node.setArmed(true);
  node.onStart();
  node.onStop();
  EXPECT_FALSE(node.armed());

  // Started again, it has to be told again.
  node.onStart();
  node.transport()->play();
  ASSERT_TRUE(ended());
  EXPECT_EQ(sent(), 0u);
}

// Armed for one network is not armed for another.
TEST_F(PhantomPcapSendingNodeTest, ChangingWhereItGoesDisarmsIt) {
  node.setArmed(true);
  node.setDevice("eth8");
  EXPECT_FALSE(node.armed());

  node.setArmed(true);
  node.setOutput(PhPcapOutput::Socket);
  EXPECT_FALSE(node.armed());
  node.setOutput(PhPcapOutput::Interface);
  EXPECT_FALSE(node.armed()); // not there to come back to
}

TEST_F(PhantomPcapSendingNodeTest, UnloadingDisarmsIt) {
  node.onLoad();
  node.setArmed(true);
  node.onUnload();
  EXPECT_FALSE(node.armed());
}

// Back on a socket, the same take goes the other way and none of it on the
// wire.
TEST_F(PhantomPcapSendingNodeTest, GoesBackToASocket) {
  Listener listener;
  node.setOutput(PhPcapOutput::Socket);
  node.setPortMap(std::format("2368={}", listener.port));
  node.onLoad();
  node.transport()->play();
  EXPECT_EQ(listener.hear(3), (Strings{"0", "1", "2"}));
  EXPECT_EQ(sent(), 0u);
}

// The real thing, without leaving this computer: frames injected at the
// loopback adapter, with a checksum the capture left bad, arriving at a socket.
// It is the operating system that checks them. Never a physical interface: this
// test must not put anything on a network.
TEST(PhantomPcapLive, SendsFramesOntoTheLoopback) {
  std::string why;
  const PhPcapApi *api = phPcapLiveApi(why);
  if (!api)
    GTEST_SKIP() << why;
  const auto devices = phPcapDevices(*api, why);
  const auto loopback =
      std::find_if(devices.begin(), devices.end(),
                   [](const PhPcapDevice &d) { return d.loopback; });
  if (loopback == devices.end())
    GTEST_SKIP() << "no loopback interface to send on. " << why;

  // What this adapter's frames start with.
  PhPcapCapture probe(*api);
  PhPcapCapture::Settings settings;
  settings.device = loopback->name;
  if (!probe.open(settings, why))
    GTEST_SKIP() << why;
  const int linkType = probe.linkType();
  probe.close();
  Bytes header;
  if (linkType == DLT_NULL)
    header = {2, 0, 0, 0};
  else if (linkType == DLT_EN10MB)
    header = ethernet(0x0800, {});
  else
    GTEST_SKIP() << "a loopback of link type " << linkType;

  Listener listener;
  std::vector<TimedFrame> frames;
  for (int i = 0; i < 5; ++i) {
    Bytes datagram = udp(2368, text(std::to_string(i)));
    datagram[6] = 0xBE; // what a card would have filled in
    datagram[7] = 0xEF;
    Bytes frame = header;
    append(frame, ipv4(17, datagram));
    frames.push_back({i * 10, frame});
  }
  const auto path = writeCapture("live-frames.pcap", frames, linkType);

  auto sink = std::make_shared<PhPcapFrameSink>();
  sink->setDevice(loopback->name);
  sink->setSourceIp("127.0.0.1");
  sink->setDestinationIp("127.0.0.1");
  sink->setPortMap(std::format("2368={}", listener.port));

  PhPcapPlayer player;
  player.setSink(sink);
  player.setPath(pathText(path));
  player.open();
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  const auto played = [&] {
    return player.playbackState() == PhPlaybackState::Ended;
  };

  // Unarmed, nothing arrives.
  player.play();
  ASSERT_TRUE(waitFor(played));
  EXPECT_TRUE(listener.hear(1).empty()) << player.status();
  EXPECT_EQ(sink->stats().rehearsed, 5u) << player.status();

  // Armed, it all does, in order, and from who sent it.
  sink->setArmed(true);
  player.play();
  ASSERT_TRUE(waitFor(played));
  EXPECT_EQ(listener.hear(5), (Strings{"0", "1", "2", "3", "4"}))
      << player.status();
  EXPECT_EQ(sink->stats().sent, 5u) << player.status();
  EXPECT_EQ(sink->stats().failed, 0u) << player.status();

  // The sender's port, which no socket of ours could have claimed to be.
  player.seek(0.0);
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  player.play();
  char buffer[64];
  PhEndpoint from;
  ASSERT_TRUE(waitFor([&] {
    return listener.socket.receiveFrom(buffer, sizeof(buffer), from) > 0;
  }));
  EXPECT_EQ(from.port(), 5000);

  player.close();
  sink->close();
}

// ── Frames for what never had any ─────────────────────────────────────────

namespace {
Bytes wholeFrame(const PhPcapIpv4 &source, uint16_t sourcePort,
                 uint16_t destinationPort, const Bytes &payload) {
  const auto header =
      phPcapUdpFrameHeader(source, sourcePort, {127, 0, 0, 1}, destinationPort,
                           payload.data(), payload.size());
  Bytes frame(header.begin(), header.end());
  append(frame, payload);
  return frame;
}

struct Heard {
  std::array<uint8_t, 16> source{};
  uint16_t sourcePort = 0;
  uint16_t destinationPort = 0;
  std::string payload;
};

std::vector<Heard> datagramsIn(const std::filesystem::path &path) {
  std::vector<Heard> out;
  PhPcapReader reader;
  std::string why;
  EXPECT_TRUE(reader.open(path, why)) << why;
  PhPcapDatagramParser parser;
  PhPcapFrame frame;
  while (reader.next(frame)) {
    PhPcapDatagram datagram;
    if (parser.parse(frame, datagram) == PhPcapParse::Datagram)
      out.push_back(
          {datagram.source, datagram.sourcePort, datagram.destinationPort,
           std::string(reinterpret_cast<const char *>(datagram.payload),
                       datagram.size)});
  }
  EXPECT_TRUE(reader.damage().empty()) << reader.damage();
  return out;
}

uint16_t freePort() {
  PhUdpSocket socket;
  EXPECT_TRUE(socket.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  return socket.localEndpoint().port();
}

// A socket on a port, as another program or an SDK would have one. Not a
// PhUdpSocket, which always allows sharing.
class PortHolder {
public:
  PortHolder(uint16_t port, bool allowSharing) {
    _socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const int on = 1;
    if (allowSharing) {
      setsockopt(_socket, SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char *>(&on), sizeof(on));
#ifdef __APPLE__
      // Sharing on BSD: see PhUdpSocket::bind.
      setsockopt(_socket, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
#endif
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    bound = ::bind(_socket, reinterpret_cast<sockaddr *>(&address),
                   sizeof(address)) == 0;
  }
  ~PortHolder() {
#ifdef _WIN32
    closesocket(_socket);
#else
    close(_socket);
#endif
  }
  bool bound = false;

private:
#ifdef _WIN32
  SOCKET _socket;
#else
  int _socket;
#endif
};
} // namespace

TEST(PhantomPcapUdpFrame, IsWhatAReaderOfCapturesExpects) {
  for (const size_t size : {0u, 1u, 2u, 7u, 1472u, 1473u, 60000u}) {
    const Bytes payload = longPayload(size);
    const Bytes frame = wholeFrame({10, 1, 2, 3}, 4000, 9000, payload);
    ASSERT_EQ(frame.size(), kPhPcapUdpHeaderSize + size);

    // Checked the way a receiver checks, not the way it was written.
    EXPECT_TRUE(ipv4HeaderIsGood(frame)) << size;
    EXPECT_TRUE(udp4IsGood(frame)) << size;
    EXPECT_NE(udpField(frame, kUdp4), 0) << size;

    PhPcapDatagramParser parser;
    PhPcapDatagram datagram;
    ASSERT_EQ(parser.parse(frameOf(frame), datagram), PhPcapParse::Datagram)
        << size;
    EXPECT_EQ(datagram.sourcePort, 4000);
    EXPECT_EQ(datagram.destinationPort, 9000);
    EXPECT_EQ(datagram.source[0], 10);
    EXPECT_EQ(datagram.destination[0], 127);
    EXPECT_EQ(payloadOf(datagram), payload);
  }
}

TEST(PhantomPcapUdpFrame, HoldsTheMostADatagramCan) {
  const Bytes frame =
      wholeFrame({127, 0, 0, 1}, 1, 2, Bytes(kPhPcapMaxUdpPayload, 0x55));
  EXPECT_TRUE(ipv4HeaderIsGood(frame));
  EXPECT_EQ((frame[kIp + 2] << 8) | frame[kIp + 3], 65535);
  PhPcapDatagramParser parser;
  PhPcapDatagram datagram;
  ASSERT_EQ(parser.parse(frameOf(frame), datagram), PhPcapParse::Datagram);
  EXPECT_EQ(datagram.size, kPhPcapMaxUdpPayload);
}

// Addressed to nobody real, and not to a group: so a rule can still send it to
// one machine, should anyone want it on a wire.
TEST(PhantomPcapUdpFrame, CanBeSentOnFromAPlayerLikeAnyOther) {
  const Bytes frame = wholeFrame({127, 0, 0, 1}, 9000, 9000, text("x"));
  EXPECT_EQ(frame[0] & 1, 0);
  PhPcapRewriteRules rules;
  rules.destinationMac = kMacA;
  rules.destinationIp = ip("10.0.0.9");
  rules.sourceIp = ip("10.0.0.1");
  Bytes out;
  ASSERT_EQ(phPcapRewrite(frameOf(frame), rules, out), PhPcapRewrite::Send);
  EXPECT_TRUE(ipv4HeaderIsGood(out));
  EXPECT_TRUE(udp4IsGood(out));
}

TEST(PhantomPcapFile, WritesAFrameInTwoPiecesAsOne) {
  const auto path = scratchFile("parts.pcap");
  const Bytes head = {1, 2, 3, 4};
  const Bytes body = {5, 6, 7};
  {
    PhPcapWriter writer;
    std::string why;
    ASSERT_TRUE(writer.open(path, DLT_EN10MB, why)) << why;
    EXPECT_TRUE(writer.writeParts(kStartNs, head.data(), head.size(),
                                  body.data(), body.size(), 7));
    writer.close();
  }
  {
    // A snap length cuts it wherever it falls, in either piece.
    PhPcapWriter writer;
    std::string why;
    const auto cut = scratchFile("parts-cut.pcap");
    ASSERT_TRUE(writer.open(cut, DLT_EN10MB, why, 5)) << why;
    writer.writeParts(kStartNs, head.data(), head.size(), body.data(),
                      body.size(), 7);
    ASSERT_TRUE(writer.open(cut, DLT_EN10MB, why, 2)) << why;
    writer.writeParts(kStartNs, head.data(), head.size(), body.data(),
                      body.size(), 7);
    writer.close();
    PhPcapReader reader;
    ASSERT_TRUE(reader.open(cut, why)) << why;
    PhPcapFrame frame;
    ASSERT_TRUE(reader.next(frame));
    EXPECT_EQ(Bytes(frame.data, frame.data + frame.captured), (Bytes{1, 2}));
    EXPECT_EQ(frame.wireLength, 7u);
  }
  PhPcapReader reader;
  std::string why;
  ASSERT_TRUE(reader.open(path, why)) << why;
  PhPcapFrame frame;
  ASSERT_TRUE(reader.next(frame));
  EXPECT_EQ(Bytes(frame.data, frame.data + frame.captured),
            (Bytes{1, 2, 3, 4, 5, 6, 7}));
}

TEST(PhantomPcapRewriter, ReadsListsOfPorts) {
  std::string problem;
  EXPECT_EQ(phPcapReadPortList("9000, 6454;9000 80", problem),
            (std::set<uint16_t>{80, 6454, 9000}));
  EXPECT_TRUE(problem.empty());
  EXPECT_TRUE(phPcapReadPortList("", problem).empty());
  EXPECT_TRUE(problem.empty());

  EXPECT_EQ(phPcapReadPortList("9000, lots, 70000", problem),
            (std::set<uint16_t>{9000}));
  EXPECT_NE(problem.find("lots"), std::string::npos);
}

// ── Recording messages ────────────────────────────────────────────────────

namespace {
class PhantomPcapMessagesTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::error_code ignored;
    std::filesystem::remove_all(dir(), ignored);
    settings.source = PhPcapRecorder::Source::Messages;
    settings.path = pathText(dir() / "messages.pcap");
  }
  void TearDown() override { recorder.close(); }

  static std::filesystem::path dir() { return scratchFile("messages"); }
  void write(uint16_t channel, const std::string &message) {
    EXPECT_TRUE(recorder.writeMessage(channel, message.data(), message.size()));
  }
  bool idle() {
    return waitFor(
        [&] { return recorder.state() == PhPcapRecorder::State::Idle; });
  }

  PhPcapRecorder recorder;
  PhPcapRecorder::Settings settings;
};
} // namespace

// No interface, no Npcap, and nothing to wait for: the first message counts.
TEST_F(PhantomPcapMessagesTest, RecordsFromTheMomentItStarts) {
  recorder.start(settings);
  EXPECT_EQ(recorder.state(), PhPcapRecorder::State::Recording);
  EXPECT_TRUE(recorder.isActive());
  write(9000, "first");
  write(9001, std::string("with\0nul", 8));
  const auto before = std::chrono::system_clock::now();
  recorder.stop();
  EXPECT_FALSE(recorder.isActive());
  ASSERT_TRUE(idle());
  EXPECT_NE(recorder.status().find("Saved"), std::string::npos)
      << recorder.status();
  EXPECT_EQ(recorder.packets(), 2u);

  const auto path = PhFilePath::fromUtf8(recorder.file());
  const auto heard = datagramsIn(path);
  ASSERT_EQ(heard.size(), 2u);
  EXPECT_EQ(heard[0].payload, "first");
  EXPECT_EQ(heard[0].destinationPort, 9000);
  EXPECT_EQ(heard[1].payload, std::string("with\0nul", 8));
  EXPECT_EQ(heard[1].destinationPort, 9001);

  // Ethernet, as anything with no wire of its own is, and stamped by the clock.
  const ReadBack file = readBack(path);
  EXPECT_EQ(file.linkType, DLT_EN10MB);
  const auto stamped = std::chrono::system_clock::time_point(
      std::chrono::duration_cast<std::chrono::system_clock::duration>(
          std::chrono::nanoseconds(file.times[0])));
  EXPECT_LT(std::chrono::abs(before - stamped), 30s);
}

TEST_F(PhantomPcapMessagesTest, RefusesWhatIsNotRecordingOrWillNotFit) {
  const std::string message = "x";
  EXPECT_FALSE(recorder.writeMessage(9000, message.data(), message.size()));

  recorder.start(settings);
  const Bytes tooLong(kPhPcapMaxUdpPayload + 1, 0);
  EXPECT_FALSE(recorder.writeMessage(9000, tooLong.data(), tooLong.size()));
  EXPECT_EQ(recorder.rejected(), 1u);
  EXPECT_NE(recorder.status().find("1 too long for a datagram"),
            std::string::npos)
      << recorder.status();
  // As long as there can be.
  const Bytes longest(kPhPcapMaxUdpPayload, 0);
  EXPECT_TRUE(recorder.writeMessage(9000, longest.data(), longest.size()));

  recorder.stop();
  EXPECT_FALSE(recorder.writeMessage(9000, message.data(), message.size()));
  ASSERT_TRUE(idle());
  EXPECT_EQ(recorder.packets(), 1u);
}

TEST_F(PhantomPcapMessagesTest, NeverWritesOverATake) {
  recorder.start(settings);
  write(9000, "one");
  recorder.close();
  EXPECT_EQ(PhFilePath::fromUtf8(recorder.file()).filename(), "messages.pcap");

  recorder.start(settings);
  write(9000, "two");
  recorder.close();
  EXPECT_EQ(PhFilePath::fromUtf8(recorder.file()).filename(),
            "messages-001.pcap");
  EXPECT_EQ(datagramsIn(dir() / "messages.pcap")[0].payload, "one");
}

TEST_F(PhantomPcapMessagesTest, SaysWhyItCannotStart) {
  settings.path.clear();
  recorder.start(settings);
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("where to save"), std::string::npos);

  // A folder where the file should go.
  std::filesystem::create_directories(dir() / "folder.pcap");
  settings.path = pathText(dir() / "folder.pcap");
  recorder.start(settings);
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("Could not write"), std::string::npos)
      << recorder.status();
}

TEST_F(PhantomPcapMessagesTest, AFullDiskEndsTheTakeAndSaysSo) {
  FailingTarget target;
  settings.path = pathText(target.path);
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  target.startFailing();
  const Bytes message(1000, 0);
  ASSERT_TRUE(waitFor([&] {
    recorder.writeMessage(9000, message.data(), message.size());
    return recorder.state() == PhPcapRecorder::State::Idle;
  }));
  EXPECT_FALSE(recorder.isActive());
  EXPECT_NE(recorder.status().find("disk"), std::string::npos)
      << recorder.status();
}

// A message goes where its channel says, when a player gets to it.
TEST_F(PhantomPcapMessagesTest, PlaysBackToWhoeverListensOnTheChannel) {
  Listener first;
  Listener second;
  recorder.start(settings);
  write(first.port, "to the first");
  write(second.port, "to the second");
  std::this_thread::sleep_for(100ms);
  write(first.port, "later");
  recorder.close();

  auto sink = std::make_shared<PhPcapUdpSink>();
  PhPcapPlayer player;
  player.setSink(sink);
  player.setPath(recorder.file());
  player.open();
  ASSERT_TRUE(waitFor([&] { return player.isCued(); }));
  const auto asked = std::chrono::steady_clock::now();
  player.play();
  EXPECT_EQ(first.hear(2), (Strings{"to the first", "later"}));
  EXPECT_EQ(second.hear(1), (Strings{"to the second"}));
  // With the gap that was there.
  EXPECT_GE(msBetween(asked, std::chrono::steady_clock::now()), 95.0);
}

// ── Recording what the engine receives ────────────────────────────────────

namespace {
class PhantomPcapEngineTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::error_code ignored;
    std::filesystem::remove_all(dir(), ignored);
    ASSERT_TRUE(server.initialize());
    recorder.setNetworkServer(&server);
    port = freePort();
    settings.source = PhPcapRecorder::Source::EngineUdp;
    settings.path = pathText(dir() / "engine.pcap");
    settings.ports = std::to_string(port);
    ASSERT_TRUE(sender.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  void TearDown() override {
    recorder.close();
    server.finalize();
  }

  static std::filesystem::path dir() { return scratchFile("engine"); }
  void send(uint16_t to, const std::string &message) {
    EXPECT_GT(sender.sendTo(message.data(), message.size(),
                            PhEndpoint(PhIpAddress::loopback(), to)),
              0);
  }
  bool idle() {
    return waitFor(
        [&] { return recorder.state() == PhPcapRecorder::State::Idle; });
  }

  PhNetworkServer server;
  PhPcapRecorder recorder;
  PhPcapRecorder::Settings settings;
  PhUdpSocket sender;
  uint16_t port = 0;
};
} // namespace

TEST_F(PhantomPcapEngineTest, RecordsWhatArrivesAndWhoSentIt) {
  recorder.start(settings);
  ASSERT_EQ(recorder.state(), PhPcapRecorder::State::Recording)
      << recorder.status();
  send(port, "hello");
  send(port, "again");
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 2; }))
      << recorder.status();
  recorder.stop();
  ASSERT_TRUE(idle());

  const auto heard = datagramsIn(PhFilePath::fromUtf8(recorder.file()));
  ASSERT_EQ(heard.size(), 2u);
  EXPECT_EQ(heard[0].payload, "hello");
  EXPECT_EQ(heard[1].payload, "again");
  EXPECT_EQ(heard[0].destinationPort, port);
  EXPECT_EQ(heard[0].sourcePort, sender.localEndpoint().port());
  EXPECT_EQ(heard[0].source[0], 127);
  EXPECT_EQ(heard[0].source[3], 1);
}

TEST_F(PhantomPcapEngineTest, RecordsSeveralPortsIntoOneTake) {
  const uint16_t other = freePort();
  settings.ports = std::format("{}, {}", port, other);
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  send(port, "here");
  send(other, "there");
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 2; }));
  recorder.close();

  std::map<uint16_t, std::string> byPort;
  for (const Heard &one : datagramsIn(PhFilePath::fromUtf8(recorder.file())))
    byPort[one.destinationPort] = one.payload;
  EXPECT_EQ(byPort[port], "here");
  EXPECT_EQ(byPort[other], "there");
}

// Whatever else in the program is listening is not disturbed: it is the point
// of recording here, that it sees what the scene sees.
TEST_F(PhantomPcapEngineTest, OthersGoOnHearingTheSamePort) {
  std::atomic<int> alsoHeard{0};
  const auto subscription = server.subscribeUdp(
      port, [&](const std::string &, const PhEndpoint &) { ++alsoHeard; });
  ASSERT_NE(subscription, 0u);

  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  send(port, "shared");
  ASSERT_TRUE(
      waitFor([&] { return alsoHeard == 1 && recorder.packets() == 1; }));

  // And they keep it when the take ends.
  recorder.close();
  send(port, "after");
  ASSERT_TRUE(waitFor([&] { return alsoHeard == 2; }));
  EXPECT_EQ(recorder.packets(), 1u);
  server.unsubscribeUdp(subscription);
}

TEST_F(PhantomPcapEngineTest, LetsGoOfThePortWhenItEnds) {
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  recorder.close();
  PhUdpSocket probe;
  EXPECT_TRUE(probe.bind(PhEndpoint(PhIpAddress::any(), port)));
}

TEST_F(PhantomPcapEngineTest, SaysWhyItCannotListen) {
  const auto saysSo = [&](const char *word) {
    recorder.start(settings);
    EXPECT_FALSE(recorder.isActive());
    EXPECT_NE(recorder.status().find(word), std::string::npos)
        << recorder.status();
    EXPECT_TRUE(recorder.file().empty());
  };
  settings.ports.clear();
  saysSo("Choose which UDP ports");
  settings.ports = "lots";
  saysSo("not a port");

  // Another program has it. A take that never was leaves no file behind.
  PortHolder holder(port, false);
  ASSERT_TRUE(holder.bound);
  const uint16_t freeOne = freePort();
  settings.ports =
      std::format("{}, {}", std::min(port, freeOne), std::max(port, freeOne));
  saysSo("Cannot listen on UDP port");
  EXPECT_FALSE(std::filesystem::exists(dir() / "engine.pcap"));
  // Nor keeps the port it did get.
  PhUdpSocket probe;
  EXPECT_TRUE(probe.bind(PhEndpoint(PhIpAddress::any(), freeOne)));
}

// A socket that lets others share its port lets this one bind, and may then get
// every datagram itself: the take would just stay empty, with nothing having
// gone wrong. So it says what might be why, for as long as it might be.
TEST_F(PhantomPcapEngineTest, WarnsOfAPortThatWasAlreadyOpen) {
  PortHolder holder(port, true);
  ASSERT_TRUE(holder.bound);
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  EXPECT_NE(
      recorder.status().find(std::format("Port {} was already open", port)),
      std::string::npos)
      << recorder.status();
}

TEST_F(PhantomPcapEngineTest, SaysNothingOfAPortThatWasFree) {
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  EXPECT_EQ(recorder.status().find("already open"), std::string::npos)
      << recorder.status();
}

// Its own listeners look the same from here, and that is the common case: once
// something has arrived it has answered the question.
TEST_F(PhantomPcapEngineTest, StopsWarningOnceDatagramsArrive) {
  std::atomic<int> alsoHeard{0};
  const auto subscription = server.subscribeUdp(
      port, [&](const std::string &, const PhEndpoint &) { ++alsoHeard; });
  ASSERT_NE(subscription, 0u);
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  EXPECT_NE(recorder.status().find("already open"), std::string::npos);

  send(port, "x");
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 1; }));
  EXPECT_EQ(recorder.status().find("already open"), std::string::npos)
      << recorder.status();
  recorder.close();
  server.unsubscribeUdp(subscription);
}

TEST_F(PhantomPcapEngineTest, AsksNothingOfNpcap) {
  // A table that fails the test if anything in it is ever called is more than
  // this needs: any call into a fake with no state behind it would crash.
  ASSERT_EQ(gFake, nullptr);
  recorder.setApi(&kFakeApi);
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  send(port, "x");
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 1; }));
  recorder.close();
  EXPECT_NE(recorder.status().find("Saved"), std::string::npos);
}

// Lots of it at once: the callback runs on the network thread, and must not be
// what loses anything.
TEST_F(PhantomPcapEngineTest, KeepsUpWithABurst) {
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  constexpr int kMessages = 2000;
  // Paced a little: it is the socket's buffer that a real burst overflows,
  // which is nothing to do with this.
  for (int i = 0; i < kMessages; ++i) {
    send(port, std::to_string(i));
    if (i % 32 == 0)
      std::this_thread::sleep_for(1ms);
  }
  ASSERT_TRUE(waitFor([&] { return recorder.packets() >= kMessages; }, 10000ms))
      << recorder.status();
  recorder.close();
  const auto heard = datagramsIn(PhFilePath::fromUtf8(recorder.file()));
  ASSERT_EQ(heard.size(), size_t(kMessages));
  for (int i = 0; i < kMessages; ++i)
    ASSERT_EQ(heard[i].payload, std::to_string(i));
  EXPECT_EQ(recorder.dropped(), 0u);
}

// The whole way round, with nothing installed: into the engine, into a file,
// out of a player, and into the engine again.
TEST_F(PhantomPcapEngineTest, WhatItRecordedPlaysBackIntoTheEngine) {
  recorder.start(settings);
  ASSERT_TRUE(recorder.isActive()) << recorder.status();
  send(port, "zero");
  std::this_thread::sleep_for(50ms);
  send(port, "one");
  ASSERT_TRUE(waitFor([&] { return recorder.packets() == 2; }));
  recorder.close();

  std::mutex mutex;
  Strings heard;
  const auto subscription = server.subscribeUdp(
      port, [&](const std::string &data, const PhEndpoint &) {
        std::lock_guard lock(mutex);
        heard.push_back(data);
      });
  ASSERT_NE(subscription, 0u);

  PhPcapPlayer player;
  player.setSink(std::make_shared<PhPcapUdpSink>());
  player.setPath(recorder.file());
  player.open();
  player.play();
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(mutex);
    return heard.size() == 2;
  }));
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(heard, (Strings{"zero", "one"}));
  }
  player.close();
  server.unsubscribeUdp(subscription);
}

// ── The nodes ─────────────────────────────────────────────────────────────

namespace {
struct WritingNode : PhPcapWriteNode {
  using PhPcapWriteNode::onStart;
  using PhPcapWriteNode::onStop;
  using PhPcapWriteNode::onUnload;
};

class PhantomPcapWriteNodeTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::error_code ignored;
    std::filesystem::remove_all(scratchFile("written"), ignored);
    node.setPath(pathText(scratchFile("written") / "take.pcap"));
  }
  void TearDown() override { node.onUnload(); }

  void writeNow(const PhVariant &value) {
    node.findInput("data")->setValue(value);
    pulse(node, "write");
    node.process();
  }
  std::vector<Heard> heard() {
    node.onUnload(); // finished and on the disk
    return datagramsIn(PhFilePath::fromUtf8(node.lastFile()));
  }

  WritingNode node;
};

// Hands the graph a message and a pulse each step, as any source of data would.
class MessageSourceNode : public PhGraphNode {
public:
  int count = 0;
  uint64_t fired = 0;
  MessageSourceNode() {
    addOutput("data", "string");
    addExecOutput("fire");
  }
  void process() override {
    ++count;
    findOutput("data")->setValue(PhVariant(std::to_string(count)));
    findOutput("fire")->setValue(++fired);
  }
};
} // namespace

TEST_F(PhantomPcapWriteNodeTest, WritesWhatIsOnItsDataPin) {
  EXPECT_FALSE(node.recording());
  pulse(node, "record");
  node.process();
  EXPECT_TRUE(node.recording());
  EXPECT_TRUE(node.findOutput("recording")->value().toBool());

  node.setChannel(4242);
  writeNow(PhVariant(std::string("bytes\0kept", 10)));
  writeNow(PhVariant(std::string("again")));
  EXPECT_TRUE(waitFor([&] {
    node.process();
    return node.findOutput("messages")->value().toReal() == 2.0;
  }));

  const auto all = heard();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].payload, std::string("bytes\0kept", 10));
  EXPECT_EQ(all[0].destinationPort, 4242);
  EXPECT_EQ(all[1].payload, "again");
}

// What is not text arrives as what it says.
TEST_F(PhantomPcapWriteNodeTest, WritesOtherValuesAsText) {
  node.setRecording(true);
  writeNow(PhVariant(42));
  const auto all = heard();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].payload, "42");
}

TEST_F(PhantomPcapWriteNodeTest, AWritePulsedWithRecordIsTheFirstOfTheTake) {
  node.findInput("data")->setValue(PhVariant(std::string("first")));
  pulse(node, "record");
  pulse(node, "write");
  node.process();
  EXPECT_TRUE(node.recording());
  const auto all = heard();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].payload, "first");
}

TEST_F(PhantomPcapWriteNodeTest, AWritePulsedWithStopIsTheLastOfTheTake) {
  node.setRecording(true);
  node.findInput("data")->setValue(PhVariant(std::string("last")));
  pulse(node, "stop");
  pulse(node, "write");
  node.process();
  EXPECT_FALSE(node.recording());
  const auto all = heard();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].payload, "last");
  EXPECT_EQ(node.status().find("not kept"), std::string::npos);
}

// A graph wired up and never started should say so rather than just stay empty.
TEST_F(PhantomPcapWriteNodeTest, SaysWhatArrivedWithNothingRecording) {
  writeNow(PhVariant(std::string("too soon")));
  EXPECT_NE(node.status().find("1 written while not recording"),
            std::string::npos)
      << node.status();
  EXPECT_TRUE(node.lastFile().empty());
}

TEST_F(PhantomPcapWriteNodeTest, HasNothingToWriteWithNothingOnItsPin) {
  node.setRecording(true);
  pulse(node, "write");
  node.process();
  node.onUnload();
  EXPECT_TRUE(datagramsIn(PhFilePath::fromUtf8(node.lastFile())).empty());
  EXPECT_EQ(node.status().find("lost"), std::string::npos);
}

TEST_F(PhantomPcapWriteNodeTest, ASceneThatStopsEndsItsTake) {
  node.setRecordOnStart(true);
  node.onStart();
  EXPECT_TRUE(node.recording());
  writeNow(PhVariant(std::string("kept")));
  node.onStop();
  EXPECT_FALSE(node.recording());
  EXPECT_EQ(heard()[0].payload, "kept");
}

TEST_F(PhantomPcapWriteNodeTest, ChannelsAreUdpPorts) {
  EXPECT_EQ(node.channel(), 9000);
  node.setChannel(0);
  EXPECT_EQ(node.channel(), 1);
  node.setChannel(70000);
  EXPECT_EQ(node.channel(), 65535);
}

TEST(PhantomPcapWriteNode, ItsSettingsSurviveAProject) {
  PhPcapWriteNode saved;
  saved.setPath("project://messages.pcap");
  saved.setChannel(4242);
  saved.setRecordOnStart(true);
  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  EXPECT_FALSE(archive.has("recording"));
  EXPECT_FALSE(archive.has("status"));
  EXPECT_FALSE(archive.has("lastFile"));

  PhPcapWriteNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_EQ(loaded.path(), "project://messages.pcap");
  EXPECT_EQ(loaded.channel(), 4242);
  EXPECT_TRUE(loaded.recordOnStart());
}

// Through the graph's own executor rather than by calling it: each step's
// message with that step's pulse, none lost and none repeated.
TEST(PhantomPcapWriteNode, TakesEveryStepsMessageInARunningGraph) {
  std::error_code ignored;
  std::filesystem::remove_all(scratchFile("graph"), ignored);

  PhGraphScene scene;
  auto *source = static_cast<MessageSourceNode *>(
      scene.graph().addNode(std::make_shared<MessageSourceNode>()));
  auto *writer = static_cast<PhPcapWriteNode *>(
      scene.graph().addNode(std::make_shared<PhPcapWriteNode>()));
  writer->setPath(pathText(scratchFile("graph") / "take.pcap"));
  writer->setRecordOnStart(true);
  ASSERT_NE(scene.graph().connect(source->findOutput("data"),
                                  writer->findInput("data")),
            nullptr);
  ASSERT_NE(scene.graph().connect(source->findOutput("fire"),
                                  writer->findInput("write")),
            nullptr);

  scene.start();
  EXPECT_TRUE(writer->recording());
  constexpr int kSteps = 50;
  for (int i = 0; i < kSteps; ++i)
    scene.update(0.016);
  scene.stop();
  EXPECT_FALSE(writer->recording());
  ASSERT_TRUE(waitFor([&] {
    return writer->status().find("Saved") != std::string::npos;
  })) << writer->status();

  const auto heard = datagramsIn(PhFilePath::fromUtf8(writer->lastFile()));
  ASSERT_EQ(heard.size(), size_t(kSteps));
  for (int i = 0; i < kSteps; ++i)
    ASSERT_EQ(heard[i].payload, std::to_string(i + 1)) << i;
}

TEST(PhantomPcapRecorderNode, RecordsFromAnInterfaceUntilToldOtherwise) {
  PhPcapRecorderNode node;
  EXPECT_EQ(node.source(), PhPcapRecordSource::Interface);
  EXPECT_TRUE(node.ports().empty());
}

TEST(PhantomPcapRecorderNode, ItsSourceSurvivesAProject) {
  PhPcapRecorderNode saved;
  saved.setSource(PhPcapRecordSource::Engine);
  saved.setPorts("9000, 6454");
  const PhArchive archive =
      PhReflectionArchive::save(&saved, saved.getTypeInfo());
  // By name, so a value added later cannot change what a project meant.
  EXPECT_EQ(archive.find("source")->asString(), "Engine");

  PhPcapRecorderNode loaded;
  ASSERT_TRUE(
      PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), archive));
  EXPECT_EQ(loaded.source(), PhPcapRecordSource::Engine);
  EXPECT_EQ(loaded.ports(), "9000, 6454");
}

// And asks nothing of Npcap for a choice it does not offer.
TEST(PhantomPcapRecorderNode, OnEngineItOffersNoInterfaces) {
  PhPcapRecorderNode node;
  node.setSource(PhPcapRecordSource::Engine);
  EXPECT_EQ(node.deviceChoices(), "\tChoose an interface");
}

TEST(PhantomPcapRecorderNode, RecordsWhatTheEngineReceives) {
  std::error_code ignored;
  std::filesystem::remove_all(scratchFile("node-engine"), ignored);
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const uint16_t port = freePort();

  RecorderNode node;
  node.recorder().setNetworkServer(&server);
  node.setSource(PhPcapRecordSource::Engine);
  node.setPorts(std::to_string(port));
  node.setPath(pathText(scratchFile("node-engine") / "take.pcap"));

  pulse(node, "record");
  node.process();
  EXPECT_TRUE(node.recording()) << node.status();

  PhUdpSocket sender;
  ASSERT_TRUE(sender.open());
  const std::string message = "through the node";
  sender.sendTo(message.data(), message.size(),
                PhEndpoint(PhIpAddress::loopback(), port));
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return node.findOutput("packets")->value().toReal() == 1.0;
  }));

  node.onUnload();
  const auto heard = datagramsIn(PhFilePath::fromUtf8(node.lastFile()));
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(heard[0].payload, message);
  server.finalize();
}

// ── A serial take, there and back ─────────────────────────────────────────

#if !defined(_WIN32)

#include <graph/nodes/serial/PhSerialReadNode.hpp>
#include <graph/nodes/serial/PhSerialWriteNode.hpp>
#include <serial/PhSerialServer.hpp>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace {
// A pseudo-terminal: the test holds the master, a serial node opens the slave.
struct SerialEnd {
  int master = -1;
  std::string path;
  SerialEnd() {
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0)
      if (const char *name = ptsname(master))
        path = name;
  }
  ~SerialEnd() {
    if (master >= 0)
      ::close(master);
  }
  void write(const std::string &bytes) {
    [[maybe_unused]] const auto n = ::write(master, bytes.data(), bytes.size());
  }
  std::string read(size_t count) {
    std::string got;
    waitFor([&] {
      pollfd pfd{master, POLLIN, 0};
      char buffer[256];
      while (::poll(&pfd, 1, 0) > 0) {
        const auto n = ::read(master, buffer, sizeof(buffer));
        if (n <= 0)
          break;
        got.append(buffer, size_t(n));
      }
      return got.size() >= count;
    });
    return got;
  }
};
} // namespace

// What DataCapture did: a serial device recorded through a graph (Serial Read
// -> Pcap Write), and played back to a serial port (Pcap Player on Graph ->
// Serial Write). Every byte, in order, and nothing on the network.
TEST(PhantomPcapSerialTake, ASerialTakeGoesBackToASerialPort) {
  SerialEnd device;
  SerialEnd replayed;
  ASSERT_FALSE(device.path.empty());
  ASSERT_FALSE(replayed.path.empty());
  PhSerialServer server;
  ASSERT_TRUE(server.initialize());

  PhSerialReadNode reader;
  reader.setSerialServer(&server);
  reader.setPath(device.path);
  reader.startNode();
  WritingNode writer;
  std::error_code ignored;
  std::filesystem::remove_all(scratchFile("serial"), ignored);
  writer.setPath(pathText(scratchFile("serial") / "take.pcap"));
  writer.setRecording(true);

  // Written in pieces, several between two steps.
  const std::vector<std::string> pieces = {"$GPGGA,1", "23519,",
                                           "4807.038,N\r\n", "$GPGGA,123520,",
                                           "4807.039,N\r\n"};
  auto *received = reader.findOutput("received");
  uint64_t seen = received->revision();
  for (size_t step = 0; step < pieces.size() + 6; ++step) {
    if (step < pieces.size())
      device.write(pieces[step]);
    if (step % 2 == 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
    reader.process();
    if (received->revision() != seen) {
      seen = received->revision();
      writer.findInput("data")->setValue(reader.findOutput("data")->value());
      pulse(writer, "write");
      writer.process();
    }
  }
  writer.onUnload(); // finished and on the disk
  const std::string take = writer.lastFile();
  reader.stopNode();

  LoadedNode player;
  player.setPath(take);
  player.setOutput(PhPcapOutput::Graph);
  PhSerialWriteNode sender;
  sender.setSerialServer(&server);
  sender.setPath(replayed.path);
  sender.setAppendNewline(false); // the take has its own line endings
  sender.startNode();
  auto *played = player.findOutput("played");
  uint64_t heard = played->revision();
  player.onLoad();
  player.onStart();
  pulse(player, "play");
  waitFor([&] {
    player.process();
    if (played->revision() != heard) {
      heard = played->revision();
      sender.findInput("data")->setValue(player.findOutput("data")->value());
      pulse(sender, "trigger");
      sender.process();
    }
    return player.transport()->playbackState() == PhPlaybackState::Ended &&
           played->revision() == heard;
  });

  std::string all;
  for (const auto &piece : pieces)
    all += piece;
  EXPECT_EQ(replayed.read(all.size()), all);

  sender.stopNode();
  player.onStop();
  player.onUnload();
  server.finalize();
}

#endif
