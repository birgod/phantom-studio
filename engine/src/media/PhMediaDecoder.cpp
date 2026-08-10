#include "PhMediaDecoder.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include <avbridge.h>
#include <cstring>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>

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

bool PhMediaDecoder::open(const std::string &path, bool enableVideo,
                          bool enableAudio, int audioSampleRate,
                          int audioChannels) {
  close();

  avb_decode_options opts = avb_decode_options_default();
  opts.enable_video = enableVideo ? 1 : 0;
  opts.enable_audio = enableAudio ? 1 : 0;
  opts.video_format = AVB_PIXEL_FORMAT_RGBA8;
  opts.video_memory = AVB_VIDEO_MEMORY_CPU;
  opts.accept_compressed_video = _impl->acceptCompressed ? 1 : 0;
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
  std::shared_ptr<PhImage> image = blockFormat == PhPixelFormat::Unknown
                                       ? frameToRgba(frame)
                                       : frameToBlocks(frame, blockFormat);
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
