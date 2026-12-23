#include "media/PhMediaStreamEncoder.hpp"

#include "core/PhLog.hpp"

#include <cmath>

#include <avbridge.h>

namespace {

avb_video_codec toAvb(PhMediaVideoCodec codec) {
  switch (codec) {
  case PhMediaVideoCodec::HEVC:
    return AVB_VIDEO_CODEC_HEVC;
  case PhMediaVideoCodec::VP8:
    return AVB_VIDEO_CODEC_VP8;
  case PhMediaVideoCodec::VP9:
    return AVB_VIDEO_CODEC_VP9;
  case PhMediaVideoCodec::AV1:
    return AVB_VIDEO_CODEC_AV1;
  default:
    return AVB_VIDEO_CODEC_H264;
  }
}

avb_audio_codec toAvb(PhMediaAudioCodec codec) {
  return codec == PhMediaAudioCodec::Opus ? AVB_AUDIO_CODEC_OPUS
                                          : AVB_AUDIO_CODEC_AAC;
}

avb_video_profile toAvb(PhMediaVideoProfile profile) {
  switch (profile) {
  case PhMediaVideoProfile::H264ConstrainedBaseline:
    return AVB_VIDEO_PROFILE_H264_CONSTRAINED_BASELINE;
  case PhMediaVideoProfile::H264Baseline:
    return AVB_VIDEO_PROFILE_H264_BASELINE;
  case PhMediaVideoProfile::H264Main:
    return AVB_VIDEO_PROFILE_H264_MAIN;
  case PhMediaVideoProfile::H264High:
    return AVB_VIDEO_PROFILE_H264_HIGH;
  case PhMediaVideoProfile::HevcMain:
    return AVB_VIDEO_PROFILE_HEVC_MAIN;
  case PhMediaVideoProfile::HevcMain10:
    return AVB_VIDEO_PROFILE_HEVC_MAIN10;
  default:
    return AVB_VIDEO_PROFILE_AUTO;
  }
}

avb_pixel_format toAvb(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::BGRA8:
    return AVB_PIXEL_FORMAT_BGRA8;
  case PhPixelFormat::NV12:
    return AVB_PIXEL_FORMAT_NV12;
  case PhPixelFormat::P010:
    return AVB_PIXEL_FORMAT_P010;
  default:
    return AVB_PIXEL_FORMAT_RGBA8;
  }
}

// The stream's signal description, as the VUI will state it.
void setColor(avb_video_stream_encode_params &p, const PhColorSpace &color,
              const PhYuvEncoding &yuv) {
  p.color_primaries = color.primaries == PhColorPrimaries::BT2020
                          ? AVB_COLOR_PRIMARIES_BT2020
                          : AVB_COLOR_PRIMARIES_BT709;
  p.color_transfer =
      color.transfer == PhColorTransfer::Pq    ? AVB_COLOR_TRANSFER_PQ
      : color.transfer == PhColorTransfer::Hlg ? AVB_COLOR_TRANSFER_HLG
                                               : AVB_COLOR_TRANSFER_SDR;
  p.color_matrix = yuv.matrix == PhYuvMatrix::BT2020
                       ? AVB_COLOR_MATRIX_BT2020_NCL
                   : yuv.matrix == PhYuvMatrix::BT601 ? AVB_COLOR_MATRIX_BT601
                                                      : AVB_COLOR_MATRIX_BT709;
  p.color_range =
      yuv.fullRange ? AVB_COLOR_RANGE_FULL : AVB_COLOR_RANGE_LIMITED;
}

avb_hdr_metadata toAvb(const PhHdrMetadata &hdr) {
  avb_hdr_metadata out{};
  const PhHdrMasteringPrimaries display =
      phHdrMasteringPrimaries(hdr.masteringDisplay);
  out.has_mastering_display = 1;
  out.red_x = display.red.x;
  out.red_y = display.red.y;
  out.green_x = display.green.x;
  out.green_y = display.green.y;
  out.blue_x = display.blue.x;
  out.blue_y = display.blue.y;
  out.white_x = display.white.x;
  out.white_y = display.white.y;
  out.max_luminance = hdr.maxMasteringLuminance;
  out.min_luminance = hdr.minMasteringLuminance;
  // Zero is CTA-861.3's "not known" for either level; both unknown leaves the
  // message out.
  out.has_content_light_level =
      hdr.maxContentLightLevel > 0.0f || hdr.maxFrameAverageLightLevel > 0.0f;
  out.max_content_light_level =
      static_cast<int>(std::lround(hdr.maxContentLightLevel));
  out.max_frame_average_light_level =
      static_cast<int>(std::lround(hdr.maxFrameAverageLightLevel));
  return out;
}

avb_rate_control toAvb(PhMediaRateControl control) {
  switch (control) {
  case PhMediaRateControl::CBR:
    return AVB_RATE_CONTROL_CBR;
  case PhMediaRateControl::VBR:
    return AVB_RATE_CONTROL_VBR;
  default:
    return AVB_RATE_CONTROL_AUTO;
  }
}

avb_hardware_policy toAvb(PhMediaHardware hardware) {
  switch (hardware) {
  case PhMediaHardware::Prefer:
    return AVB_HARDWARE_PREFER;
  case PhMediaHardware::Require:
    return AVB_HARDWARE_REQUIRE;
  default:
    return AVB_HARDWARE_DISABLED;
  }
}

PhMediaStreamResult toResult(avb_result result) {
  switch (result) {
  case AVB_OK:
    return PhMediaStreamResult::Ok;
  case AVB_ERROR_AGAIN:
    return PhMediaStreamResult::Again;
  case AVB_ERROR_EOF:
    return PhMediaStreamResult::End;
  default:
    return PhMediaStreamResult::Error;
  }
}

} // namespace

struct PhMediaStreamEncoder::Impl {
  avb_stream_encoder *enc = nullptr;
  bool isVideo = false;
  VideoConfig video;
  std::string error;

  void fail(const char *what) {
    const char *e = enc ? avb_stream_encoder_get_last_error(enc) : nullptr;
    error = std::string(what) + ": " + (e && *e ? e : "unknown error");
  }

  bool finishOpen(avb_result result, const char *what) {
    if (result == AVB_OK)
      return true;
    fail(what);
    // Not a warning: whether one opens is also how a caller asks what this
    // machine encodes.
    PH_LOG_DEBUG("PhMediaStreamEncoder: {}", error);
    avb_stream_encoder_close(enc);
    enc = nullptr;
    return false;
  }
};

PhMediaStreamEncoder::PhMediaStreamEncoder()
    : _impl(std::make_unique<Impl>()) {}

PhMediaStreamEncoder::~PhMediaStreamEncoder() { close(); }

bool PhMediaStreamEncoder::openVideo(const VideoConfig &config) {
  close();
  if (config.inputFormat != PhPixelFormat::RGBA8 &&
      config.inputFormat != PhPixelFormat::BGRA8 &&
      config.inputFormat != PhPixelFormat::NV12 &&
      config.inputFormat != PhPixelFormat::P010) {
    _impl->error = "video input must be RGBA8, BGRA8, NV12 or P010";
    return false;
  }
  avb_video_stream_encode_params p = avb_video_stream_encode_params_default();
  p.video.codec = toAvb(config.codec);
  p.video.width = config.width;
  p.video.height = config.height;
  p.video.frame_rate = config.frameRate;
  p.video.bitrate = config.bitrate;
  p.video.input_format = toAvb(config.inputFormat);
  p.video.input_memory = AVB_VIDEO_MEMORY_CPU;
  if (config.color)
    setColor(p, *config.color, config.yuv);
  if (config.hdr)
    p.hdr = toAvb(*config.hdr);
  p.video.hardware_policy = toAvb(config.hardware);
  p.profile = toAvb(config.profile);
  p.gop_size = config.gopSize;
  p.max_b_frames = config.maxBFrames;
  p.low_latency = config.lowLatency ? 1 : 0;
  p.rate_control = toAvb(config.rateControl);
  p.max_bitrate = config.maxBitrate;
  p.repeat_parameter_sets = config.repeatParameterSets ? 1 : 0;
  p.bitstream = config.bitstream == PhMediaBitstream::LengthPrefixed
                    ? AVB_BITSTREAM_LENGTH_PREFIXED
                    : AVB_BITSTREAM_ANNEXB;
  _impl->isVideo = true;
  _impl->video = config;
  if (!_impl->finishOpen(avb_stream_encoder_open_video(&_impl->enc, &p),
                         "opening the video encoder"))
    return false;
  const PhMediaStreamInfo i = info();
  PH_LOG_DEBUG("PhMediaStreamEncoder: {} {}x{} on {} ({})", i.codecName,
               i.width, i.height, i.backendName,
               i.hardware ? "hardware" : "software");
  return true;
}

bool PhMediaStreamEncoder::openAudio(const AudioConfig &config) {
  close();
  avb_audio_stream_encode_params p = avb_audio_stream_encode_params_default();
  p.audio.codec = toAvb(config.codec);
  p.audio.sample_rate = config.sampleRate;
  p.audio.channels = config.channels;
  p.audio.bitrate = config.bitrate;
  _impl->isVideo = false;
  return _impl->finishOpen(avb_stream_encoder_open_audio(&_impl->enc, &p),
                           "opening the audio encoder");
}

void PhMediaStreamEncoder::close() {
  if (_impl->enc) {
    avb_stream_encoder_close(_impl->enc);
    _impl->enc = nullptr;
  }
}

bool PhMediaStreamEncoder::isOpen() const { return _impl->enc != nullptr; }

PhMediaStreamResult PhMediaStreamEncoder::sendVideo(const PhImage &image,
                                                    double ptsSec) {
  if (!_impl->enc || !_impl->isVideo) {
    _impl->error = "the encoder is not open for video";
    return PhMediaStreamResult::Error;
  }
  const VideoConfig &v = _impl->video;
  if (!image.isValid() || image.format() != v.inputFormat ||
      image.width() != v.width || image.height() != v.height) {
    _impl->error = "the image does not match the encoder's size and format";
    return PhMediaStreamResult::Error;
  }
  const int w = image.width();
  const int h = image.height();
  // PhImage packs its planes back to back; avb takes each by pointer.
  avb_video_frame frame{};
  frame.width = w;
  frame.height = h;
  frame.memory_type = AVB_VIDEO_MEMORY_CPU;
  frame.pts_sec = -1.0;
  auto *base = const_cast<unsigned char *>(image.data());
  const int planes = phImagePlaneCount(v.inputFormat);
  frame.plane_count = planes;
  for (int plane = 0; plane < planes; ++plane) {
    const size_t offset = phImagePlaneOffset(w, h, v.inputFormat, plane);
    frame.plane_data[plane] = base + offset;
    frame.plane_offset[plane] = static_cast<int>(offset);
    frame.plane_stride[plane] = static_cast<int>(
        phImageRowBytes(phImagePlaneWidth(w, v.inputFormat, plane),
                        phImagePlaneFormat(v.inputFormat, plane)));
  }
  frame.format = toAvb(v.inputFormat);
  frame.data = frame.plane_data[0];
  frame.stride = frame.plane_stride[0];
  frame.data_size = static_cast<int>(image.totalBytes());
  const avb_result r =
      avb_stream_encoder_send_video(_impl->enc, &frame, ptsSec);
  if (r != AVB_OK)
    _impl->fail("sending video");
  return toResult(r);
}

PhMediaStreamResult PhMediaStreamEncoder::sendVideo(const uint8_t *pixels,
                                                    int stride, double ptsSec) {
  if (!_impl->enc || !_impl->isVideo) {
    _impl->error = "the encoder is not open for video";
    return PhMediaStreamResult::Error;
  }
  const VideoConfig &v = _impl->video;
  if (!pixels ||
      (v.inputFormat != PhPixelFormat::RGBA8 &&
       v.inputFormat != PhPixelFormat::BGRA8) ||
      stride < v.width * 4) {
    _impl->error = "packed rows need an RGBA8/BGRA8 encoder and a full stride";
    return PhMediaStreamResult::Error;
  }
  avb_video_frame frame{};
  frame.width = v.width;
  frame.height = v.height;
  frame.memory_type = AVB_VIDEO_MEMORY_CPU;
  frame.pts_sec = -1.0;
  frame.format = v.inputFormat == PhPixelFormat::BGRA8 ? AVB_PIXEL_FORMAT_BGRA8
                                                       : AVB_PIXEL_FORMAT_RGBA8;
  frame.plane_count = 1;
  frame.plane_data[0] = frame.data = const_cast<unsigned char *>(pixels);
  frame.plane_stride[0] = frame.stride = stride;
  const avb_result r =
      avb_stream_encoder_send_video(_impl->enc, &frame, ptsSec);
  if (r != AVB_OK)
    _impl->fail("sending video");
  return toResult(r);
}

PhMediaStreamResult PhMediaStreamEncoder::sendAudio(const float *interleaved,
                                                    int frames, double ptsSec) {
  if (!_impl->enc || _impl->isVideo) {
    _impl->error = "the encoder is not open for audio";
    return PhMediaStreamResult::Error;
  }
  const avb_result r = avb_stream_encoder_send_audio_f32(
      _impl->enc, interleaved, frames, ptsSec);
  if (r != AVB_OK)
    _impl->fail("sending audio");
  return toResult(r);
}

PhMediaStreamResult PhMediaStreamEncoder::receive(PhMediaPacket &out) {
  if (!_impl->enc) {
    _impl->error = "the encoder is not open";
    return PhMediaStreamResult::Error;
  }
  avb_encoded_packet pkt{};
  const avb_result r = avb_stream_encoder_receive_packet(_impl->enc, &pkt);
  if (r != AVB_OK) {
    if (r != AVB_ERROR_AGAIN && r != AVB_ERROR_EOF)
      _impl->fail("receiving a packet");
    return toResult(r);
  }
  out.data.assign(pkt.data, pkt.data + pkt.size);
  out.pts = pkt.pts;
  out.dts = pkt.dts;
  out.duration = pkt.duration;
  out.timescale = pkt.time_base_den;
  out.keyframe = pkt.keyframe != 0;
  return PhMediaStreamResult::Ok;
}

void PhMediaStreamEncoder::requestKeyframe() {
  if (_impl->enc && _impl->isVideo)
    avb_stream_encoder_request_keyframe(_impl->enc);
}

bool PhMediaStreamEncoder::setBitrate(int bitrate) {
  if (!_impl->enc)
    return false;
  if (avb_stream_encoder_set_bitrate(_impl->enc, bitrate) == AVB_OK)
    return true;
  _impl->fail("changing the bitrate");
  return false;
}

bool PhMediaStreamEncoder::flush() {
  if (!_impl->enc)
    return false;
  if (avb_stream_encoder_flush(_impl->enc) == AVB_OK)
    return true;
  _impl->fail("flushing");
  return false;
}

PhMediaStreamInfo PhMediaStreamEncoder::info() const {
  PhMediaStreamInfo result;
  avb_stream_info i{};
  if (!_impl->enc || avb_stream_encoder_get_info(_impl->enc, &i) != AVB_OK)
    return result;
  result.isVideo = i.is_video != 0;
  result.backendName = i.backend_name ? i.backend_name : "";
  result.codecName = i.codec_name ? i.codec_name : "";
  result.width = i.width;
  result.height = i.height;
  result.frameRate = i.frame_rate;
  result.sampleRate = i.sample_rate;
  result.channels = i.channels;
  result.encoderDelay = i.encoder_delay;
  result.bitstream = i.bitstream == AVB_BITSTREAM_LENGTH_PREFIXED
                         ? PhMediaBitstream::LengthPrefixed
                     : i.bitstream == AVB_BITSTREAM_ANNEXB
                         ? PhMediaBitstream::AnnexB
                         : PhMediaBitstream::Auto;
  if (i.extradata && i.extradata_size > 0)
    result.extraData.assign(i.extradata, i.extradata + i.extradata_size);
  result.timescale = i.time_base_den;
  result.hardware = i.hardware_device != AVB_HW_DEVICE_AUTO;
  return result;
}

std::string PhMediaStreamEncoder::lastError() const { return _impl->error; }
