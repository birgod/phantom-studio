#include <core/PhImage.hpp>
#include <media/PhMediaStreamDecoder.hpp>
#include <media/PhMediaStreamEncoder.hpp>
#include <network/PhHttpClient.hpp>
#include "PhWebRtcBroadcast.hpp"
#include "PhWebRtcIngest.hpp"
#include "PhWebRtcOpus.hpp"
#include "PhWebRtcPeer.hpp"
#include "PhWebRtcServer.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Loopback sessions on this machine: a libdatachannel client on the other end
// of real WHEP and WHIP requests, so the HTTP routes, the negotiation, the
// packetization and the codecs are all the ones a browser meets.
namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;

using namespace std::chrono_literals;

// Offer once ICE gathering is done, as the WHIP/WHEP clients here do.
std::string gatheredOffer(rtc::PeerConnection &pc) {
  std::promise<void> gathered;
  auto done = gathered.get_future();
  std::once_flag once;
  pc.onGatheringStateChange([&](rtc::PeerConnection::GatheringState state) {
    if (state == rtc::PeerConnection::GatheringState::Complete)
      std::call_once(once, [&] { gathered.set_value(); });
  });
  pc.setLocalDescription(rtc::Description::Type::Offer);
  done.wait_for(5s);
  pc.onGatheringStateChange(nullptr);
  return std::string(*pc.localDescription());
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

std::vector<uint8_t> grey(int level) {
  std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = pixels[i + 1] = pixels[i + 2] = static_cast<uint8_t>(level);
    pixels[i + 3] = 255;
  }
  return pixels;
}

class PhantomWebRTCTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() { phWebRtcInitLogging(); }
};

} // namespace

TEST_F(PhantomWebRTCTest, ABrowserWatchesOverWhep) {
  auto server = PhWebRtcServer::acquire(0);
  ASSERT_NE(server, nullptr);
  PhWebRtcBroadcast::Settings settings;
  settings.width = kWidth;
  settings.height = kHeight;
  settings.bitrate = 1000000;
  auto broadcast = std::make_shared<PhWebRtcBroadcast>(settings);
  server->publish(PhWebRtcServer::Kind::Whep, "show", broadcast);

  // The viewer: receive-only H.264 and Opus, as a browser's WHEP player offers.
  auto pc = std::make_shared<rtc::PeerConnection>(rtc::Configuration{});
  rtc::Description::Video video("video", rtc::Description::Direction::RecvOnly);
  video.addH264Codec(102);
  rtc::Description::Audio audio("audio", rtc::Description::Direction::RecvOnly);
  audio.addOpusCodec(111);
  auto videoTrack = pc->addTrack(video);
  auto audioTrack = pc->addTrack(audio);

  auto videoChain = std::make_shared<rtc::H264RtpDepacketizer>(
      rtc::NalUnit::Separator::LongStartSequence);
  videoChain->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
  videoTrack->setMediaHandler(videoChain);
  auto audioChain = std::make_shared<rtc::OpusRtpDepacketizer>();
  audioChain->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
  audioTrack->setMediaHandler(audioChain);

  std::mutex mutex;
  std::vector<rtc::binary> frames;
  std::atomic<int> audioPackets{0};
  videoTrack->onFrame([&](rtc::binary data, rtc::FrameInfo) {
    std::lock_guard lock(mutex);
    frames.push_back(std::move(data));
  });
  audioTrack->onFrame([&](rtc::binary, rtc::FrameInfo) { ++audioPackets; });

  const std::string offer = gatheredOffer(*pc);
  PhHttpClient http("http://127.0.0.1:" + std::to_string(server->port()));
  const auto page = http.get("/whep/show");
  EXPECT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("RTCPeerConnection"), std::string::npos);
  EXPECT_EQ(http.post("/whep/nobody", offer, "application/sdp").status, 404);
  const auto reply = http.post("/whep/show", offer, "application/sdp");
  ASSERT_EQ(reply.status, 201) << reply.body;
  const std::string session = reply.header("Location");
  EXPECT_EQ(session.rfind("/whep/show/", 0), 0u) << session;
  pc->setRemoteDescription(
      rtc::Description(reply.body, rtc::Description::Type::Answer));

  ASSERT_TRUE(waitFor(
      [&] { return videoTrack->isOpen() && audioTrack->isOpen(); }, 10s))
      << "the tracks never opened";
  EXPECT_EQ(broadcast->viewerCount(), 1);

  // Two seconds of a picture and a tone, at the pace a scene would send them.
  std::vector<float> tone(480 * 2);
  for (int i = 0; i < 60; ++i) {
    const auto pixels = grey(40 + i * 3);
    broadcast->sendVideo(pixels.data(), kWidth * 4);
    for (int block = 0; block < 3; ++block) {
      for (int s = 0; s < 480; ++s)
        tone[s * 2] = tone[s * 2 + 1] =
            0.3f *
            static_cast<float>(std::sin(2 * 3.14159265 * 440 * s / 44100.0));
      broadcast->sendAudio(tone.data(), 480, 2, 44100);
    }
    std::this_thread::sleep_for(33ms);
  }
  ASSERT_TRUE(waitFor(
      [&] {
        std::lock_guard lock(mutex);
        return frames.size() >= 30;
      },
      5s))
      << "video frames received: " << frames.size();
  EXPECT_GT(audioPackets.load(), 20);

  // What arrived is H.264 a decoder takes, from the first frame on: the
  // viewer was held back until an IDR.
  PhMediaStreamDecoder decoder;
  PhMediaStreamDecoder::VideoConfig config;
  config.lowLatency = true;
  ASSERT_TRUE(decoder.openVideo(config)) << decoder.lastError();
  size_t sent = 0;
  {
    std::lock_guard lock(mutex);
    for (const auto &frame : frames)
      ASSERT_EQ(decoder.send(reinterpret_cast<const uint8_t *>(frame.data()),
                             frame.size(), -1.0),
                PhMediaStreamResult::Ok)
          << decoder.lastError();
    sent = frames.size();
  }
  int decoded = 0;
  for (const auto &image : drainVideo(decoder)) {
    EXPECT_EQ(image->width(), kWidth);
    EXPECT_EQ(image->height(), kHeight);
    ++decoded;
  }
  EXPECT_GE(decoded, static_cast<int>(sent) - 2);

  EXPECT_EQ(http.del(session).status, 200);
  EXPECT_TRUE(waitFor([&] { return broadcast->viewerCount() == 0; }, 2s));
  pc->close();
  server->unpublish(PhWebRtcServer::Kind::Whep, "show", broadcast.get());
  broadcast->close();
}

TEST_F(PhantomWebRTCTest, OBSPublishesOverWhip) {
  auto ingest =
      std::make_shared<PhWebRtcIngest>("camera", 0, PhWebRtcIceSettings{});
  ASSERT_TRUE(ingest->open());

  // The publisher: send-only H.264 and Opus, as OBS's WHIP output offers.
  auto pc = std::make_shared<rtc::PeerConnection>(rtc::Configuration{});
  const uint32_t videoSsrc = 42, audioSsrc = 43;
  rtc::Description::Video video("video", rtc::Description::Direction::SendOnly);
  video.addH264Codec(102);
  video.addSSRC(videoSsrc, "obs", "obs", "video");
  rtc::Description::Audio audio("audio", rtc::Description::Direction::SendOnly);
  audio.addOpusCodec(111);
  audio.addSSRC(audioSsrc, "obs", "obs", "audio");
  auto videoTrack = pc->addTrack(video);
  auto audioTrack = pc->addTrack(audio);
  auto videoConfig = std::make_shared<rtc::RtpPacketizationConfig>(
      videoSsrc, "obs", 102, rtc::H264RtpPacketizer::ClockRate);
  auto videoChain = std::make_shared<rtc::H264RtpPacketizer>(
      rtc::NalUnit::Separator::StartSequence, videoConfig);
  videoChain->addToChain(std::make_shared<rtc::RtcpSrReporter>(videoConfig));
  std::atomic<int> plis{0};
  videoChain->addToChain(std::make_shared<rtc::PliHandler>([&] { ++plis; }));
  videoTrack->setMediaHandler(videoChain);
  auto audioConfig = std::make_shared<rtc::RtpPacketizationConfig>(
      audioSsrc, "obs", 111, rtc::OpusRtpPacketizer::DefaultClockRate);
  audioTrack->setMediaHandler(
      std::make_shared<rtc::OpusRtpPacketizer>(audioConfig));

  const std::string offer = gatheredOffer(*pc);
  PhHttpClient http("http://127.0.0.1:" + std::to_string(ingest->port()));
  const auto reply = http.post("/whip/camera", offer, "application/sdp");
  ASSERT_EQ(reply.status, 201) << reply.body;
  pc->setRemoteDescription(
      rtc::Description(reply.body, rtc::Description::Type::Answer));
  ASSERT_TRUE(waitFor(
      [&] { return videoTrack->isOpen() && audioTrack->isOpen(); }, 10s));
  EXPECT_TRUE(waitFor([&] { return ingest->isReceiving(); }, 2s));

  PhMediaStreamEncoder encoder;
  PhMediaStreamEncoder::VideoConfig config;
  config.width = kWidth;
  config.height = kHeight;
  config.profile = PhMediaVideoProfile::H264ConstrainedBaseline;
  config.lowLatency = true;
  config.gopSize = 30;
  ASSERT_TRUE(encoder.openVideo(config)) << encoder.lastError();
  PhWebRtcOpusEncoder opus;
  ASSERT_TRUE(opus.open(2, 64000));
  std::vector<float> tone(960 * 2, 0.25f);

  for (int i = 0; i < 60; ++i) {
    PhImage image(kWidth, kHeight, PhPixelFormat::RGBA8);
    const auto pixels = grey(60 + i * 2);
    std::copy(pixels.begin(), pixels.end(), image.data());
    ASSERT_EQ(encoder.sendVideo(image, i / 30.0), PhMediaStreamResult::Ok)
        << encoder.lastError();
    PhMediaPacket packet;
    while (encoder.receive(packet) == PhMediaStreamResult::Ok)
      videoTrack->sendFrame(
          reinterpret_cast<const std::byte *>(packet.data.data()),
          packet.data.size(),
          rtc::FrameInfo{std::chrono::duration<double>(packet.ptsSec())});
    opus.push(
        tone.data(), 960,
        [&](const uint8_t *data, size_t size, int64_t sample) {
          audioTrack->sendFrame(
              reinterpret_cast<const std::byte *>(data), size,
              rtc::FrameInfo{std::chrono::duration<double>(sample / 48000.0)});
        });
    std::this_thread::sleep_for(33ms);
  }
  ASSERT_TRUE(waitFor([&] { return ingest->frameCount() >= 20; }, 5s))
      << "frames published: " << ingest->frameCount();
  const PhVideoFrame frame = ingest->acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, kWidth);
  EXPECT_EQ(frame.height, kHeight);
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8);
  std::vector<float> sound(48000 * 2);
  EXPECT_GT(ingest->readAudio(sound.data(), 48000, 2), 960 * 10);

  pc->close();
  ingest->close();
}
