#include "PhHapDecoder.hpp"
#include "PhHapFormat.hpp"
#include <avbridge.h>
#include <gtest/gtest.h>
#include <hap.h>
#include <vector>

namespace {

avb_decode_options acceptingOptions() {
  avb_decode_options options = avb_decode_options_default();
  options.accept_compressed_video = 1;
  return options;
}

avb_video_stream_info streamInfo(uint32_t codecTag, const char *codecName) {
  avb_video_stream_info stream{};
  stream.width = 64;
  stream.height = 32;
  stream.codec_tag = codecTag;
  stream.codec_name = codecName;
  return stream;
}

// A one-texture HAP frame built by the reference encoder from `blocks`.
std::vector<unsigned char> encodeFrame(unsigned int textureFormat,
                                       const std::vector<unsigned char> &blocks,
                                       unsigned int chunkCount = 1) {
  unsigned long length = blocks.size();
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
  unsigned long lengths[2] = {color.size(), alpha.size()};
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

// Decode one frame through the plugin, leaving the frame for the caller to
// inspect and release.
class HapDecodeFixture : public ::testing::Test {
protected:
  void TearDown() override {
    if (_context) {
      if (_frame.native_owner)
        phHapDecoderPlugin()->release_frame(_context, &_frame);
      phHapDecoderPlugin()->close(_context);
    }
  }

  avb_result decode(unsigned int textureFormat, size_t blockBytes,
                    unsigned int chunkCount = 1) {
    _blocks = blockPayload(blockBytes);
    _encoded = encodeFrame(textureFormat, _blocks, chunkCount);

    const avb_decode_options options = acceptingOptions();
    const avb_video_stream_info stream = streamInfo(0, "hap");
    if (phHapDecoderPlugin()->open(&_context, &stream, &options) != AVB_OK)
      return AVB_ERROR_OPEN_FAILED;

    avb_encoded_packet packet{};
    packet.data = _encoded.data();
    packet.size = static_cast<int>(_encoded.size());
    packet.pts_sec = 0.5;
    packet.keyframe = 1;
    return phHapDecoderPlugin()->decode_packet(_context, &packet, &_frame);
  }

  void *_context = nullptr;
  avb_video_frame _frame{};
  std::vector<unsigned char> _blocks;
  std::vector<unsigned char> _encoded;
};

} // namespace

TEST(PhantomHapFormat, MapsTheSupportedTextureFormats) {
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGB_DXT1),
            AVB_PIXEL_FORMAT_BC1_RGBA);
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGBA_DXT5),
            AVB_PIXEL_FORMAT_BC3_RGBA);
  // Hap Q is BC3 bytes but not BC3 colour; a distinct format is what carries
  // that difference to the shader that undoes it.
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_YCoCg_DXT5),
            AVB_PIXEL_FORMAT_BC3_YCOCG);
  // Hap Q Alpha's second texture: alpha alone, in BC4.
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_A_RGTC1),
            AVB_PIXEL_FORMAT_BC4_R);
  EXPECT_EQ(phHapTextureFormatToPixelFormat(HapTextureFormat_RGBA_BPTC_UNORM),
            AVB_PIXEL_FORMAT_UNKNOWN);
}

TEST(PhantomHapDecoder, ClaimsSupportedVariantsOnly) {
  const avb_decode_options options = acceptingOptions();
  const auto *plugin = phHapDecoderPlugin();

  const auto hap1 = streamInfo(PhHapTagHap1, "hap");
  const auto hapY = streamInfo(PhHapTagHapY, "hap");
  EXPECT_EQ(plugin->can_decode(&hap1, &options), 1);
  EXPECT_EQ(plugin->can_decode(&hapY, &options), 1);

  const auto hapM = streamInfo(PhHapTagHapM, "hap");
  EXPECT_EQ(plugin->can_decode(&hapM, &options), 1);

  // Hap R is BC7 and still unhandled; declining leaves the stream to whatever
  // the backend can do rather than half-decoding it.
  const auto hapR = streamInfo(0x37706148 /* 'Hap7' */, "hap");
  EXPECT_EQ(plugin->can_decode(&hapR, &options), 0);

  const auto h264 = streamInfo(0, "h264");
  EXPECT_EQ(plugin->can_decode(&h264, &options), 0);
}

TEST(PhantomHapDecoder, DeclinesWhenTheCallerWantsPixels) {
  // Without the opt-in the caller has been promised video_format, and blocks
  // are not that.
  avb_decode_options options = avb_decode_options_default();
  options.video_format = AVB_PIXEL_FORMAT_RGBA8;
  const auto stream = streamInfo(PhHapTagHap1, "hap");
  EXPECT_EQ(phHapDecoderPlugin()->can_decode(&stream, &options), 0);

  // Naming a compressed format says the same thing as the flag.
  options.video_format = AVB_PIXEL_FORMAT_BC1_RGBA;
  EXPECT_EQ(phHapDecoderPlugin()->can_decode(&stream, &options), 1);
}

TEST_F(HapDecodeFixture, DecodesHapToBC1Blocks) {
  ASSERT_EQ(decode(HapTextureFormat_RGB_DXT1, 8), AVB_OK);

  EXPECT_EQ(_frame.format, AVB_PIXEL_FORMAT_BC1_RGBA);
  EXPECT_EQ(_frame.width, 64);
  EXPECT_EQ(_frame.height, 32);
  EXPECT_EQ(_frame.memory_type, AVB_VIDEO_MEMORY_CPU);
  EXPECT_EQ(_frame.plane_count, 1);
  EXPECT_DOUBLE_EQ(_frame.pts_sec, 0.5);
  // One row of 4x4 blocks: 16 blocks of 8 bytes.
  EXPECT_EQ(_frame.stride, 16 * 8);
  ASSERT_EQ(static_cast<size_t>(_frame.data_size), _blocks.size());
  EXPECT_EQ(memcmp(_frame.data, _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesHapAlphaToBC3Blocks) {
  ASSERT_EQ(decode(HapTextureFormat_RGBA_DXT5, 16), AVB_OK);

  EXPECT_EQ(_frame.format, AVB_PIXEL_FORMAT_BC3_RGBA);
  EXPECT_EQ(_frame.stride, 16 * 16);
  ASSERT_EQ(static_cast<size_t>(_frame.data_size), _blocks.size());
  EXPECT_EQ(memcmp(_frame.data, _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesHapQAsYCoCg) {
  ASSERT_EQ(decode(HapTextureFormat_YCoCg_DXT5, 16), AVB_OK);

  EXPECT_EQ(_frame.format, AVB_PIXEL_FORMAT_BC3_YCOCG);
  ASSERT_EQ(static_cast<size_t>(_frame.data_size), _blocks.size());
  EXPECT_EQ(memcmp(_frame.data, _blocks.data(), _blocks.size()), 0);
}

TEST_F(HapDecodeFixture, DecodesChunkedFramesAcrossThreads) {
  // Chunked frames are the reason HAP asks for a work callback at all; the
  // result must not depend on how the chunks were spread.
  ASSERT_EQ(decode(HapTextureFormat_RGBA_DXT5, 16, /*chunkCount*/ 4), AVB_OK);

  ASSERT_EQ(static_cast<size_t>(_frame.data_size), _blocks.size());
  EXPECT_EQ(memcmp(_frame.data, _blocks.data(), _blocks.size()), 0);
}

TEST(PhantomHapDecoder, DecodesHapQAlphaAsTwoPlanes) {
  // Hap Q Alpha is the one frame shape carrying two textures. BC3's alpha
  // channel already holds luma, so the alpha has to arrive as its own plane --
  // and both have to survive the trip.
  const auto color = blockPayload(16);
  std::vector<unsigned char> alpha((64 / 4) * (32 / 4) * 8);
  for (size_t i = 0; i < alpha.size(); ++i)
    alpha[i] = static_cast<unsigned char>(255 - i * 3);
  const auto encoded = encodeAlphaFrame(color, alpha);

  const avb_decode_options options = acceptingOptions();
  const auto stream = streamInfo(PhHapTagHapM, "hap");
  void *context = nullptr;
  ASSERT_EQ(phHapDecoderPlugin()->open(&context, &stream, &options), AVB_OK);

  avb_encoded_packet packet{};
  packet.data = encoded.data();
  packet.size = static_cast<int>(encoded.size());

  avb_video_frame frame{};
  ASSERT_EQ(phHapDecoderPlugin()->decode_packet(context, &packet, &frame),
            AVB_OK);

  EXPECT_EQ(frame.format, AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A);
  ASSERT_EQ(frame.plane_count, 2);
  EXPECT_EQ(frame.plane_stride[0], 16 * 16);
  EXPECT_EQ(frame.plane_stride[1], 16 * 8);
  // Back to back in one buffer, which is how the frame carries both.
  EXPECT_EQ(frame.plane_offset[0], 0);
  EXPECT_EQ(frame.plane_offset[1], static_cast<int>(color.size()));

  EXPECT_EQ(memcmp(frame.plane_data[0], color.data(), color.size()), 0);
  EXPECT_EQ(memcmp(frame.plane_data[1], alpha.data(), alpha.size()), 0);

  phHapDecoderPlugin()->release_frame(context, &frame);
  phHapDecoderPlugin()->close(context);
}

TEST(PhantomHapDecoder, ReusesFrameBuffersAcrossDecodes) {
  const auto blocks = blockPayload(8);
  const auto encoded = encodeFrame(HapTextureFormat_RGB_DXT1, blocks);
  const avb_decode_options options = acceptingOptions();
  const auto stream = streamInfo(PhHapTagHap1, "hap");

  void *context = nullptr;
  ASSERT_EQ(phHapDecoderPlugin()->open(&context, &stream, &options), AVB_OK);

  avb_encoded_packet packet{};
  packet.data = encoded.data();
  packet.size = static_cast<int>(encoded.size());

  for (int i = 0; i < 8; ++i) {
    avb_video_frame frame{};
    ASSERT_EQ(phHapDecoderPlugin()->decode_packet(context, &packet, &frame),
              AVB_OK);
    EXPECT_EQ(memcmp(frame.data, blocks.data(), blocks.size()), 0);
    phHapDecoderPlugin()->release_frame(context, &frame);
    // Releasing hands the buffer back, so the frame must no longer point at it.
    EXPECT_EQ(frame.data, nullptr);
  }

  phHapDecoderPlugin()->close(context);
}
