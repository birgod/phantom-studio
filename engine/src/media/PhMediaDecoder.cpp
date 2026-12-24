#include "media/PhMediaDecoder.hpp"

#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhGifReader.hpp"
#include "core/PhBlockCompression.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhYuvConversion.hpp"
#include "media/PhAvbFrame.hpp"
#include "media/PhVideoReading.hpp"
#include "os/PhFilePath.hpp"
#include "video/PhVideoFramePool.hpp"

#include <algorithm>
#include <cstring>

#include <avbridge.h>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>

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

PhVideoDecodeOptions toPhDecodeOptions(const avb_decode_options &options) {
  PhVideoDecodeOptions result{};
  result.preferredFormat = toPhPixelFormat(options.video_format);
  result.acceptCompressedVideo = options.accept_compressed_video != 0;
  return result;
}

PhEncodedVideoPacket toPhPacket(const avb_encoded_packet &packet) {
  PhEncodedVideoPacket result{};
  result.data = packet.data;
  result.size = packet.size;
  result.ptsSec = packet.pts_sec;
  result.durationSec = packet.duration_sec;
  result.keyframe = packet.keyframe != 0;
  result.streamIndex = packet.stream_index;
  result.pts = packet.pts;
  result.dts = packet.dts;
  result.duration = packet.duration;
  result.timeBaseNumerator = packet.time_base_num;
  result.timeBaseDenominator = packet.time_base_den;
  return result;
}

// What native_owner points at for a frame the adapter produced: the frame's
// keepalive, plus its pixels as a PhImage when the codec decoded into one.
struct AdapterFrame {
  std::shared_ptr<void> storage;
  std::shared_ptr<const PhImage> image;
};

// Marks a frame as the adapter's, in native_handle -- which a CPU frame
// otherwise leaves unused. The backends pass a custom decoder's frame through
// untouched, so seeing this on the way out means native_owner is an
// AdapterFrame; every other frame's native_owner belongs to its backend.
const char kAdapterFrameTag = 0;

// The image a frame already carries, when the adapter produced it -- taken
// rather than copied, and still valid once the frame is released.
std::shared_ptr<PhImage> adapterImage(const avb_video_frame &frame) {
  if (frame.native_handle != &kAdapterFrameTag || !frame.native_owner)
    return nullptr;
  const auto *owned = static_cast<const AdapterFrame *>(frame.native_owner);
  // Pooled, so mutable underneath; the const is the frame's promise to its
  // consumers, and this decoder is the one consumer that hands it on.
  return std::const_pointer_cast<PhImage>(owned->image);
}

// Hands the frame's pixels to the backend along with the keepalive that owns
// them: native_owner carries the frame's storage until releaseFrame drops it.
// avb's struct predates const, so the pointers cross unqualified -- nothing on
// that side writes to them.
bool toAvbFrame(PhVideoFrame &frame, avb_video_frame &result) {
  const avb_pixel_format format = toAvbPixelFormat(frame.format);
  if (format == AVB_PIXEL_FORMAT_UNKNOWN || frame.planeCount <= 0 ||
      frame.planeCount > AVB_MAX_PLANES || frame.planeCount > PhVideoMaxPlanes)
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
    result.plane_data[i] = const_cast<unsigned char *>(frame.planeData[i]);
    result.plane_stride[i] = frame.planeStride[i];
    result.plane_offset[i] = frame.planeOffset[i];
  }
  result.data = result.plane_data[0];
  result.stride = result.plane_stride[0];
  result.data_size = frame.dataSize;
  // The image only when it is the whole frame, as PhImage lays it out --
  // anything else is described by the planes alone.
  std::shared_ptr<const PhImage> image;
  if (frame.image && frame.image->format() == frame.format &&
      frame.image->width() == frame.width &&
      frame.image->height() == frame.height &&
      frame.planeData[0] == frame.image->data())
    image = std::move(frame.image);
  result.native_handle = const_cast<char *>(&kAdapterFrameTag);
  result.native_owner =
      new AdapterFrame{std::move(frame.storage), std::move(image)};
  return true;
}

// The codec that accepts this stream. Held by shared_ptr because a session
// outlives the lookup that found it.
std::shared_ptr<PhVideoCodecInterface>
findVideoCodec(const PhVideoStreamInfo &stream,
               const PhVideoDecodeOptions &options) {
  for (const auto &codec : PhVideoCodecs().all())
    if (codec->canDecode(stream, options))
      return codec;
  return nullptr;
}

struct VideoDecodeContext {
  std::shared_ptr<PhVideoCodecInterface> codec;
  std::unique_ptr<PhVideoDecodeSession> session;
};

int adapterCanDecode(const avb_video_stream_info *stream,
                     const avb_decode_options *options) {
  if (!stream || !options)
    return 0;
  return findVideoCodec(toPhStreamInfo(*stream), toPhDecodeOptions(*options))
             ? 1
             : 0;
}

avb_result adapterOpen(void **outContext, const avb_video_stream_info *stream,
                       const avb_decode_options *options) {
  if (!outContext || !stream || !options)
    return AVB_ERROR_INVALID_ARGUMENT;

  const PhVideoStreamInfo phStream = toPhStreamInfo(*stream);
  const PhVideoDecodeOptions phOptions = toPhDecodeOptions(*options);
  std::shared_ptr<PhVideoCodecInterface> codec =
      findVideoCodec(phStream, phOptions);
  if (!codec)
    return AVB_ERROR_STREAM_NOT_FOUND;

  std::unique_ptr<PhVideoDecodeSession> session =
      codec->open(phStream, phOptions);
  if (!session)
    return AVB_ERROR_OPEN_FAILED;

  *outContext = new VideoDecodeContext{std::move(codec), std::move(session)};
  return AVB_OK;
}

avb_result adapterDecodePacket(void *rawContext,
                               const avb_encoded_packet *packet,
                               avb_video_frame *outFrame) {
  auto *context = static_cast<VideoDecodeContext *>(rawContext);
  if (!context || !packet || !outFrame)
    return AVB_ERROR_INVALID_ARGUMENT;

  PhVideoFrame frame;
  if (!context->session->decode(toPhPacket(*packet), frame))
    return AVB_ERROR_DECODE_FAILED;
  return toAvbFrame(frame, *outFrame) ? AVB_OK : AVB_ERROR_DECODE_FAILED;
}

void adapterReleaseFrame(void *, avb_video_frame *frame) {
  if (!frame)
    return;
  delete static_cast<AdapterFrame *>(frame->native_owner);
  *frame = avb_video_frame{};
}

void adapterFlush(void *rawContext) {
  if (auto *context = static_cast<VideoDecodeContext *>(rawContext))
    context->session->flush();
}

void adapterClose(void *rawContext) {
  delete static_cast<VideoDecodeContext *>(rawContext);
}

const avb_video_decoder_plugin kVideoDecoderAdapter = {
    sizeof(avb_video_decoder_plugin),
    "PhEngine",
    adapterCanDecode,
    adapterOpen,
    adapterDecodePacket,
    adapterReleaseFrame,
    adapterFlush,
    adapterClose};

// Registered once, for the life of the process. The adapter declines every
// stream no codec claims, so there is nothing to take back when a plugin that
// supplied one goes away -- the registry answering differently is enough.
void ensureVideoDecoderAdapter() {
  static const bool registered = [] {
    if (avb_register_video_decoder(&kVideoDecoderAdapter) == AVB_OK)
      return true;
    PH_LOG_WARN("PhMediaDecoder: the media backend refused the video codec "
                "adapter; only its own decoders are available");
    return false;
  }();
  (void)registered;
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
                                              PhPixelFormat format,
                                              PhVideoFramePool &pool) {
  auto image = pool.acquireImage(frame.width, frame.height, format);
  if (!image || !image->isValid())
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
// target. NV12 does not come here: it keeps its own format (frameToNv12) and
// is converted with the matrix it declares.
static std::shared_ptr<PhImage> frameToRgba(const avb_video_frame &frame,
                                            PhVideoFramePool &pool) {
  const int w = frame.width;
  const int h = frame.height;
  if (w <= 0 || h <= 0 || frame.memory_type != AVB_VIDEO_MEMORY_CPU)
    return nullptr;

  auto image = pool.acquireImage(w, h, PhPixelFormat::RGBA8);
  if (!image)
    return nullptr;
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

// A path as the log may show it: a URL's password (a camera's
// rtsp://user:password@host) as "***".
static std::string redacted(const std::string &path) {
  const size_t scheme = path.find("://");
  if (scheme == std::string::npos)
    return path;
  const size_t start = scheme + 3;
  const size_t end = std::min(path.find_first_of("/?#", start), path.size());
  const size_t at = path.rfind('@', end == 0 ? 0 : end - 1);
  const size_t colon = path.find(':', start);
  if (at == std::string::npos || at < start || colon == std::string::npos ||
      colon > at)
    return path;
  return path.substr(0, colon + 1) + "***" + path.substr(at);
}

// What decoded a frame, for the log: which of the two it was is otherwise
// invisible -- both show the same picture.
static const char *decodeDeviceName(avb_hardware_device device) {
  switch (device) {
  case AVB_HW_DEVICE_VAAPI:
    return "the GPU (VA-API)";
  case AVB_HW_DEVICE_CUDA:
    return "the GPU (NVDEC)";
  case AVB_HW_DEVICE_QSV:
    return "the GPU (Quick Sync)";
  case AVB_HW_DEVICE_D3D11VA:
    return "the GPU (D3D11)";
  case AVB_HW_DEVICE_VIDEOTOOLBOX:
    return "the GPU (VideoToolbox)";
  case AVB_HW_DEVICE_V4L2:
    return "the hardware codec (V4L2)";
  default:
    return "software";
  }
}

// The GIF at `path`, or null where there is none.
static std::unique_ptr<PhGifReader> gifAt(const std::string &path) {
  auto gif = std::make_unique<PhGifReader>();
  return gif->openFile(path) ? std::move(gif) : nullptr;
}

struct PhMediaDecoder::Impl {
  avb_decoder *dec = nullptr;
  std::unique_ptr<PhGifReader> gif; // in place of `dec`
  Info info;
  std::string error;
  std::string path;
  bool acceptCompressed = false;
  std::shared_ptr<const PhVideoReading> reading;
  bool decodeDeviceLogged = false;
  // Frames leave here and live in the player's queue until they are shown, so
  // the buffer count in flight is the queue depth -- not one. The pool holds
  // the ones that came back, sized past that queue (16 frames): a seek or a
  // loop drops all of it at once, and each buffer kept is one the refill does
  // not allocate and page-fault in again.
  PhVideoFramePool pool{20};
};

PhMediaDecoder::PhMediaDecoder() : _impl(std::make_unique<Impl>()) {}

PhMediaDecoder::~PhMediaDecoder() { close(); }

bool PhMediaDecoder::open(const std::string &path, bool enableVideo,
                          bool enableAudio, int audioSampleRate,
                          int audioChannels) {
  close();
  if ((_impl->gif = gifAt(path))) {
    const PhGifReader &gif = *_impl->gif;
    Info &info = _impl->info;
    info.backendName = "GIF";
    info.hasVideo = enableVideo;
    info.width = gif.width();
    info.height = gif.height();
    info.duration = gif.duration();
    info.frameRate = gif.pictureCount() / gif.duration();
    return true;
  }
  ensureVideoDecoderAdapter();

  avb_decode_options opts = avb_decode_options_default();
  opts.enable_video = enableVideo ? 1 : 0;
  opts.enable_audio = enableAudio ? 1 : 0;
  // NV12, what decoders produce: the backend does no colour conversion, the
  // frame is 12 bits a pixel instead of 32 all the way to the GPU, and the
  // conversion to RGB happens there with the matrix the stream declares.
  // Callers that did not opt in get it converted in readVideoFrame().
  opts.video_format = AVB_PIXEL_FORMAT_NV12;
  // And P010 for 10-bit (HDR) video, where the backend can: eight bits would
  // band an HDR picture's gradients. The GPU resolves it like NV12.
  opts.accept_high_bit_depth_video = 1;
  opts.video_memory = AVB_VIDEO_MEMORY_CPU;
  // Decode on the GPU and read the frames back. At UHD a software decoder
  // takes every core the machine has and can still fall behind the frame rate
  // (always on Windows, once the CPU throttles on Linux); the GPU's decoder
  // leaves the cores to the scenes. A stream the hardware cannot take is
  // decoded in software. On macOS the choice was VideoToolbox's all along and
  // already the GPU where it could be: there this asks for the answer.
  opts.hardware_policy = AVB_HARDWARE_PREFER;
  // The engine can always consume block-compressed codec output: callers that
  // did not opt in receive an RGBA decompression in readVideoFrame(). Keeping
  // this internal capability enabled also lets AUTO select a packet-level
  // codec before the output representation is decided.
  opts.accept_compressed_video = enableVideo ? 1 : 0;
  opts.audio_sample_rate = audioSampleRate;
  opts.audio_channels = audioChannels;

  const std::string resolved = PhFilePath::resolveString(path);
  avb_result r = avb_decoder_open(&_impl->dec, resolved.c_str(), &opts);
  if (r != AVB_OK && enableVideo) {
    // A backend that cannot hand out NV12 still gets to play the file, as
    // RGBA the way it always has.
    if (_impl->dec) {
      avb_decoder_close(_impl->dec);
      _impl->dec = nullptr;
    }
    opts.video_format = AVB_PIXEL_FORMAT_RGBA8;
    opts.hardware_policy = AVB_HARDWARE_DISABLED;
    r = avb_decoder_open(&_impl->dec, resolved.c_str(), &opts);
  }
  if (r != AVB_OK) {
    if (_impl->dec) {
      const char *e = avb_decoder_get_last_error(_impl->dec);
      _impl->error = e ? e : "open failed";
      avb_decoder_close(_impl->dec);
      _impl->dec = nullptr;
    } else {
      _impl->error = "open failed";
    }
    PH_LOG_WARN("PhMediaDecoder: failed to open '{}': {}", redacted(path),
                _impl->error);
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
  _impl->path = redacted(path); // for the log only
  _impl->decodeDeviceLogged = false;
  return true;
}

void PhMediaDecoder::close() {
  if (_impl->dec) {
    avb_decoder_close(_impl->dec);
    _impl->dec = nullptr;
  }
  _impl->gif.reset();
  _impl->info = Info{};
  _impl->error.clear();
}

void PhMediaDecoder::setAcceptCompressedVideo(bool accept) {
  _impl->acceptCompressed = accept;
}

bool PhMediaDecoder::acceptCompressedVideo() const {
  return _impl->acceptCompressed;
}

void PhMediaDecoder::setReading(std::shared_ptr<const PhVideoReading> reading) {
  _impl->reading = std::move(reading);
}

bool PhMediaDecoder::isOpen() const { return _impl->dec || _impl->gif; }

const PhMediaDecoder::Info &PhMediaDecoder::info() const { return _impl->info; }

std::shared_ptr<PhImage> PhMediaDecoder::readVideoFrame(double *ptsSec) {
  if (_impl->gif && _impl->info.hasVideo) {
    auto image = _impl->pool.acquireImage(_impl->info.width, _impl->info.height,
                                          PhPixelFormat::RGBA8);
    if (!image || !_impl->gif->read(image->data(), ptsSec))
      return nullptr;
    if (_impl->reading && !_impl->acceptCompressed)
      if (const auto light = _impl->reading->get().light)
        phLightCurveToSdr(*image, *light);
    return image;
  }
  if (!_impl->dec || !_impl->info.hasVideo)
    return nullptr;

  avb_video_frame frame{};
  avb_result r = avb_decoder_read_video_frame(_impl->dec, &frame);
  if (r != AVB_OK)
    return nullptr;

  if (!_impl->decodeDeviceLogged) {
    _impl->decodeDeviceLogged = true;
    PH_LOG_DEBUG("PhMediaDecoder: '{}' ({}x{}) is decoded by {}", _impl->path,
                 frame.width, frame.height,
                 decodeDeviceName(frame.hardware_device));
  }

  const PhVideoReading::Choice reading =
      _impl->reading && !_impl->acceptCompressed ? _impl->reading->get()
                                                 : PhVideoReading::Choice{};
  const PhPixelFormat blockFormat = blockFormatOf(frame);
  std::shared_ptr<PhImage> image;
  if (frame.format == AVB_PIXEL_FORMAT_NV12 ||
      frame.format == AVB_PIXEL_FORMAT_P010) {
    auto yuv = phAvbFrameToYuv(frame, _impl->pool);
    if (_impl->acceptCompressed || !yuv) {
      image = std::move(yuv);
    } else {
      yuv->setYuvEncoding(reading.encoding(yuv->yuvEncoding()));
      if (reading.light)
        yuv->setColorSpace({}); // the curve is in place of it
      // Scratch, like the blocks below: back to the pool as this scope ends.
      auto rgba = _impl->pool.acquireImage(frame.width, frame.height,
                                           PhPixelFormat::RGBA8);
      if (rgba && phConvertYuvImage(*yuv, *rgba)) {
        if (reading.light)
          phLightCurveToSdr(*rgba, *reading.light);
        image = std::move(rgba);
      }
    }
  } else if (blockFormat == PhPixelFormat::Unknown) {
    image = frameToRgba(frame, _impl->pool);
    if (image && reading.light)
      phLightCurveToSdr(*image, *reading.light);
  } else {
    // A codec that decoded into an image hands that image on as it is;
    // copying is only for frames whose memory belongs to someone else.
    auto blocks = adapterImage(frame);
    if (!blocks || blocks->format() != blockFormat)
      blocks = frameToBlocks(frame, blockFormat, _impl->pool);
    if (_impl->acceptCompressed || !blocks) {
      image = std::move(blocks);
    } else {
      // The blocks are scratch on this path: they go back to the pool as this
      // scope ends, so the two shapes trade the same buffers frame after frame.
      auto rgba = _impl->pool.acquireImage(frame.width, frame.height,
                                           PhPixelFormat::RGBA8);
      if (rgba && phDecompressBlockImage(*blocks, *rgba)) {
        if (reading.light)
          phLightCurveToSdr(*rgba, *reading.light);
        image = std::move(rgba);
      }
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
  if (_impl->gif) {
    const double landed = _impl->gif->seek(seconds);
    if (landedSec)
      *landedSec = landed;
    return true;
  }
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
