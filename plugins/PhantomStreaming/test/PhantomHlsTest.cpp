#include <media/PhMediaDecoder.hpp>
#include <network/PhHttpClient.hpp>
#include "PhCmafMuxer.hpp"
#include "PhHlsEncoder.hpp"
#include "PhHlsServer.hpp"
#include "PhHlsStream.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr double kFps = 30.0;

struct Box {
  std::string type;
  size_t offset = 0; // of the header
  size_t size = 0;
};

uint32_t be32(const std::vector<uint8_t> &b, size_t at) {
  return (uint32_t(b[at]) << 24) | (uint32_t(b[at + 1]) << 16) |
         (uint32_t(b[at + 2]) << 8) | b[at + 3];
}

std::vector<Box> boxes(const std::vector<uint8_t> &bytes, size_t from = 0,
                       size_t to = SIZE_MAX) {
  std::vector<Box> out;
  to = std::min(to, bytes.size());
  size_t at = from;
  while (at + 8 <= to) {
    Box box;
    box.size = be32(bytes, at);
    box.type.assign(reinterpret_cast<const char *>(&bytes[at + 4]), 4);
    box.offset = at;
    if (box.size < 8 || at + box.size > to)
      break;
    out.push_back(box);
    at += box.size;
  }
  return out;
}

std::vector<std::string> types(const std::vector<Box> &list) {
  std::vector<std::string> out;
  for (const auto &b : list)
    out.push_back(b.type);
  return out;
}

const Box *child(const std::vector<uint8_t> &bytes, const Box &parent,
                 const std::string &type, size_t skip = 8) {
  static std::vector<Box> found;
  found = boxes(bytes, parent.offset + skip, parent.offset + parent.size);
  for (const auto &b : found)
    if (b.type == type)
      return &b;
  return nullptr;
}

// A frame with a grey square that brightens, over a fixed background.
std::vector<uint8_t> frame(int index) {
  std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      uint8_t *p = &pixels[(static_cast<size_t>(y) * kWidth + x) * 4];
      const bool square =
          std::abs(x - kWidth / 2) < 32 && std::abs(y - kHeight / 2) < 32;
      p[0] = static_cast<uint8_t>(square ? 40 + (index % 50) * 4 : 60 + x / 4);
      p[1] = static_cast<uint8_t>(square ? 40 + (index % 50) * 4 : 90);
      p[2] = static_cast<uint8_t>(square ? 40 + (index % 50) * 4 : 60 + y / 4);
      p[3] = 255;
    }
  return pixels;
}

// The same picture as an HDR output reads it back: RGB10A2 words, R in the
// low bits, already in the signal's encoding.
std::vector<uint8_t> frame10(int index) {
  std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const bool square =
          std::abs(x - kWidth / 2) < 32 && std::abs(y - kHeight / 2) < 32;
      const uint32_t level = square ? 160 + (index % 50) * 16 : 0;
      const uint32_t r = square ? level : 240 + x;
      const uint32_t g = square ? level : 360;
      const uint32_t b = square ? level : 240 + y;
      const uint32_t word = r | (g << 10) | (b << 20) | (3u << 30);
      std::memcpy(&pixels[(static_cast<size_t>(y) * kWidth + x) * 4], &word, 4);
    }
  return pixels;
}

// The box at the end of a path of types below `parent`, the first of each
// type. Each step also says where the box it searches (the one found before)
// has its children, counted from its start: 8 for a plain box, more for a
// full box or a sample entry, whose own fields come first.
std::optional<Box>
path(const std::vector<uint8_t> &bytes, Box parent,
     const std::vector<std::pair<std::string, size_t>> &steps) {
  for (const auto &[type, skip] : steps) {
    const Box *found = child(bytes, parent, type, skip);
    if (!found)
      return std::nullopt;
    parent = *found;
  }
  return parent;
}

uint16_t be16(const std::vector<uint8_t> &b, size_t at) {
  return static_cast<uint16_t>((b[at] << 8) | b[at + 1]);
}

// Feeds `count` frames (and their sound) starting at frame `first`, about three
// times as fast as they would come, or as fast as they are encoded. `hdr` sends
// them as RGB10A2.
void feed(PhHlsEncoder &encoder, int first, int count, bool hdr = false) {
  std::vector<float> tone(1600 * 2);
  for (int i = first; i < first + count; ++i) {
    const auto pixels = hdr ? frame10(i) : frame(i);
    while (!encoder.takesFrame())
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), kWidth * 4, i / kFps))
        << encoder.lastError();
    for (int s = 0; s < 1600; ++s)
      tone[s * 2] = tone[s * 2 + 1] =
          0.3f * static_cast<float>(
                     std::sin(2 * 3.14159265 * 440 * (i * 1600 + s) / 48000.0));
    encoder.sendAudio(tone.data(), 1600, 2, 48000);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

// Feeds frames from `next` until `done`, for at most ten seconds, and returns
// the frame after the last. An encoder may finish frames on its own thread
// (GStreamer) and hands them on only as the next frame is sent, so a test waits
// for what it needs by feeding on.
int feedUntil(PhHlsEncoder &encoder, int next,
              const std::function<bool()> &done, bool hdr = false) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!done() && std::chrono::steady_clock::now() < deadline) {
    feed(encoder, next++, 1, hdr);
  }
  return next;
}

} // namespace

TEST(PhantomHlsTest, CmafBoxesAreWellFormed) {
  PhCmafTrack video;
  video.width = 64;
  video.height = 48;
  video.config = {1,    66,   0xc0, 30,
                  0xff, 0xe0, 0}; // avcC without sets: shape only
  PhCmafTrack audio;
  audio.video = false;
  audio.timescale = 48000;
  audio.sampleRate = 48000;
  audio.channels = 2;
  audio.config = {0x11, 0x90};
  PhCmafMuxer muxer({video, audio});

  const auto init = muxer.initSegment();
  const auto top = boxes(init);
  ASSERT_EQ(types(top), (std::vector<std::string>{"ftyp", "moov"}));
  EXPECT_EQ(top[1].offset + top[1].size, init.size());
  const auto moov =
      types(boxes(init, top[1].offset + 8, top[1].offset + top[1].size));
  EXPECT_EQ(moov, (std::vector<std::string>{"mvhd", "trak", "trak", "mvex"}));

  PhCmafSample v1{{0, 0, 0, 2, 0x65, 0x88}, 9000, 0, 3000, true};
  PhCmafSample v2{{0, 0, 0, 2, 0x41, 0x9a}, 12000, 0, 3000, false};
  PhCmafSample a1{{0x21, 0x10, 0x04}, 4800, 0, 1024, true};
  const auto fragment = muxer.fragment({{v1, v2}, {a1}}, true);
  const auto parts = boxes(fragment);
  ASSERT_EQ(types(parts), (std::vector<std::string>{"styp", "moof", "mdat"}));
  EXPECT_EQ(parts[2].size, 8u + 6 + 6 + 3);

  // Each track's trun points at its own bytes in the mdat.
  const Box &moof = parts[1];
  const auto trafs = boxes(fragment, moof.offset + 8, moof.offset + moof.size);
  int seen = 0;
  for (const auto &traf : trafs) {
    if (traf.type != "traf")
      continue;
    const auto inner =
        boxes(fragment, traf.offset + 8, traf.offset + traf.size);
    for (const auto &box : inner) {
      if (box.type != "trun")
        continue;
      const uint32_t dataOffset = be32(fragment, box.offset + 16);
      const size_t sample = moof.offset + dataOffset;
      const uint8_t expected = seen == 0 ? 0 : 0x21;
      EXPECT_EQ(fragment[sample], expected) << "track " << seen;
      ++seen;
    }
  }
  EXPECT_EQ(seen, 2);
  // Later fragments of a segment carry no styp.
  EXPECT_EQ(types(boxes(muxer.fragment({{v2}, {}}, false)))[0], "moof");
}

// From the init segment's moov down to the video sample entry's children.
const std::vector<std::pair<std::string, size_t>> kToSampleEntry = {
    {"trak", 8}, {"mdia", 8}, {"minf", 8}, {"stbl", 8}, {"stsd", 8}};
constexpr size_t kStsdChildren = 16;        // version, flags, entry count
constexpr size_t kVisualEntryChildren = 86; // the visual sample entry's fields

// An HDR track says what it is where a player looks before decoding: hvc1
// with the colour, the mastering display and the light levels beside hvcC.
TEST(PhantomHlsTest, AnHdrTrackDeclaresItsColour) {
  PhCmafTrack video;
  video.width = 64;
  video.height = 48;
  video.codec = PhMediaVideoCodec::HEVC;
  video.config = std::vector<uint8_t>(23, 0); // shape only
  video.config[0] = 1;
  video.color = {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
  video.hdr.masteringDisplay = PhHdrMasteringDisplay::P3D65;
  video.hdr.maxMasteringLuminance = 1000.0f;
  video.hdr.minMasteringLuminance = 0.0001f;
  video.hdr.maxContentLightLevel = 1000.0f;
  video.hdr.maxFrameAverageLightLevel = 400.0f;
  const auto init = PhCmafMuxer({video}).initSegment();
  const auto top = boxes(init);
  ASSERT_EQ(types(top), (std::vector<std::string>{"ftyp", "moov"}));
  const auto stsd = path(init, top[1], kToSampleEntry);
  ASSERT_TRUE(stsd);
  const auto entries =
      boxes(init, stsd->offset + kStsdChildren, stsd->offset + stsd->size);
  ASSERT_EQ(types(entries), (std::vector<std::string>{"hvc1"}));
  const Box &hvc1 = entries[0];
  const auto inner =
      boxes(init, hvc1.offset + kVisualEntryChildren, hvc1.offset + hvc1.size);
  ASSERT_EQ(types(inner),
            (std::vector<std::string>{"hvcC", "colr", "mdcv", "clli"}));

  const size_t colr = inner[1].offset + 8;
  EXPECT_EQ(std::string(init.begin() + colr, init.begin() + colr + 4), "nclx");
  EXPECT_EQ(be16(init, colr + 4), 9);  // BT.2020
  EXPECT_EQ(be16(init, colr + 6), 16); // PQ
  EXPECT_EQ(be16(init, colr + 8), 9);  // BT.2020 non-constant luminance
  EXPECT_EQ(init[colr + 10], 0);       // limited range

  // Green, blue, red, white in units of 0.00002; luminance in 0.0001 cd/m2.
  const size_t mdcv = inner[2].offset + 8;
  ASSERT_EQ(inner[2].size, 8u + 24);
  const uint16_t expected[] = {13250, 34500, 7500,  3000,
                               34000, 16000, 15635, 16450};
  for (int i = 0; i < 8; ++i)
    EXPECT_EQ(be16(init, mdcv + i * 2), expected[i]) << "value " << i;
  EXPECT_EQ(be32(init, mdcv + 16), 10000000u);
  EXPECT_EQ(be32(init, mdcv + 20), 1u);

  const size_t clli = inner[3].offset + 8;
  ASSERT_EQ(inner[3].size, 8u + 4);
  EXPECT_EQ(be16(init, clli), 1000);
  EXPECT_EQ(be16(init, clli + 2), 400);

  // HLG says so; light levels nobody measured are left out.
  video.color.transfer = PhColorTransfer::Hlg;
  video.hdr.maxContentLightLevel = 0.0f;
  video.hdr.maxFrameAverageLightLevel = 0.0f;
  const auto hlg = PhCmafMuxer({video}).initSegment();
  const auto hlgEntry = boxes(
      hlg, path(hlg, boxes(hlg)[1], kToSampleEntry)->offset + kStsdChildren)[0];
  const auto hlgInner = boxes(hlg, hlgEntry.offset + kVisualEntryChildren,
                              hlgEntry.offset + hlgEntry.size);
  ASSERT_EQ(types(hlgInner),
            (std::vector<std::string>{"hvcC", "colr", "mdcv"}));
  EXPECT_EQ(be16(hlg, hlgInner[1].offset + 8 + 6), 18);

  // SDR H.264 is as it always was: avcC alone.
  PhCmafTrack sdr;
  sdr.width = 64;
  sdr.height = 48;
  sdr.config = {1, 66, 0xc0, 30, 0xff, 0xe0, 0};
  const auto plain = PhCmafMuxer({sdr}).initSegment();
  const auto plainEntry =
      boxes(plain, path(plain, boxes(plain)[1], kToSampleEntry)->offset +
                       kStsdChildren)[0];
  EXPECT_EQ(plainEntry.type, "avc1");
  EXPECT_EQ(types(boxes(plain, plainEntry.offset + kVisualEntryChildren,
                        plainEntry.offset + plainEntry.size)),
            (std::vector<std::string>{"avcC"}));
}

TEST(PhantomHlsTest, CodecNamesFollowRfc6381) {
  EXPECT_EQ(PhHlsStream::codecName(PhMediaVideoCodec::H264,
                                   {1, 0x64, 0x00, 0x28, 0xff}),
            "avc1.640028");
  // Main 10, Main tier, level 4 (120): compatible with Main 10 (flag 2),
  // progressive source only.
  std::vector<uint8_t> hvcC(23, 0);
  hvcC[0] = 1;
  hvcC[1] = 0x02;
  hvcC[2] = 0x20; // flag 2 of 32, counted from the top
  hvcC[6] = 0xb0;
  hvcC[12] = 120;
  EXPECT_EQ(PhHlsStream::codecName(PhMediaVideoCodec::HEVC, hvcC),
            "hvc1.2.4.L120.B0");
  // Main, High tier, also Main-compatible; constraint bytes up to the last
  // that is not zero.
  hvcC[1] = 0x21;
  hvcC[2] = 0x60;
  hvcC[8] = 0x01;
  hvcC[12] = 153;
  EXPECT_EQ(PhHlsStream::codecName(PhMediaVideoCodec::HEVC, hvcC),
            "hvc1.1.6.H153.B0.0.1");
  EXPECT_EQ(PhHlsStream::codecName(PhMediaVideoCodec::HEVC, {1, 2}), "");
  EXPECT_EQ(PhHlsStream::audioCodecName({0x11, 0x90}), "mp4a.40.2");
  EXPECT_EQ(PhHlsStream::audioCodecName({0x29, 0x90}), "mp4a.40.5");
}

// An HDR picture over HLS: HEVC Main 10 in hvc1, and a multivariant
// playlist saying PQ -- what an Apple player needs to show it as HDR.
TEST(PhantomHlsTest, AnHdrStreamIsHevcMain10WithItsRange) {
  std::string why;
  if (!PhCanvasEncoder::canEncodeHdr(kWidth, kHeight, &why))
    GTEST_SKIP() << "no HEVC Main 10 encoder here: " << why;
  PhHlsStream::Settings settings;
  settings.bandwidth = 1128000;
  auto stream = std::make_shared<PhHlsStream>(settings);
  PhHlsEncoder::Settings config;
  config.width = kWidth;
  config.height = kHeight;
  config.bitrate = 1000000;
  config.color = {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
  config.hdr.maxContentLightLevel = 600.0f;
  config.hdr.maxFrameAverageLightLevel = 200.0f;
  PhHlsEncoder encoder(config, stream);
  feed(encoder, 0, 150, true);
  feedUntil(encoder, 150, [&] { return stream->latestSegment() >= 1; }, true);
  ASSERT_TRUE(stream->started());

  const std::string main = stream->multivariantPlaylist("index.m3u8");
  EXPECT_NE(main.find("VIDEO-RANGE=PQ"), std::string::npos) << main;
  EXPECT_NE(main.find("RESOLUTION=320x240"), std::string::npos) << main;
  EXPECT_NE(main.find("FRAME-RATE=30.000"), std::string::npos) << main;
  EXPECT_TRUE(std::regex_search(
      main,
      std::regex(R"re(CODECS="hvc1\.2\.\w+\.[LH]\d+[.\w]*,mp4a\.40\.2")re")))
      << main;
  EXPECT_TRUE(main.ends_with("\nindex.m3u8\n")) << main;

  std::vector<uint8_t> init;
  ASSERT_TRUE(stream->initSegment(1, init));
  const auto stsd = path(init, boxes(init)[1], kToSampleEntry);
  ASSERT_TRUE(stsd);
  const Box entry = boxes(init, stsd->offset + kStsdChildren)[0];
  ASSERT_EQ(entry.type, "hvc1");
  const auto inner = boxes(init, entry.offset + kVisualEntryChildren,
                           entry.offset + entry.size);
  ASSERT_EQ(types(inner),
            (std::vector<std::string>{"hvcC", "colr", "mdcv", "clli"}));
  const size_t hvcC = inner[0].offset + 8;
  EXPECT_EQ(init[hvcC + 1] & 0x1f, 2) << "Main 10";
  EXPECT_EQ(init[hvcC + 17] & 0x07, 2) << "10-bit luma";
  EXPECT_EQ(be16(init, inner[1].offset + 8 + 6), 16) << "PQ";

  // PH_HLS_TEST_KEEP leaves init + segments for ffprobe to judge.
  if (std::getenv("PH_HLS_TEST_KEEP")) {
    std::vector<uint8_t> file = init, bytes;
    for (int64_t msn = 0; msn < 2 && stream->segment(msn, bytes); ++msn)
      file.insert(file.end(), bytes.begin(), bytes.end());
    const auto keep =
        std::filesystem::temp_directory_path() / "phantom_hls_hdr_test.mp4";
    std::ofstream out(keep, std::ios::binary);
    out.write(reinterpret_cast<const char *>(file.data()),
              static_cast<std::streamsize>(file.size()));
    std::printf("kept %s\n", keep.string().c_str());
  }
}

TEST(PhantomHlsTest, SegmentsPlayBackAsMp4) {
  PhHlsStream::Settings settings;
  auto stream = std::make_shared<PhHlsStream>(settings);
  PhHlsEncoder::Settings config;
  config.width = kWidth;
  config.height = kHeight;
  config.bitrate = 1000000;
  PhHlsEncoder encoder(config, stream);
  feed(encoder, 0, 150); // five seconds
  feedUntil(encoder, 150, [&] { return stream->latestSegment() >= 1; });
  ASSERT_TRUE(stream->started());

  const std::string playlist = stream->playlist();
  EXPECT_NE(playlist.find("#EXT-X-PART-INF:PART-TARGET=0.334"),
            std::string::npos)
      << playlist;
  EXPECT_NE(playlist.find("CAN-BLOCK-RELOAD=YES"), std::string::npos);
  EXPECT_NE(playlist.find("#EXT-X-MAP:URI=\"init1.mp4\""), std::string::npos);
  EXPECT_NE(playlist.find("#EXT-X-PRELOAD-HINT:TYPE=PART"), std::string::npos);
  EXPECT_NE(playlist.find("INDEPENDENT=YES"), std::string::npos);
  // Segments of about two seconds, as the keyframes were placed.
  const std::regex extinf(R"(#EXTINF:([0-9.]+),)");
  int segments = 0;
  for (auto it = std::sregex_iterator(playlist.begin(), playlist.end(), extinf);
       it != std::sregex_iterator(); ++it) {
    EXPECT_NEAR(std::stod((*it)[1]), 2.0, 0.05) << playlist;
    ++segments;
  }
  EXPECT_GE(segments, 2) << playlist;
  int parts = 0;
  for (size_t at = playlist.find("#EXT-X-PART:"); at != std::string::npos;
       at = playlist.find("#EXT-X-PART:", at + 1))
    ++parts;
  EXPECT_GE(parts, 12) << playlist;

  // init + segments as one fragmented MP4: what a platform demuxer makes of it
  // is what a player will.
  std::vector<uint8_t> file, bytes;
  ASSERT_TRUE(stream->initSegment(1, file));
  for (int64_t msn = 0; msn < 2; ++msn) {
    ASSERT_TRUE(stream->segment(msn, bytes)) << msn;
    file.insert(file.end(), bytes.begin(), bytes.end());
  }
  const auto path =
      std::filesystem::temp_directory_path() / "phantom_hls_test.mp4";
  {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(file.data()),
              static_cast<std::streamsize>(file.size()));
  }
  PhMediaDecoder decoder;
  ASSERT_TRUE(decoder.open(path.string())) << decoder.lastError();
  EXPECT_TRUE(decoder.info().hasVideo);
  EXPECT_TRUE(decoder.info().hasAudio);
  EXPECT_EQ(decoder.info().width, kWidth);
  int frames = 0;
  double last = -1.0;
  std::vector<float> sound(4096 * 2);
  int64_t samples = 0;
  for (;;) {
    double pts = 0.0;
    auto image = decoder.readVideoFrame(&pts);
    if (!image)
      break;
    EXPECT_GT(pts, last);
    last = pts;
    ++frames;
    samples += decoder.readAudio(sound.data(), 1600);
  }
  EXPECT_NEAR(frames, 120, 2); // two segments of two seconds
  EXPECT_GT(samples, 48000);
  decoder.close();
  // PH_HLS_TEST_KEEP leaves the file for another demuxer to judge (ffprobe).
  if (std::getenv("PH_HLS_TEST_KEEP"))
    std::printf("kept %s\n", path.string().c_str());
  else
    std::filesystem::remove(path);
}

// Not run by default: serves a test pattern in real time on port 8888 for
// PH_HLS_SERVE_SECONDS (default 30), for a real player to try --
// http://localhost:8888/hls/test/ in a browser, or ffmpeg/ffplay on
// .../index.m3u8. Run with --gtest_also_run_disabled_tests.
TEST(PhantomHlsTest, DISABLED_ServeATestPattern) {
  const char *env = std::getenv("PH_HLS_SERVE_SECONDS");
  const int seconds = env ? std::atoi(env) : 30;
  auto server = PhHlsServer::acquire(8888);
  ASSERT_NE(server, nullptr);
  auto stream = std::make_shared<PhHlsStream>(PhHlsStream::Settings{});
  server->publish("test", stream);
  PhHlsEncoder::Settings config;
  config.width = kWidth;
  config.height = kHeight;
  PhHlsEncoder encoder(config, stream);
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < seconds * 30; ++i) {
    feed(encoder, i, 1);
    std::this_thread::sleep_until(
        start + std::chrono::microseconds(int64_t(i + 1) * 1000000 / 30));
  }
  stream->abort();
  server->unpublish("test", stream.get());
}

TEST(PhantomHlsTest, BlockingReloadAndPreloadHintOverHttp) {
  auto server = PhHlsServer::acquire(0);
  ASSERT_NE(server, nullptr);
  auto stream = std::make_shared<PhHlsStream>(PhHlsStream::Settings{});
  server->publish("show", stream);
  PhHlsEncoder::Settings config;
  config.width = kWidth;
  config.height = kHeight;
  PhHlsEncoder encoder(config, stream);
  feed(encoder, 0, 75);
  const int nextFrame =
      feedUntil(encoder, 75, [&] { return stream->latestSegment() >= 0; });

  PhHttpClient http("http://127.0.0.1:" + std::to_string(server->port()));
  http.setReadTimeout(15);
  const auto page = http.get("/hls/show/");
  EXPECT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("lowLatencyMode"), std::string::npos);
  const auto playlist = http.get("/hls/show/index.m3u8");
  ASSERT_EQ(playlist.status, 200);
  EXPECT_EQ(playlist.header("Access-Control-Allow-Origin"), "*");
  EXPECT_EQ(http.get("/hls/show/init1.mp4").status, 200);
  EXPECT_EQ(http.get("/hls/show/seg0.m4s").status, 200);
  EXPECT_EQ(http.get("/hls/nobody/index.m3u8").status, 404);
  // The player page starts from the multivariant playlist, which names the
  // media one and says what it holds.
  EXPECT_NE(page.body.find("main.m3u8"), std::string::npos);
  const auto main = http.get("/hls/show/main.m3u8");
  ASSERT_EQ(main.status, 200);
  EXPECT_EQ(main.header("Access-Control-Allow-Origin"), "*");
  EXPECT_NE(main.body.find("#EXT-X-STREAM-INF:"), std::string::npos)
      << main.body;
  EXPECT_NE(main.body.find("VIDEO-RANGE=SDR"), std::string::npos) << main.body;
  EXPECT_NE(main.body.find("CODECS=\"avc1."), std::string::npos) << main.body;
  EXPECT_NE(main.body.find("\nindex.m3u8\n"), std::string::npos) << main.body;

  // The hinted part and the next segment do not exist yet: both requests wait
  // for them, and come back once the encoder has made them.
  const std::smatch match = [&] {
    std::smatch m;
    std::regex_search(
        playlist.body, m,
        std::regex(R"(PRELOAD-HINT:TYPE=PART,URI="part(\d+)\.(\d+)\.m4s")"));
    return m;
  }();
  ASSERT_EQ(match.size(), 3u) << playlist.body;
  const std::string hinted =
      "/hls/show/part" + match[1].str() + "." + match[2].str() + ".m4s";
  const int64_t next = stream->latestSegment() + 1;
  auto partRequest = std::async(std::launch::async, [&] {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(server->port()));
    client.setReadTimeout(15);
    return client.get(hinted);
  });
  auto reloadRequest = std::async(std::launch::async, [&] {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(server->port()));
    client.setReadTimeout(15);
    return client.get("/hls/show/index.m3u8?_HLS_msn=" + std::to_string(next));
  });
  EXPECT_EQ(reloadRequest.wait_for(std::chrono::milliseconds(300)),
            std::future_status::timeout)
      << "the blocking reload answered before its segment existed";
  feedUntil(encoder, nextFrame, [&] {
    return partRequest.wait_for(std::chrono::seconds(0)) ==
               std::future_status::ready &&
           reloadRequest.wait_for(std::chrono::seconds(0)) ==
               std::future_status::ready;
  });
  const auto part = partRequest.get();
  EXPECT_EQ(part.status, 200);
  EXPECT_FALSE(part.body.empty());
  const auto reload = reloadRequest.get();
  ASSERT_EQ(reload.status, 200);
  EXPECT_NE(reload.body.find("seg" + std::to_string(next) + ".m4s"),
            std::string::npos)
      << reload.body;

  stream->abort();
  server->unpublish("show", stream.get());
}
