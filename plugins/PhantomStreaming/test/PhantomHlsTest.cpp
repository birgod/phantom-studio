#include <media/PhMediaDecoder.hpp>
#include <network/PhHttpClient.hpp>
#include "PhCmafMuxer.hpp"
#include "PhHlsEncoder.hpp"
#include "PhHlsServer.hpp"
#include "PhHlsStream.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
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

// Feeds `count` frames (and their sound) starting at frame `first`.
void feed(PhHlsEncoder &encoder, int first, int count) {
  std::vector<float> tone(1600 * 2);
  for (int i = first; i < first + count; ++i) {
    const auto pixels = frame(i);
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), kWidth * 4, i / kFps))
        << encoder.lastError();
    for (int s = 0; s < 1600; ++s)
      tone[s * 2] = tone[s * 2 + 1] =
          0.3f * static_cast<float>(
                     std::sin(2 * 3.14159265 * 440 * (i * 1600 + s) / 48000.0));
    encoder.sendAudio(tone.data(), 1600, 2, 48000);
  }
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

TEST(PhantomHlsTest, SegmentsPlayBackAsMp4) {
  PhHlsStream::Settings settings;
  auto stream = std::make_shared<PhHlsStream>(settings);
  PhHlsEncoder::Settings config;
  config.width = kWidth;
  config.height = kHeight;
  config.bitrate = 1000000;
  PhHlsEncoder encoder(config, stream);
  feed(encoder, 0, 150); // five seconds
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
  EXPECT_EQ(segments, 2) << playlist;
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
  feed(encoder, 75, 75);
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
