#include <PhFilePath.hpp>
#include <PhGraphPort.hpp>
#include <PhIpAddress.hpp>
#include <PhPcapApi.hpp>
#include <PhPcapCapture.hpp>
#include <PhPcapIndex.hpp>
#include <PhPcapPacket.hpp>
#include <PhPcapPlayer.hpp>
#include <PhPcapPlayerNode.hpp>
#include <PhPcapReader.hpp>
#include <PhPcapRecorder.hpp>
#include <PhPcapRecorderNode.hpp>
#include <PhPcapUdpSink.hpp>
#include <PhPcapWriter.hpp>
#include <PhReflection.hpp>
#include <PhReflectionArchive.hpp>
#include <PhSceneTransport.hpp>
#include <PhUdpSocket.hpp>
#include <PhVariant.hpp>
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
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <pcap/dlt.h>
#include <string>
#include <thread>
#include <vector>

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

void pulse(PhGraphNode &node, const char *pin) {
  node.findInput(pin)->setValue(PhVariant(true));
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
// end goes away, or Linux's device for exactly this.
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
#else
    path = "/dev/full";
#endif
  }
  ~FailingTarget() { startFailing(); }

  void startFailing() {
#ifdef _WIN32
    if (_server != INVALID_HANDLE_VALUE)
      CloseHandle(_server);
    _server = INVALID_HANDLE_VALUE;
#endif
  }

  std::filesystem::path path;

private:
#ifdef _WIN32
  HANDLE _server = INVALID_HANDLE_VALUE;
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
  const std::string first = recorder.deviceChoices("");
  EXPECT_EQ(first.substr(0, 1), "\t"); // nothing chosen is a choice
  ASSERT_TRUE(waitFor([&] {
    return recorder.deviceChoices("").find("eth0") != std::string::npos;
  }));
  EXPECT_GE(recorder.deviceChoicesRevision(), 1u);

  const std::string choices = recorder.deviceChoices("eth0");
  // One line each, a name and a label: no stray tab from the description, and
  // the name where there is no description.
  EXPECT_NE(choices.find("\neth0\tWired One"), std::string::npos) << choices;
  EXPECT_NE(choices.find("\nwlan0\twlan0"), std::string::npos) << choices;
  EXPECT_EQ(choices.find("not here"), std::string::npos);

  // Saved on another computer, or unplugged: still what is set, and shown so.
  const std::string gone = recorder.deviceChoices("eth9");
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
  EXPECT_EQ(recorder.deviceChoices(""), "\tChoose an interface");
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
