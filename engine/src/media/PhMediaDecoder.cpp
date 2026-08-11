#include "PhMediaDecoder.hpp"
#include "PhBlockCompression.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhVideoDecoderCodec.hpp"
#include <avbridge.h>
#include <algorithm>
#include <cstring>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>
#include <mutex>
#include <vector>

namespace {

avb_pixel_format toAvbPixelFormat(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::RGBA8:
    return AVB_PIXEL_FORMAT_RGBA8;
  case PhPixelFormat::BGRA8:
    return AVB_PIXEL_FORMAT_BGRA8;
  case PhPixelFormat::BC1_RGB:
    return AVB_PIXEL_FORMAT_BC1_RGBA;
  case PhPixelFormat::BC3_RGBA:
    return AVB_PIXEL_FORMAT_BC3_RGBA;
  case PhPixelFormat::BC3_YCoCg:
    return AVB_PIXEL_FORMAT_BC3_YCOCG;
  case PhPixelFormat::BC4_R:
    return AVB_PIXEL_FORMAT_BC4_R;
  case PhPixelFormat::BC3_YCoCg_BC4_A:
    return AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A;
  default:
    return AVB_PIXEL_FORMAT_UNKNOWN;
  }
}

PhPixelFormat toPhPixelFormat(avb_pixel_format format) {
  switch (format) {
  case AVB_PIXEL_FORMAT_RGBA8:
    return PhPixelFormat::RGBA8;
  case AVB_PIXEL_FORMAT_BGRA8:
    return PhPixelFormat::BGRA8;
  case AVB_PIXEL_FORMAT_BC1_RGBA:
    return PhPixelFormat::BC1_RGB;
  case AVB_PIXEL_FORMAT_BC3_RGBA:
    return PhPixelFormat::BC3_RGBA;
  case AVB_PIXEL_FORMAT_BC3_YCOCG:
    return PhPixelFormat::BC3_YCoCg;
  case AVB_PIXEL_FORMAT_BC4_R:
    return PhPixelFormat::BC4_R;
  case AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A:
    return PhPixelFormat::BC3_YCoCg_BC4_A;
  default:
    return PhPixelFormat::Unknown;
  }
}

PhVideoStreamInfo toPhStreamInfo(const avb_video_stream_info &stream) {
  PhVideoStreamInfo result{};
  result.streamIndex = stream.stream_index;
  result.width = stream.width;
  result.height = stream.height;
  result.frameRate = stream.frame_rate;
  result.durationSec = stream.duration_sec;
  result.codecName = stream.codec_name;
  result.codecTag = stream.codec_tag;
  result.extraData = stream.extradata;
  result.extraDataSize = stream.extradata_size;
  result.timeBaseNumerator = stream.time_base_num;
  result.timeBaseDenominator = stream.time_base_den;
  return result;
}

PhVideoDecoderOptions toPhDecoderOptions(const avb_decode_options &options) {
  PhVideoDecoderOptions result{};
  result.preferredFormat = toPhPixelFormat(options.video_format);
  result.acceptCompressedVideo = options.accept_compressed_video;
  return result;
}

PhEncodedVideoPacket toPhPacket(const avb_encoded_packet &packet) {
  PhEncodedVideoPacket result{};
  result.data = packet.data;
  result.size = packet.size;
  result.ptsSec = packet.pts_sec;
  result.durationSec = packet.duration_sec;
  result.keyframe = packet.keyframe;
  result.streamIndex = packet.stream_index;
  result.pts = packet.pts;
  result.dts = packet.dts;
  result.duration = packet.duration;
  result.timeBaseNumerator = packet.time_base_num;
  result.timeBaseDenominator = packet.time_base_den;
  return result;
}

PhDecodedVideoFrame toPhFrame(const avb_video_frame &frame) {
  PhDecodedVideoFrame result{};
  result.width = frame.width;
  result.height = frame.height;
  result.format = toPhPixelFormat(frame.format);
  result.ptsSec = frame.pts_sec;
  result.planeCount = std::min(frame.plane_count, PhVideoDecoderMaxPlanes);
  for (int i = 0; i < result.planeCount; ++i) {
    result.planeData[i] = frame.plane_data[i];
    result.planeStride[i] = frame.plane_stride[i];
    result.planeOffset[i] = frame.plane_offset[i];
  }
  result.data = frame.data;
  result.stride = frame.stride;
  result.dataSize = frame.data_size;
  result.owner = frame.native_owner;
  return result;
}

bool toAvbFrame(const PhDecodedVideoFrame &frame, avb_video_frame &result) {
  const avb_pixel_format format = toAvbPixelFormat(frame.format);
  if (format == AVB_PIXEL_FORMAT_UNKNOWN || frame.planeCount < 0 ||
      frame.planeCount > AVB_MAX_PLANES)
    return false;

  result = avb_video_frame{};
  result.width = frame.width;
  result.height = frame.height;
  result.format = format;
  result.pts_sec = frame.ptsSec;
  result.memory_type = AVB_VIDEO_MEMORY_CPU;
  result.external_type = AVB_VIDEO_EXTERNAL_NONE;
  result.plane_count = frame.planeCount;
  for (int i = 0; i < frame.planeCount; ++i) {
    result.plane_data[i] = frame.planeData[i];
    result.plane_stride[i] = frame.planeStride[i];
    result.plane_offset[i] = frame.planeOffset[i];
  }
  result.data = frame.data;
  result.stride = frame.stride;
  result.data_size = frame.dataSize;
  result.native_owner = frame.owner;
  return true;
}

avb_result toAvbResult(PhVideoDecoderResult result) {
  switch (result) {
  case PhVideoDecoderResult::Success:
    return AVB_OK;
  case PhVideoDecoderResult::InvalidArgument:
    return AVB_ERROR_INVALID_ARGUMENT;
  case PhVideoDecoderResult::OpenFailed:
    return AVB_ERROR_OPEN_FAILED;
  case PhVideoDecoderResult::DecodeFailed:
    return AVB_ERROR_DECODE_FAILED;
  }
  return AVB_ERROR_UNKNOWN;
}

struct VideoDecoderRegistry {
  std::mutex mutex;
  std::vector<const PhVideoDecoderCodec *> codecs;
  bool adapterRegistered = false;
};

VideoDecoderRegistry &videoDecoderRegistry() {
  static VideoDecoderRegistry registry;
  return registry;
}

std::vector<const PhVideoDecoderCodec *> videoDecoderCodecs() {
  VideoDecoderRegistry &registry = videoDecoderRegistry();
  std::lock_guard lock(registry.mutex);
  return registry.codecs;
}

struct VideoDecoderContext {
  const PhVideoDecoderCodec *codec = nullptr;
  void *codecContext = nullptr;
};

int adapterCanDecode(const avb_video_stream_info *stream,
                     const avb_decode_options *options) {
  if (!stream || !options)
    return 0;
  const PhVideoStreamInfo phStream = toPhStreamInfo(*stream);
  const PhVideoDecoderOptions phOptions = toPhDecoderOptions(*options);
  for (const PhVideoDecoderCodec *codec : videoDecoderCodecs()) {
    if (codec->canDecode(&phStream, &phOptions))
      return 1;
  }
  return 0;
}

avb_result adapterOpen(void **outContext,
                       const avb_video_stream_info *stream,
                       const avb_decode_options *options) {
  if (!outContext || !stream || !options)
    return AVB_ERROR_INVALID_ARGUMENT;

  const PhVideoStreamInfo phStream = toPhStreamInfo(*stream);
  const PhVideoDecoderOptions phOptions = toPhDecoderOptions(*options);
  for (const PhVideoDecoderCodec *codec : videoDecoderCodecs()) {
    if (!codec->canDecode(&phStream, &phOptions))
      continue;
    void *codecContext = nullptr;
    const PhVideoDecoderResult result =
        codec->open(&codecContext, &phStream, &phOptions);
    if (result != PhVideoDecoderResult::Success)
      return toAvbResult(result);
    *outContext = new VideoDecoderContext{codec, codecContext};
    return AVB_OK;
  }
  return AVB_ERROR_STREAM_NOT_FOUND;
}

avb_result adapterDecodePacket(void *rawContext,
                               const avb_encoded_packet *packet,
                               avb_video_frame *outFrame) {
  auto *context = static_cast<VideoDecoderContext *>(rawContext);
  if (!context || !packet || !outFrame)
    return AVB_ERROR_INVALID_ARGUMENT;
  const PhEncodedVideoPacket phPacket = toPhPacket(*packet);
  PhDecodedVideoFrame phFrame{};
  const PhVideoDecoderResult result = context->codec->decodePacket(
      context->codecContext, &phPacket, &phFrame);
  if (result != PhVideoDecoderResult::Success)
    return toAvbResult(result);
  if (toAvbFrame(phFrame, *outFrame))
    return AVB_OK;
  if (context->codec->releaseFrame)
    context->codec->releaseFrame(context->codecContext, &phFrame);
  return AVB_ERROR_DECODE_FAILED;
}

void adapterReleaseFrame(void *rawContext, avb_video_frame *frame) {
  auto *context = static_cast<VideoDecoderContext *>(rawContext);
  if (!context || !frame)
    return;
  PhDecodedVideoFrame phFrame = toPhFrame(*frame);
  if (context->codec->releaseFrame)
    context->codec->releaseFrame(context->codecContext, &phFrame);
  *frame = avb_video_frame{};
}

void adapterFlush(void *rawContext) {
  auto *context = static_cast<VideoDecoderContext *>(rawContext);
  if (context && context->codec->flush)
    context->codec->flush(context->codecContext);
}

void adapterClose(void *rawContext) {
  auto *context = static_cast<VideoDecoderContext *>(rawContext);
  if (!context)
    return;
  if (context->codec->close)
    context->codec->close(context->codecContext);
  delete context;
}

const avb_video_decoder_plugin kVideoDecoderAdapter = {
    sizeof(avb_video_decoder_plugin), "PhEngine", adapterCanDecode,
    adapterOpen, adapterDecodePacket, adapterReleaseFrame, adapterFlush,
    adapterClose};

bool codecIsValid(const PhVideoDecoderCodec *codec) {
  return codec && codec->structSize >= sizeof(PhVideoDecoderCodec) &&
         codec->canDecode && codec->open && codec->decodePacket;
}

} // namespace

// The PhImage format a block-compressed avb frame keeps, or Unknown when the
// frame is ordinary pixels. Blocks are copied through rather than decoded: a
// GPU that samples them makes decoding pure loss, and the one that cannot is
// asked much later, by the layer that knows the device.
static PhPixelFormat blockFormatOf(const avb_video_frame &frame) {
  switch (frame.format) {
  case AVB_PIXEL_FORMAT_BC1_RGBA:
    return PhPixelFormat::BC1_RGB;
  case AVB_PIXEL_FORMAT_BC3_RGBA:
    return PhPixelFormat::BC3_RGBA;
  case AVB_PIXEL_FORMAT_BC3_YCOCG:
    return PhPixelFormat::BC3_YCoCg;
  case AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A:
    return PhPixelFormat::BC3_YCoCg_BC4_A;
  case AVB_PIXEL_FORMAT_BC4_R:
    return PhPixelFormat::BC4_R;
  default:
    return PhPixelFormat::Unknown;
  }
}

static std::shared_ptr<PhImage> frameToBlocks(const avb_video_frame &frame,
                                              PhPixelFormat format) {
  auto image = std::make_shared<PhImage>(frame.width, frame.height, format);
  if (!image->isValid())
    return nullptr;

  // A frame may carry several compressed planes (Hap Q Alpha: YCoCg plus a
  // separate alpha). They land back to back, which is how PhImage holds them.
  const int planeCount = phImagePlaneCount(format);
  if (frame.plane_count < planeCount)
    return nullptr;

  uint8_t *dst = image->data();
  for (int plane = 0; plane < planeCount; ++plane) {
    const PhPixelFormat planeFormat = phImagePlaneFormat(format, plane);
    const size_t rowBytes = phImageRowBytes(frame.width, planeFormat);
    const size_t rows =
        phImageByteSize(frame.width, frame.height, planeFormat) / rowBytes;
    const size_t srcStride =
        frame.plane_stride[plane] > 0
            ? static_cast<size_t>(frame.plane_stride[plane])
            : rowBytes;
    const uint8_t *src = frame.plane_data[plane];
    if (!src)
      return nullptr;

    uint8_t *planeDst =
        dst + phImagePlaneOffset(frame.width, frame.height, format, plane);
    for (size_t y = 0; y < rows; ++y)
      std::memcpy(planeDst + y * rowBytes, src + y * srcStride, rowBytes);
  }
  return image;
}

// Convert a CPU avb_video_frame into an RGBA8 PhImage (bytes R,G,B,A).
// libyuv "ABGR" is byte order R,G,B,A, so the *ToABGR family is the RGBA
// target.
static std::shared_ptr<PhImage> frameToRgba(const avb_video_frame &frame) {
  const int w = frame.width;
  const int h = frame.height;
  if (w <= 0 || h <= 0 || frame.memory_type != AVB_VIDEO_MEMORY_CPU)
    return nullptr;

  auto image = std::make_shared<PhImage>(w, h, PhImage::Format::RGBA8);
  uint8_t *dst = image->data();
  const int dstStride = w * 4;
  int result = -1;

  switch (frame.format) {
  case AVB_PIXEL_FORMAT_RGBA8:
    for (int y = 0; y < h; ++y)
      std::memcpy(dst + static_cast<size_t>(y) * dstStride,
                  frame.plane_data[0] +
                      static_cast<size_t>(y) * frame.plane_stride[0],
                  static_cast<size_t>(dstStride));
    result = 0;
    break;
  case AVB_PIXEL_FORMAT_BGRA8:
    // BGRA8 bytes == libyuv "ARGB"; convert to ABGR (RGBA bytes).
    result = libyuv::ARGBToABGR(frame.plane_data[0], frame.plane_stride[0], dst,
                                dstStride, w, h);
    break;
  case AVB_PIXEL_FORMAT_NV12:
    result = libyuv::NV12ToABGR(frame.plane_data[0], frame.plane_stride[0],
                                frame.plane_data[1], frame.plane_stride[1], dst,
                                dstStride, w, h);
    break;
  case AVB_PIXEL_FORMAT_I420:
    result = libyuv::I420ToABGR(frame.plane_data[0], frame.plane_stride[0],
                                frame.plane_data[1], frame.plane_stride[1],
                                frame.plane_data[2], frame.plane_stride[2], dst,
                                dstStride, w, h);
    break;
  default:
    PH_LOG_WARN("PhMediaDecoder: unsupported pixel format {}",
                static_cast<int>(frame.format));
    break;
  }

  if (result != 0)
    return nullptr;
  return image;
}

struct PhMediaDecoder::Impl {
  avb_decoder *dec = nullptr;
  Info info;
  std::string error;
  bool acceptCompressed = false;
};

PhMediaDecoder::PhMediaDecoder() : _impl(std::make_unique<Impl>()) {}

PhMediaDecoder::~PhMediaDecoder() { close(); }

bool PhMediaDecoder::registerVideoDecoderCodec(
    const PhVideoDecoderCodec *codec) {
  if (!codecIsValid(codec))
    return false;

  VideoDecoderRegistry &registry = videoDecoderRegistry();
  std::lock_guard lock(registry.mutex);
  if (std::find(registry.codecs.begin(), registry.codecs.end(), codec) !=
      registry.codecs.end())
    return true;

  if (!registry.adapterRegistered) {
    if (avb_register_video_decoder(&kVideoDecoderAdapter) != AVB_OK)
      return false;
    registry.adapterRegistered = true;
  }
  registry.codecs.push_back(codec);
  return true;
}

void PhMediaDecoder::unregisterVideoDecoderCodec(
    const PhVideoDecoderCodec *codec) {
  VideoDecoderRegistry &registry = videoDecoderRegistry();
  std::lock_guard lock(registry.mutex);
  registry.codecs.erase(
      std::remove(registry.codecs.begin(), registry.codecs.end(), codec),
      registry.codecs.end());
  if (registry.codecs.empty() && registry.adapterRegistered) {
    avb_unregister_video_decoder(&kVideoDecoderAdapter);
    registry.adapterRegistered = false;
  }
}

bool PhMediaDecoder::open(const std::string &path, bool enableVideo,
                          bool enableAudio, int audioSampleRate,
                          int audioChannels) {
  close();

  avb_decode_options opts = avb_decode_options_default();
  opts.enable_video = enableVideo ? 1 : 0;
  opts.enable_audio = enableAudio ? 1 : 0;
  opts.video_format = AVB_PIXEL_FORMAT_RGBA8;
  opts.video_memory = AVB_VIDEO_MEMORY_CPU;
  // The engine can always consume block-compressed codec output: callers that
  // did not opt in receive an RGBA decompression in readVideoFrame(). Keeping
  // this internal capability enabled also lets AUTO select a packet-level
  // codec before the output representation is decided.
  opts.accept_compressed_video = enableVideo ? 1 : 0;
  opts.audio_sample_rate = audioSampleRate;
  opts.audio_channels = audioChannels;

  const std::string resolved = PhFilePath::resolveString(path);
  avb_result r = avb_decoder_open(&_impl->dec, resolved.c_str(), &opts);
  if (r != AVB_OK) {
    if (_impl->dec) {
      const char *e = avb_decoder_get_last_error(_impl->dec);
      _impl->error = e ? e : "open failed";
      avb_decoder_close(_impl->dec);
      _impl->dec = nullptr;
    } else {
      _impl->error = "open failed";
    }
    PH_LOG_WARN("PhMediaDecoder: failed to open '{}': {}", path, _impl->error);
    return false;
  }

  avb_media_info mi{};
  if (avb_decoder_get_media_info(_impl->dec, &mi) == AVB_OK) {
    Info &info = _impl->info;
    info.backendName = mi.backend_name ? mi.backend_name : "";
    info.duration = mi.duration_sec;
    info.hasVideo = mi.video.available != 0;
    info.hasAudio = mi.audio.available != 0;
    info.width = mi.video.width;
    info.height = mi.video.height;
    info.frameRate = mi.video.frame_rate;
    info.sampleRate = mi.audio.sample_rate;
    info.channels = mi.audio.channels;
  }
  return true;
}

void PhMediaDecoder::close() {
  if (_impl->dec) {
    avb_decoder_close(_impl->dec);
    _impl->dec = nullptr;
  }
  _impl->info = Info{};
  _impl->error.clear();
}

void PhMediaDecoder::setAcceptCompressedVideo(bool accept) {
  _impl->acceptCompressed = accept;
}

bool PhMediaDecoder::acceptCompressedVideo() const {
  return _impl->acceptCompressed;
}

bool PhMediaDecoder::isOpen() const { return _impl->dec != nullptr; }

const PhMediaDecoder::Info &PhMediaDecoder::info() const { return _impl->info; }

std::shared_ptr<PhImage> PhMediaDecoder::readVideoFrame(double *ptsSec) {
  if (!_impl->dec || !_impl->info.hasVideo)
    return nullptr;

  avb_video_frame frame{};
  avb_result r = avb_decoder_read_video_frame(_impl->dec, &frame);
  if (r != AVB_OK)
    return nullptr;

  const PhPixelFormat blockFormat = blockFormatOf(frame);
  std::shared_ptr<PhImage> image;
  if (blockFormat == PhPixelFormat::Unknown) {
    image = frameToRgba(frame);
  } else {
    auto blocks = frameToBlocks(frame, blockFormat);
    if (_impl->acceptCompressed || !blocks) {
      image = std::move(blocks);
    } else {
      auto rgba = std::make_shared<PhImage>();
      if (phDecompressBlockImage(*blocks, *rgba))
        image = std::move(rgba);
    }
  }
  if (ptsSec)
    *ptsSec = frame.pts_sec;
  avb_decoder_release_video_frame(_impl->dec, &frame);
  return image;
}

int PhMediaDecoder::readAudio(float *out, int maxFrames, double *firstPts) {
  if (!_impl->dec || !_impl->info.hasAudio || maxFrames <= 0)
    return 0;
  return avb_decoder_read_audio_f32(_impl->dec, out, maxFrames, firstPts);
}

bool PhMediaDecoder::seek(double seconds, double *landedSec) {
  if (!_impl->dec)
    return false;
  return avb_decoder_seek(_impl->dec, seconds, landedSec) == AVB_OK;
}

bool PhMediaDecoder::videoAtEof() const {
  // No dedicated query; EOF is observed as readVideoFrame() returning nullptr.
  return false;
}

bool PhMediaDecoder::audioAtEof() const {
  return _impl->dec && avb_decoder_audio_at_eof(_impl->dec) != 0;
}

std::string PhMediaDecoder::lastError() const {
  if (_impl->dec) {
    const char *e = avb_decoder_get_last_error(_impl->dec);
    if (e && *e)
      return e;
  }
  return _impl->error;
}
