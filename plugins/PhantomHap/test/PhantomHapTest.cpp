#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <media/PhMediaDecoder.hpp>
#include "PhHapCodec.hpp"
#include "PhHapFormat.hpp"

#include <cstdlib>
#include <vector>

#include <gtest/gtest.h>
#include <hap.h>

namespace {

PhVideoDecodeOptions acceptingOptions() {
  PhVideoDecodeOptions options{};
  options.acceptCompressedVideo = true;
  return options;
}

PhVideoStreamInfo streamInfo(uint32_t codecTag, const char *codecName) {
  PhVideoStreamInfo stream{};
  stream.width = 64;
  stream.height = 32;
  stream.codecTag = codecTag;
  stream.codecName = codecName;
  return stream;
}

// A one-texture HAP frame built by the reference encoder from `blocks`.
std::vector<unsigned char> encodeFrame(unsigned int textureFormat,
                                       const std::vector<unsigned char> &blocks,
                                       unsigned int chunkCount = 1) {
  unsigned long length = static_cast<unsigned long>(blocks.size());
  unsigned int format = textureFormat;
  unsigned int compressor = HapCompressorSnappy;
  unsigned int chunks = chunkCount;

  const unsigned long maxSize =
      HapMaxEncodedLength(1, &length, &format, &chunks);
  std::vector<unsigned char> out(maxSize);

  const void *input = blocks.data();
  unsigned long used = 0;
  const unsigned int result =
      HapEncode(1, &input, &length, &format, &compressor, &chunks, out.data(),
                maxSize, &used);
  EXPECT_EQ(result, (unsigned int)HapResult_No_Error);
  out.resize(used);
  return out;
}

// A two-texture Hap Q Alpha frame: scaled YCoCg plus a BC4 alpha plane.
std::vector<unsigned char>
encodeAlphaFrame(const std::vector<unsigned char> &color,
                 const std::vector<unsigned char> &alpha) {
  unsigned long lengths[2] = {static_cast<unsigned long>(color.size()),
                              static_cast<unsigned long>(alpha.size())};
  unsigned int formats[2] = {HapTextureFormat_YCoCg_DXT5,
                             HapTextureFormat_A_RGTC1};
  unsigned int compressors[2] = {HapCompressorSnappy, HapCompressorSnappy};
  unsigned int chunks[2] = {1, 1};

  const unsigned long maxSize =
      HapMaxEncodedLength(2, lengths, formats, chunks);
  std::vector<unsigned char> out(maxSize);

  const void *inputs[2] = {color.data(), alpha.data()};
  unsigned long used = 0;
  const unsigned int result =
      HapEncode(2, inputs, lengths, formats, compressors, chunks, out.data(),
                maxSize, &used);
  EXPECT_EQ(result, (unsigned int)HapResult_No_Error);
  out.resize(used);
  return out;
}

// 4x4-block payload for a 64x32 image at `blockBytes` per block, filled with a
// recognisable ramp so a mis-sized copy shows up as a mismatch.
std::vector<unsigned char> blockPayload(size_t blockBytes) {
  std::vector<unsigned char> blocks((64 / 4) * (32 / 4) * blockBytes);
  for (size_t i = 0; i < blocks.size(); ++i)
    blocks[i] = static_cast<unsigned char>(i * 7 + 1);
  return blocks;
}

PhEncodedVideoPacket packetOf(const std::vector<unsigned char> &encoded) {
  PhEncodedVideoPacket packet{};
  packet.data = encoded.data();
  packet.size = static_cast<int>(encoded.size());
  packet.keyframe = true;
  return packet;
}

// Decode one frame through the codec, leaving the frame for the caller to
// inspect. The frame owns its pixels, so nothing has to be released.
class HapDecodeFixture : public ::testing::Test {
protected:
  bool decode(unsigned int textureFormat, size_t blockBytes,
              unsigned int chunkCount = 1) {
    _blocks = blockPayload(blockBytes);
    _encoded = encodeFrame(textureFormat, _blocks, chunkCount);

    _session = _codec.open(streamInfo(0, "hap"), acceptingOptions());
    if (!_session)
      return false;

    PhEncodedVideoPacket packet = packetOf(_encoded);
    packet.ptsSec = 0.5;
    return _session->decode(packet, _frame);
  }

  PhHapCodec _codec;
  std::unique_ptr<PhVideoDecodeSession> _session;
  PhVideoFrame _frame;
  std::vector<unsigned char> _blocks;
  std::vector<unsigned char> _encoded;
};

} // namespace

TEST(PhantomHapCodec, OpensExternalMovThroughTheCodecRegistry) {
  const char *path = std::getenv("PH_HAP_TEST_FILE");
  if (!path || !*path)
    GTEST_SKIP() << "PH_HAP_TEST_FILE is not set";

  // Use the production path: PhHapCodec is reflected, so PhVideoCodecs()
  // discovers it and PhEngine's private media backend decodes through it.
  PhMediaDecoder decoder;
  decoder.setAcceptCompressedVideo(true);
  ASSERT_TRUE(decoder.open(path, true, false)) << decoder.lastError();
  // Which backend demuxes is the platform's business -- what matters is that
  // the packets reach this codec whichever one it is.
  EXPECT_FALSE(decoder.info().backendName.empty());
  EXPECT_TRUE(decoder.info().hasVideo);
  EXPECT_GT(decoder.info().width, 0);
  EXPECT_GT(decoder.info().height, 0);

  const std::shared_ptr<PhImage> frame = decoder.readVideoFrame();
  ASSERT_NE(frame, nullptr);
  EXPECT_EQ(frame->format(), PhPixelFormat::BC1_RGB);
}

TEST(PhantomHapCodec, OpensExternalMovWithoutCompressedOptIn) {
  const char *path = std::getenv("PH_HAP_TEST_FILE");
  if (!path || !*path)
    GTEST_SKIP() << "PH_HAP_TEST_FILE is not set";

  // Match Editor's playback preview: it asks for regular pixels and does not
  // opt into GPU blocks. PhMediaDecoder accepts the codec's blocks internally
  // and expands them before returning the frame.
  PhMediaDecoder decoder;
  ASSERT_TRUE(decoder.open(path, true, false)) << decoder.lastError();

  const std::shared_ptr<PhImage> frame = decoder.readVideoFrame();
  ASSERT_NE(frame, nullptr);
  EXPECT_EQ(frame->format(), PhPixelFormat::RGBA8);
}

TEST(PhantomHapCodec, IsDiscoveredByReflection) {
  bool found = false;
  for (const auto &codec : PhVideoCodecs().all())
    found = found || std::string(codec->name()) == "HAP";
  EXPECT_TRUE(found);
}

TEST(PhantomHapFormat, MapsTheSupportedTextureFormats) {
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGB_DXT1),
            PhPixelFormat::BC1_RGB);
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGBA_DXT5),
            PhPixelFormat::BC3_RGBA);
  // Hap Q is BC3 bytes but not BC3 colour; a distinct format is what carries
  // that difference to the shader that undoes it.
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_YCoCg_DXT5),
            PhPixelFormat::BC3_YCoCg);
  // Hap Q Alpha's second texture: alpha alone, in BC4.
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_A_RGTC1),
            PhPixelFormat::BC4_R);
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGBA_BPTC_UNORM),
            PhPixelFormat::Unknown);
}

TEST(PhantomHapCodec, ClaimsSupportedVariantsOnly) {
  const PhVideoDecodeOptions options = acceptingOptions();
  const PhHapCodec codec;

  EXPECT_TRUE(codec.canDecode(streamInfo(PhHapTagHap1, "hap"), options));
  EXPECT_TRUE(codec.canDecode(streamInfo(PhHapTagHapY, "hap"), options));
  EXPECT_TRUE(codec.canDecode(streamInfo(PhHapTagHapM, "hap"), options));

  // Hap R is BC7 and still unhandled; declining leaves the stream to whatever
  // the backend can do rather than half-decoding it.
  EXPECT_FALSE(
      codec.canDecode(streamInfo(0x37706148 /* 'Hap7' */, "hap"), options));

  EXPECT_FALSE(codec.canDecode(streamInfo(0, "h264"), options));
}

TEST(PhantomHapCodec, DeclinesWhenTheCallerWantsPixels) {
  const PhHapCodec codec;
  const auto stream = streamInfo(PhHapTagHap1, "hap");

  // Without the opt-in the caller has been promised preferredFormat, and blocks
  // are not that.
  PhVideoDecodeOptions options{};
  options.preferredFormat = PhPixelFormat::RGBA8;
  EXPECT_FALSE(codec.canDecode(stream, options));

  // Naming a compressed format says the same thing as the flag.
  options.preferredFormat = PhPixelFormat::BC1_RGB;
  EXPECT_TRUE(codec.canDecode(stream, options));
}

TEST_F(HapDecodeFixture, DecodesHapToBC1Blocks) {
  ASSERT_TRUE(decode(HapTextureFormat_RGB_DXT1, 8));

  EXPECT_EQ(_frame.format, PhPixelFormat::BC1_RGB);
  EXPECT_EQ(_frame.width, 64);
  EXPECT_EQ(_frame.height, 32);
  EXPECT_EQ(_frame.planeCount, 1);
  EXPECT_DOUBLE_EQ(_frame.ptsSec, 0.5);
  // One row of 4x4 blocks: 16 blocks of 8 bytes.
  EXPECT_EQ(_frame.planeStride[0], 16 * 8);
  ASSERT_EQ(static_cast<size_t>(_frame.dataSize), _blocks.size());
  EXPECT_EQ(memcmp(_frame.planeData[0], _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesHapAlphaToBC3Blocks) {
  ASSERT_TRUE(decode(HapTextureFormat_RGBA_DXT5, 16));

  EXPECT_EQ(_frame.format, PhPixelFormat::BC3_RGBA);
  EXPECT_EQ(_frame.planeStride[0], 16 * 16);
  ASSERT_EQ(static_cast<size_t>(_frame.dataSize), _blocks.size());
  EXPECT_EQ(memcmp(_frame.planeData[0], _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesHapQAsYCoCg) {
  ASSERT_TRUE(decode(HapTextureFormat_YCoCg_DXT5, 16));

  EXPECT_EQ(_frame.format, PhPixelFormat::BC3_YCoCg);
  ASSERT_EQ(static_cast<size_t>(_frame.dataSize), _blocks.size());
  EXPECT_EQ(memcmp(_frame.planeData[0], _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesChunkedFramesAcrossThreads) {
  // Chunked frames are the reason HAP asks for a work callback at all; the
  // result must not depend on how the chunks were spread.
  ASSERT_TRUE(decode(HapTextureFormat_RGBA_DXT5, 16, /*chunkCount*/ 4));

  ASSERT_EQ(static_cast<size_t>(_frame.dataSize), _blocks.size());
  EXPECT_EQ(memcmp(_frame.planeData[0], _blocks.data(), _blocks.size()), 0);
}

TEST(PhantomHapCodec, DecodesHapQAlphaAsTwoPlanes) {
  // Hap Q Alpha is the one frame shape carrying two textures. BC3's alpha
  // channel already holds luma, so the alpha has to arrive as its own plane --
  // and both have to survive the trip.
  const auto color = blockPayload(16);
  std::vector<unsigned char> alpha((64 / 4) * (32 / 4) * 8);
  for (size_t i = 0; i < alpha.size(); ++i)
    alpha[i] = static_cast<unsigned char>(255 - i * 3);
  const auto encoded = encodeAlphaFrame(color, alpha);

  const PhHapCodec codec;
  auto session =
      codec.open(streamInfo(PhHapTagHapM, "hap"), acceptingOptions());
  ASSERT_NE(session, nullptr);

  PhVideoFrame frame;
  ASSERT_TRUE(session->decode(packetOf(encoded), frame));

  EXPECT_EQ(frame.format, PhPixelFormat::BC3_YCoCg_BC4_A);
  ASSERT_EQ(frame.planeCount, 2);
  EXPECT_EQ(frame.planeStride[0], 16 * 16);
  EXPECT_EQ(frame.planeStride[1], 16 * 8);
  // Back to back in one buffer, which is how the frame carries both.
  EXPECT_EQ(frame.planeOffset[0], 0);
  EXPECT_EQ(frame.planeOffset[1], static_cast<int>(color.size()));

  EXPECT_EQ(memcmp(frame.planeData[0], color.data(), color.size()), 0);
  EXPECT_EQ(memcmp(frame.planeData[1], alpha.data(), alpha.size()), 0);
}

TEST(PhantomHapCodec, ReusesFrameBuffersAcrossDecodes) {
  const auto blocks = blockPayload(8);
  const auto encoded = encodeFrame(HapTextureFormat_RGB_DXT1, blocks);

  const PhHapCodec codec;
  auto session =
      codec.open(streamInfo(PhHapTagHap1, "hap"), acceptingOptions());
  ASSERT_NE(session, nullptr);

  const uint8_t *first = nullptr;
  for (int i = 0; i < 8; ++i) {
    PhVideoFrame frame;
    ASSERT_TRUE(session->decode(packetOf(encoded), frame));
    EXPECT_EQ(memcmp(frame.planeData[0], blocks.data(), blocks.size()), 0);
    // Dropping the frame is what returns its buffer, so the next decode gets
    // the same allocation back rather than asking for another.
    if (i == 0)
      first = frame.planeData[0];
    else
      EXPECT_EQ(frame.planeData[0], first);
  }
}

TEST(PhantomHapCodec, FramesOutliveTheSessionThatDecodedThem) {
  // Closing a decoder must not strand a frame that is still being uploaded,
  // so the buffer pool is shared with the frames rather than owned by the
  // session.
  const auto blocks = blockPayload(8);
  const auto encoded = encodeFrame(HapTextureFormat_RGB_DXT1, blocks);

  const PhHapCodec codec;
  PhVideoFrame frame;
  {
    auto session =
        codec.open(streamInfo(PhHapTagHap1, "hap"), acceptingOptions());
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->decode(packetOf(encoded), frame));
  }
  EXPECT_EQ(memcmp(frame.planeData[0], blocks.data(), blocks.size()), 0);
}
