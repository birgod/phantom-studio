#include "core/PhImage.hpp"
#include "media/PhMediaStreamDecoder.hpp"
#include "media/PhMediaStreamEncoder.hpp"

#include <cmath>
#include <cstdlib>
#include <vector>

#include <gtest/gtest.h>

// Round trips through the platform's elementary-stream codecs: frames into
// H.264 packets and back, a sine into AAC and back. Which encoder runs (the
// GPU's, where there is one) depends on the machine; these check what must
// hold whichever it was.
namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr int kFrames = 30;
constexpr double kFps = 30.0;

// A fixed background with a grey square whose level rises with the frame
// index -- only the square changes, as in ordinary video.
std::shared_ptr<PhImage> makeFrame(int index) {
  auto image = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
  const int level = 40 + index * 4;
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      uint8_t *p = image->data() + (static_cast<size_t>(y) * kWidth + x) * 4;
      const bool square =
          std::abs(x - kWidth / 2) < 32 && std::abs(y - kHeight / 2) < 32;
      p[0] = static_cast<uint8_t>(square ? level : 60 + y / 4);
      p[1] = static_cast<uint8_t>(square ? level : 90);
      p[2] = static_cast<uint8_t>(square ? level : 60 + x / 4);
      p[3] = 255;
    }
  }
  return image;
}

bool hasNal(const PhMediaPacket &packet, int type) {
  const auto &d = packet.data;
  for (size_t i = 0; i + 4 < d.size(); ++i)
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 &&
        (d[i + 3] & 0x1f) == type)
      return true;
  return false;
}

void drain(PhMediaStreamEncoder &encoder, std::vector<PhMediaPacket> &out) {
  for (;;) {
    PhMediaPacket packet;
    const PhMediaStreamResult r = encoder.receive(packet);
    if (r != PhMediaStreamResult::Ok) {
      ASSERT_NE(r, PhMediaStreamResult::Error) << encoder.lastError();
      return;
    }
    out.push_back(std::move(packet));
  }
}

void finish(PhMediaStreamEncoder &encoder, std::vector<PhMediaPacket> &out) {
  ASSERT_TRUE(encoder.flush()) << encoder.lastError();
  for (int guard = 0; guard < 100000; ++guard) {
    PhMediaPacket packet;
    const PhMediaStreamResult r = encoder.receive(packet);
    if (r == PhMediaStreamResult::End)
      return;
    ASSERT_NE(r, PhMediaStreamResult::Error) << encoder.lastError();
    if (r == PhMediaStreamResult::Ok)
      out.push_back(std::move(packet));
  }
  FAIL() << "the encoder never reached the end of its stream";
}

struct Encoded {
  std::vector<PhMediaPacket> packets;
  PhMediaStreamInfo info;
};

// GTest assertions need a void function; the result comes out through `out`.
void encodeVideo(Encoded &out, bool &skipped) {
  PhMediaStreamEncoder encoder;
  PhMediaStreamEncoder::VideoConfig config;
  config.width = kWidth;
  config.height = kHeight;
  config.frameRate = kFps;
  config.bitrate = 1000000;
  config.profile = PhMediaVideoProfile::H264ConstrainedBaseline;
  config.gopSize = 10;
  config.lowLatency = true;
  skipped = !encoder.openVideo(config);
  if (skipped)
    return;
  for (int i = 0; i < kFrames; ++i) {
    if (i == 15)
      encoder.requestKeyframe();
    ASSERT_EQ(encoder.sendVideo(*makeFrame(i), i / kFps),
              PhMediaStreamResult::Ok)
        << encoder.lastError();
    drain(encoder, out.packets);
  }
  finish(encoder, out.packets);
  out.info = encoder.info();
}

} // namespace

TEST(PhMediaStreamTest, EncodesPacketsAReceiverCanJoin) {
  Encoded encoded;
  bool skipped = false;
  encodeVideo(encoded, skipped);
  if (skipped)
    GTEST_SKIP() << "no H.264 stream encoder on this platform";

  ASSERT_EQ(encoded.packets.size(), static_cast<size_t>(kFrames));
  EXPECT_TRUE(encoded.packets[0].keyframe);
  bool forced = false;
  for (const PhMediaPacket &packet : encoded.packets) {
    EXPECT_EQ(packet.timescale, 90000);
    if (packet.keyframe)
      EXPECT_TRUE(hasNal(packet, 7)) << "a keyframe without its SPS";
    if (packet.pts == 15 * 3000)
      forced = packet.keyframe;
  }
  EXPECT_TRUE(forced) << "the requested keyframe";
  EXPECT_EQ(encoded.info.codecName, "h264");
  ASSERT_GT(encoded.info.extraData.size(), 8u);
  EXPECT_EQ(encoded.info.extraData[0], 1) << "avcC";
}

TEST(PhMediaStreamTest, DecodesWhatItEncoded) {
  Encoded encoded;
  bool skipped = false;
  encodeVideo(encoded, skipped);
  if (skipped)
    GTEST_SKIP() << "no H.264 stream encoder on this platform";

  PhMediaStreamDecoder decoder;
  PhMediaStreamDecoder::VideoConfig config;
  config.lowLatency = true;
  config.rgba = true;
  ASSERT_TRUE(decoder.openVideo(config)) << decoder.lastError();
  int frames = 0;
  auto take = [&] {
    for (;;) {
      std::shared_ptr<PhImage> image;
      double pts = 0.0;
      const PhMediaStreamResult r = decoder.receiveVideo(image, &pts);
      if (r != PhMediaStreamResult::Ok)
        return r;
      EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
      EXPECT_EQ(image->width(), kWidth);
      EXPECT_EQ(image->height(), kHeight);
      const int index = static_cast<int>(std::lround(pts * kFps));
      const uint8_t *centre =
          image->data() +
          (static_cast<size_t>(kHeight / 2) * kWidth + kWidth / 2) * 4;
      EXPECT_NEAR(centre[1], 40 + index * 4, 40) << "frame " << index;
      ++frames;
    }
  };
  for (const PhMediaPacket &packet : encoded.packets) {
    ASSERT_EQ(decoder.send(packet), PhMediaStreamResult::Ok)
        << decoder.lastError();
    ASSERT_EQ(take(), PhMediaStreamResult::Again) << decoder.lastError();
  }
  ASSERT_EQ(decoder.drain(), PhMediaStreamResult::Ok);
  EXPECT_EQ(take(), PhMediaStreamResult::End);
  EXPECT_EQ(frames, kFrames);
  EXPECT_EQ(decoder.info().width, kWidth);
}

TEST(PhMediaStreamTest, AJoiningDecoderWaitsForAKeyframe) {
  Encoded encoded;
  bool skipped = false;
  encodeVideo(encoded, skipped);
  if (skipped)
    GTEST_SKIP() << "no H.264 stream encoder on this platform";

  PhMediaStreamDecoder decoder;
  PhMediaStreamDecoder::VideoConfig config;
  config.lowLatency = true;
  ASSERT_TRUE(decoder.openVideo(config)) << decoder.lastError();
  double first = -1.0;
  int frames = 0;
  auto take = [&] {
    std::shared_ptr<PhImage> image;
    double pts = 0.0;
    while (decoder.receiveVideo(image, &pts) == PhMediaStreamResult::Ok) {
      EXPECT_EQ(image->format(), PhPixelFormat::NV12);
      if (first < 0.0)
        first = pts;
      ++frames;
    }
  };
  for (size_t i = 1; i < encoded.packets.size(); ++i) {
    ASSERT_EQ(decoder.send(encoded.packets[i]), PhMediaStreamResult::Ok)
        << decoder.lastError();
    take();
  }
  // A decoder's pictures can come after the packets that made them.
  ASSERT_EQ(decoder.drain(), PhMediaStreamResult::Ok);
  take();
  // From the keyframe at frame 10 on.
  EXPECT_EQ(frames, kFrames - 10);
  EXPECT_GE(first, 10.0 / kFps - 1e-3) << "decoding began before a keyframe";
}

TEST(PhMediaStreamTest, AacRoundTrip) {
  constexpr int rate = 48000;
  constexpr int channels = 2;
  PhMediaStreamEncoder encoder;
  PhMediaStreamEncoder::AudioConfig config;
  config.sampleRate = rate;
  config.channels = channels;
  if (!encoder.openAudio(config))
    GTEST_SKIP() << "no AAC stream encoder: " << encoder.lastError();

  std::vector<PhMediaPacket> packets;
  std::vector<float> chunk(480 * channels);
  int64_t written = 0;
  for (int block = 0; block < 100; ++block) {
    for (int i = 0; i < 480; ++i)
      chunk[i * channels] = chunk[i * channels + 1] =
          static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979 * 440.0 *
                                            double(written + i) / rate));
    ASSERT_EQ(encoder.sendAudio(chunk.data(), 480, block == 0 ? 0.0 : -1.0),
              PhMediaStreamResult::Ok)
        << encoder.lastError();
    written += 480;
    drain(encoder, packets);
  }
  finish(encoder, packets);
  const PhMediaStreamInfo info = encoder.info();
  ASSERT_GE(info.extraData.size(), 2u) << "AudioSpecificConfig";

  PhMediaStreamDecoder decoder;
  PhMediaStreamDecoder::AudioConfig audio;
  audio.extraData = info.extraData;
  ASSERT_TRUE(decoder.openAudio(audio)) << decoder.lastError();
  int64_t decoded = 0;
  double energy = 0.0;
  std::vector<float> out(4096 * channels);
  auto take = [&] {
    int frames = 0;
    while (decoder.receiveAudio(out.data(), 4096, frames) ==
           PhMediaStreamResult::Ok) {
      for (int i = 0; i < frames * channels; ++i)
        energy += double(out[i]) * out[i];
      decoded += frames;
    }
  };
  for (const PhMediaPacket &packet : packets) {
    ASSERT_EQ(decoder.send(packet), PhMediaStreamResult::Ok)
        << decoder.lastError();
    take();
  }
  decoder.drain();
  take();
  EXPECT_NEAR(double(decoded), double(written), 4096.0);
  ASSERT_GT(decoded, 0);
  const double rms = std::sqrt(energy / (double(decoded) * channels));
  EXPECT_GT(rms, 0.2);
  EXPECT_LT(rms, 0.5);
  EXPECT_EQ(decoder.info().channels, channels);
}
