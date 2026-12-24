// RTMP and RTSP: AMF0, URL parsing, and loopback sessions on this machine --
// the plugin's publisher into its own server, and a minimal RTSP client
// reading the plugin's RTSP server -- with what arrives decoded again.

#include <core/PhImage.hpp>
#include <media/PhMediaStreamDecoder.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpSocket.hpp>
#include "PhAmf0.hpp"
#include "PhCanvasEncoder.hpp"
#include "PhRtmpIngest.hpp"
#include "PhRtmpPublisher.hpp"
#include "PhRtspServer.hpp"
#include "PhRtspStream.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr double kFps = 30.0;

using namespace std::chrono_literals;

std::vector<uint8_t> pattern(int index) {
  std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      uint8_t *p = &pixels[(static_cast<size_t>(y) * kWidth + x) * 4];
      const bool square =
          std::abs(x - kWidth / 2) < 32 && std::abs(y - kHeight / 2) < 32;
      const uint8_t level = static_cast<uint8_t>(40 + (index % 50) * 4);
      p[0] = square ? level : static_cast<uint8_t>(60 + x / 4);
      p[1] = square ? level : 90;
      p[2] = square ? level : static_cast<uint8_t>(60 + y / 4);
      p[3] = 255;
    }
  return pixels;
}

PhCanvasEncoder::Settings smallStream() {
  PhCanvasEncoder::Settings s;
  s.width = kWidth;
  s.height = kHeight;
  s.bitrate = 1000000;
  s.keyframeInterval = 1.0;
  s.bitstream = PhMediaBitstream::LengthPrefixed;
  return s;
}

// Frames at about real time, so sockets see a stream, not a burst.
void play(PhCanvasEncoder &encoder, int first, int count,
          std::atomic<bool> *keyframe = nullptr) {
  std::vector<float> tone(1600 * 2);
  for (int i = first; i < first + count; ++i) {
    if (keyframe && keyframe->exchange(false))
      encoder.requestKeyframe();
    const auto pixels = pattern(i);
    while (!encoder.takesFrame())
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), kWidth * 4, i / kFps))
        << encoder.lastError();
    for (int s = 0; s < 1600; ++s)
      tone[s * 2] = tone[s * 2 + 1] =
          0.3f * static_cast<float>(
                     std::sin(2 * 3.14159265 * 440 * (i * 1600 + s) / 48000.0));
    encoder.sendAudio(tone.data(), 1600, 2, 48000);
    std::this_thread::sleep_for(10ms);
  }
}

// Everything the decoder makes of what it was sent. It may decode on its own
// thread (GStreamer) and say Again until the end, so it is drained to End.
std::vector<std::shared_ptr<PhImage>>
drainVideo(PhMediaStreamDecoder &decoder) {
  std::vector<std::shared_ptr<PhImage>> images;
  if (decoder.drain() != PhMediaStreamResult::Ok)
    return images;
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  while (std::chrono::steady_clock::now() < deadline) {
    std::shared_ptr<PhImage> image;
    const PhMediaStreamResult r = decoder.receiveVideo(image);
    if (r == PhMediaStreamResult::Ok)
      images.push_back(std::move(image));
    else if (r != PhMediaStreamResult::Again)
      break;
  }
  return images;
}

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

} // namespace

TEST(PhantomStreamingTest, Amf0RoundTrip) {
  std::vector<uint8_t> bytes;
  PhAmf0::str("connect").encode(bytes);
  PhAmf0::num(1).encode(bytes);
  PhAmf0::object({{"app", PhAmf0::str("live")}, {"ok", PhAmf0::boolean_(true)}})
      .encode(bytes);
  PhAmf0::null().encode(bytes);
  const auto values = PhAmf0::decodeAll(bytes.data(), bytes.size());
  ASSERT_EQ(values.size(), 4u);
  EXPECT_EQ(values[0].string, "connect");
  EXPECT_EQ(values[1].number, 1.0);
  ASSERT_NE(values[2].get("app"), nullptr);
  EXPECT_EQ(values[2].get("app")->string, "live");
  EXPECT_TRUE(values[2].get("ok")->boolean);
  EXPECT_EQ(values[3].type, PhAmf0::Type::Null);
}

TEST(PhantomStreamingTest, RtmpUrls) {
  PhRtmpPublisher::Destination d;
  std::string error;
  ASSERT_TRUE(PhRtmpPublisher::parse("rtmp://a.rtmp.youtube.com/live2",
                                     "abcd-1234", d, error));
  EXPECT_EQ(d.host, "a.rtmp.youtube.com");
  EXPECT_EQ(d.port, 1935);
  EXPECT_EQ(d.app, "live2");
  EXPECT_EQ(d.key, "abcd-1234");
  EXPECT_EQ(d.tcUrl, "rtmp://a.rtmp.youtube.com:1935/live2");
  ASSERT_TRUE(PhRtmpPublisher::parse("rtmp://10.0.0.5:1936/app/inst/key", "", d,
                                     error));
  EXPECT_EQ(d.port, 1936);
  EXPECT_EQ(d.app, "app/inst");
  EXPECT_EQ(d.key, "key");
  EXPECT_FALSE(
      PhRtmpPublisher::parse("rtmps://live.twitch.tv/app", "k", d, error));
  EXPECT_FALSE(PhRtmpPublisher::parse("rtmp://host/app", "", d, error))
      << "no key";
}

TEST(PhantomStreamingTest, RtmpPublishesIntoItsOwnServer) {
  auto ingest = std::make_shared<PhRtmpIngest>("camera", 0);
  ASSERT_TRUE(ingest->open());

  PhRtmpPublisher::Destination destination;
  std::string error;
  ASSERT_TRUE(PhRtmpPublisher::parse(
      "rtmp://127.0.0.1:" + std::to_string(ingest->port()) + "/live", "camera",
      destination, error))
      << error;
  std::atomic<bool> keyframe{false};
  PhRtmpPublisher publisher(destination, [&] { keyframe = true; });
  PhCanvasEncoder encoder(smallStream(), publisher);
  publisher.start();
  // The encoder runs from the start: the publisher waits for its tracks.
  play(encoder, 0, 10, &keyframe);
  ASSERT_TRUE(waitFor([&] { return publisher.connected(); }, 5s))
      << publisher.status();
  EXPECT_TRUE(waitFor([&] { return ingest->isReceiving(); }, 2s));
  play(encoder, 10, 90, &keyframe);
  ASSERT_TRUE(waitFor([&] { return ingest->frameCount() >= 30; }, 5s))
      << "frames decoded from RTMP: " << ingest->frameCount();
  const PhVideoFrame frame = ingest->acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, kWidth);
  EXPECT_EQ(frame.height, kHeight);
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8);
  // As decoded, for a texture, and for a camera's log to be read by its codes.
  ingest->setAcceptCompressedVideo(true);
  play(encoder, 100, 20, &keyframe);
  EXPECT_TRUE(waitFor(
      [&] { return phIsYuvFormat(ingest->acquireFrame().format); }, 5s));
  std::vector<float> sound(48000 * 2);
  EXPECT_GT(ingest->readAudio(sound.data(), 48000, 2), 4800);

  publisher.stop();
  EXPECT_TRUE(waitFor([&] { return !ingest->isReceiving(); }, 2s));
  ingest->close();
}

TEST(PhantomStreamingTest, RtspServesRtpThatDecodes) {
  auto server = PhRtspServer::acquire(0);
  ASSERT_NE(server, nullptr);
  std::atomic<bool> keyframe{false};
  auto stream = std::make_shared<PhRtspStream>([&] { keyframe = true; });
  server->publish("show", stream);
  PhCanvasEncoder encoder(smallStream(), *stream);
  // The SDP needs the encoder's tracks, and packets come out only as more goes
  // in: how many that takes is the machine's business.
  int next = 0;
  while (next < 500 &&
         stream->sdp("127.0.0.1", std::chrono::milliseconds(0)).empty())
    play(encoder, next++, 1);

  PhTcpSocket socket;
  ASSERT_TRUE(socket.connect(
      PhEndpoint(*PhIpAddress::fromString("127.0.0.1"), server->port())));
  std::string pending;
  auto request = [&](const std::string &method, const std::string &url,
                     const std::string &extra) -> std::string {
    static int cseq = 0;
    const std::string text = method + " " + url +
                             " RTSP/1.0\r\nCSeq: " + std::to_string(++cseq) +
                             "\r\n" + extra + "\r\n";
    EXPECT_TRUE(socket.sendAll(text.data(), text.size()));
    for (;;) {
      const size_t end = pending.find("\r\n\r\n");
      if (end != std::string::npos) {
        std::string head = pending.substr(0, end + 4);
        size_t length = 0;
        if (const size_t at = head.find("Content-Length: ");
            at != std::string::npos)
          length = std::stoul(head.substr(at + 16));
        while (pending.size() < end + 4 + length) {
          char buf[4096];
          const long n = socket.receive(buf, sizeof(buf));
          if (n <= 0)
            return "";
          pending.append(buf, static_cast<size_t>(n));
        }
        std::string reply = pending.substr(0, end + 4 + length);
        pending.erase(0, end + 4 + length);
        return reply;
      }
      char buf[4096];
      const long n = socket.receive(buf, sizeof(buf));
      if (n <= 0)
        return "";
      pending.append(buf, static_cast<size_t>(n));
    }
  };
  const std::string url =
      "rtsp://127.0.0.1:" + std::to_string(server->port()) + "/show";
  EXPECT_NE(request("OPTIONS", url, "").find("200 OK"), std::string::npos);
  const std::string describe =
      request("DESCRIBE", url, "Accept: application/sdp\r\n");
  ASSERT_NE(describe.find("200 OK"), std::string::npos) << describe;
  EXPECT_NE(describe.find("sprop-parameter-sets="), std::string::npos);
  EXPECT_NE(describe.find("MPEG4-GENERIC/48000/2"), std::string::npos);
  const std::string setup0 =
      request("SETUP", url + "/trackID=0",
              "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n");
  ASSERT_NE(setup0.find("200 OK"), std::string::npos) << setup0;
  const size_t at = setup0.find("Session: ");
  ASSERT_NE(at, std::string::npos);
  const std::string session =
      setup0.substr(at + 9, setup0.find_first_of(";\r", at) - at - 9);
  const std::string setup1 = request(
      "SETUP", url + "/trackID=1",
      "Transport: RTP/AVP/TCP;unicast;interleaved=2-3\r\nSession: " + session +
          "\r\n");
  ASSERT_NE(setup1.find("200 OK"), std::string::npos) << setup1;
  ASSERT_NE(request("PLAY", url, "Session: " + session + "\r\n").find("200 OK"),
            std::string::npos);

  // Keep encoding while reading the interleaved RTP.
  std::thread producer([&] { play(encoder, next, 90, &keyframe); });
  std::map<int, int> packets;
  std::vector<uint8_t> au, fu;
  std::vector<std::vector<uint8_t>> frames;
  const auto deadline = std::chrono::steady_clock::now() + 4s;
  std::vector<uint8_t> buffer(pending.begin(), pending.end());
  while (std::chrono::steady_clock::now() < deadline && frames.size() < 40) {
    while (buffer.size() >= 4 && buffer[0] == '$') {
      const size_t n = (size_t(buffer[2]) << 8) | buffer[3];
      if (buffer.size() < 4 + n)
        break;
      const int channel = buffer[1];
      ++packets[channel];
      if (channel == 0 && n > 12) {
        const uint8_t *rtp = buffer.data() + 4;
        const bool marker = (rtp[1] & 0x80) != 0;
        const uint8_t *payload = rtp + 12;
        const size_t size = n - 12;
        const uint8_t type = payload[0] & 0x1f;
        auto append = [&](const uint8_t *nal, size_t len) {
          au.insert(au.end(), {0, 0, 0, 1});
          au.insert(au.end(), nal, nal + len);
        };
        if (type == 28) {
          if (payload[1] & 0x80)
            fu.assign(1, static_cast<uint8_t>((payload[0] & 0xe0) |
                                              (payload[1] & 0x1f)));
          fu.insert(fu.end(), payload + 2, payload + size);
          if (payload[1] & 0x40)
            append(fu.data(), fu.size());
        } else {
          append(payload, size);
        }
        if (marker) {
          frames.push_back(au);
          au.clear();
        }
      }
      buffer.erase(buffer.begin(), buffer.begin() + 4 + static_cast<long>(n));
    }
    uint8_t chunk[8192];
    const long got = socket.receive(chunk, sizeof(chunk));
    if (got <= 0)
      break;
    buffer.insert(buffer.end(), chunk, chunk + got);
  }
  EXPECT_GE(stream->playing(), 1);
  socket.shutdown();
  producer.join();
  socket.close();
  EXPECT_GE(frames.size(), 30u);
  EXPECT_GT(packets[2], 30) << "audio RTP";
  EXPECT_GT(packets[1] + packets[3], 0) << "RTCP sender reports";

  // The reassembled access units are H.264 a decoder takes from the first.
  PhMediaStreamDecoder decoder;
  PhMediaStreamDecoder::VideoConfig config;
  config.lowLatency = true;
  ASSERT_TRUE(decoder.openVideo(config));
  for (const auto &f : frames)
    ASSERT_EQ(decoder.send(f.data(), f.size(), -1.0), PhMediaStreamResult::Ok)
        << decoder.lastError();
  int decoded = 0;
  for (const auto &image : drainVideo(decoder)) {
    EXPECT_EQ(image->width(), kWidth);
    ++decoded;
  }
  EXPECT_GE(decoded, static_cast<int>(frames.size()) - 2);
  server->unpublish("show", stream.get());
}

// ── Against other implementations (run by hand) ─────────────────────────
// PH_INTEROP_SECONDS (default 10) bounds each.

namespace {
int interopSeconds() {
  const char *v = std::getenv("PH_INTEROP_SECONDS");
  return v ? std::max(1, std::atoi(v)) : 10;
}
} // namespace

// Receives rtmp://127.0.0.1:<PH_RTMP_PORT or 19350>/live/camera, e.g. from
//   ffmpeg -re -f lavfi -i testsrc2=size=640x360:rate=30 -f lavfi -i sine \
//     -c:v libx264 -bf 3 -g 60 -c:a aac -f flv
//     rtmp://127.0.0.1:19350/live/camera
TEST(PhantomStreamingTest, DISABLED_ReceiveRtmp) {
  const char *port = std::getenv("PH_RTMP_PORT");
  auto ingest =
      std::make_shared<PhRtmpIngest>("camera", port ? std::atoi(port) : 19350);
  ASSERT_TRUE(ingest->open());
  std::vector<float> sound(48000 * 2);
  long audioFrames = 0;
  double lastPts = -1.0;
  int backwards = 0;
  int width = 0, height = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(interopSeconds());
  while (std::chrono::steady_clock::now() < deadline) {
    const PhVideoFrame frame = ingest->acquireFrame();
    if (frame.isValid()) {
      if (frame.ptsSec < lastPts)
        ++backwards;
      lastPts = frame.ptsSec;
      width = frame.width;
      height = frame.height;
    }
    audioFrames += ingest->readAudio(sound.data(), 48000, 2);
    std::this_thread::sleep_for(5ms);
  }
  std::printf("RTMP in: %llu pictures %dx%d, last pts %.3f, %d backwards, %ld "
              "audio frames\n",
              static_cast<unsigned long long>(ingest->frameCount()), width,
              height, lastPts, backwards, audioFrames);
  EXPECT_GT(ingest->frameCount(), 0u);
  EXPECT_EQ(backwards, 0);
  ingest->close();
}

// Publishes to PH_RTMP_URL (default rtmp://127.0.0.1:19350/live/camera), e.g.
//   ffmpeg -listen 1 -i rtmp://127.0.0.1:19350/live/camera -c copy out.flv
TEST(PhantomStreamingTest, DISABLED_PublishRtmp) {
  const char *url = std::getenv("PH_RTMP_URL");
  PhRtmpPublisher::Destination destination;
  std::string error;
  ASSERT_TRUE(PhRtmpPublisher::parse(
      url ? url : "rtmp://127.0.0.1:19350/live/camera", "", destination, error))
      << error;
  std::atomic<bool> keyframe{false};
  PhRtmpPublisher publisher(destination, [&] { keyframe = true; });
  PhCanvasEncoder encoder(smallStream(), publisher);
  publisher.start();
  const int frames = interopSeconds() * static_cast<int>(kFps);
  for (int i = 0; i < frames; i += 10) {
    play(encoder, i, 10, &keyframe);
    std::this_thread::sleep_for(
        std::chrono::milliseconds(230)); // about real time
  }
  std::printf("RTMP out: %s\n", publisher.status().c_str());
  EXPECT_TRUE(publisher.connected());
  publisher.stop();
}

// Serves rtsp://127.0.0.1:<PH_RTSP_PORT or 18554>/show, e.g. for
//   ffprobe -rtsp_transport tcp -show_streams rtsp://127.0.0.1:18554/show
TEST(PhantomStreamingTest, DISABLED_ServeRtsp) {
  const char *port = std::getenv("PH_RTSP_PORT");
  auto server = PhRtspServer::acquire(
      port ? static_cast<uint16_t>(std::atoi(port)) : 18554);
  ASSERT_NE(server, nullptr);
  std::atomic<bool> keyframe{false};
  auto stream = std::make_shared<PhRtspStream>([&] { keyframe = true; });
  server->publish("show", stream);
  PhCanvasEncoder encoder(smallStream(), *stream);
  const int frames = interopSeconds() * static_cast<int>(kFps);
  int most = 0;
  for (int i = 0; i < frames; i += 10) {
    play(encoder, i, 10, &keyframe);
    std::this_thread::sleep_for(std::chrono::milliseconds(230));
    most = std::max(most, stream->playing());
  }
  std::printf("RTSP: at most %d players\n", most);
  server->unpublish("show", stream.get());
}