#include "media/PhMediaStreamDecoder.hpp"

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhYuvConversion.hpp"
#include "media/PhAvbFrame.hpp"
#include "video/PhVideoFramePool.hpp"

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

avb_bitstream_format toAvb(PhMediaBitstream bitstream) {
  switch (bitstream) {
  case PhMediaBitstream::AnnexB:
    return AVB_BITSTREAM_ANNEXB;
  case PhMediaBitstream::LengthPrefixed:
    return AVB_BITSTREAM_LENGTH_PREFIXED;
  default:
    return AVB_BITSTREAM_AUTO;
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

struct PhMediaStreamDecoder::Impl {
  avb_stream_decoder *dec = nullptr;
  bool isVideo = false;
  bool rgba = false;
  std::string error;
  // Frames leave for a consumer's queue (a texture upload, a player); the
  // pool keeps the ones that come back so a steady stream allocates nothing.
  PhVideoFramePool pool{8};

  void fail(const char *what) {
    const char *e = dec ? avb_stream_decoder_get_last_error(dec) : nullptr;
    error = std::string(what) + ": " + (e && *e ? e : "unknown error");
  }

  bool finishOpen(avb_result result, const char *what) {
    if (result == AVB_OK)
      return true;
    fail(what);
    PH_LOG_WARN("PhMediaStreamDecoder: {}", error);
    avb_stream_decoder_close(dec);
    dec = nullptr;
    return false;
  }
};

PhMediaStreamDecoder::PhMediaStreamDecoder()
    : _impl(std::make_unique<Impl>()) {}

PhMediaStreamDecoder::~PhMediaStreamDecoder() { close(); }

bool PhMediaStreamDecoder::openVideo(const VideoConfig &config) {
  close();
  avb_stream_decode_params p = avb_stream_decode_params_default();
  p.is_video = 1;
  p.video_codec = toAvb(config.codec);
  p.extradata = config.extraData.empty() ? nullptr : config.extraData.data();
  p.extradata_size = static_cast<int>(config.extraData.size());
  p.bitstream = toAvb(config.bitstream);
  p.low_latency = config.lowLatency ? 1 : 0;
  // NV12 always: the conversion to RGBA, when asked for, uses the matrix the
  // frame declares, the same way PhMediaDecoder does it.
  p.video_format = AVB_PIXEL_FORMAT_NV12;
  p.video_memory = AVB_VIDEO_MEMORY_CPU;
  p.hardware_policy = toAvb(config.hardware);
  _impl->isVideo = true;
  _impl->rgba = config.rgba;
  return _impl->finishOpen(avb_stream_decoder_open(&_impl->dec, &p),
                           "opening the video decoder");
}

bool PhMediaStreamDecoder::openAudio(const AudioConfig &config) {
  close();
  avb_stream_decode_params p = avb_stream_decode_params_default();
  p.is_video = 0;
  p.audio_codec = config.codec == PhMediaAudioCodec::Opus ? AVB_AUDIO_CODEC_OPUS
                                                          : AVB_AUDIO_CODEC_AAC;
  p.extradata = config.extraData.empty() ? nullptr : config.extraData.data();
  p.extradata_size = static_cast<int>(config.extraData.size());
  p.sample_rate = config.sampleRate;
  p.channels = config.channels;
  _impl->isVideo = false;
  return _impl->finishOpen(avb_stream_decoder_open(&_impl->dec, &p),
                           "opening the audio decoder");
}

void PhMediaStreamDecoder::close() {
  if (_impl->dec) {
    avb_stream_decoder_close(_impl->dec);
    _impl->dec = nullptr;
  }
}

bool PhMediaStreamDecoder::isOpen() const { return _impl->dec != nullptr; }

PhMediaStreamResult PhMediaStreamDecoder::send(const uint8_t *data, size_t size,
                                               double ptsSec, bool keyframe) {
  if (!_impl->dec) {
    _impl->error = "the decoder is not open";
    return PhMediaStreamResult::Error;
  }
  avb_encoded_packet pkt{};
  pkt.data = data;
  pkt.size = static_cast<int>(size);
  pkt.pts = -1;
  pkt.dts = -1;
  pkt.duration = -1;
  pkt.pts_sec = ptsSec;
  pkt.keyframe = keyframe ? 1 : 0;
  const avb_result r = avb_stream_decoder_send_packet(_impl->dec, &pkt);
  if (r != AVB_OK)
    _impl->fail("sending a packet");
  return toResult(r);
}

PhMediaStreamResult PhMediaStreamDecoder::send(const PhMediaPacket &packet) {
  if (!_impl->dec) {
    _impl->error = "the decoder is not open";
    return PhMediaStreamResult::Error;
  }
  avb_encoded_packet pkt{};
  pkt.data = packet.data.data();
  pkt.size = static_cast<int>(packet.data.size());
  pkt.pts = packet.pts;
  pkt.dts = packet.dts;
  pkt.duration = packet.duration;
  pkt.time_base_num = 1;
  pkt.time_base_den = packet.timescale;
  pkt.pts_sec = packet.ptsSec();
  pkt.keyframe = packet.keyframe ? 1 : 0;
  const avb_result r = avb_stream_decoder_send_packet(_impl->dec, &pkt);
  if (r != AVB_OK)
    _impl->fail("sending a packet");
  return toResult(r);
}

PhMediaStreamResult PhMediaStreamDecoder::drain() {
  if (!_impl->dec) {
    _impl->error = "the decoder is not open";
    return PhMediaStreamResult::Error;
  }
  const avb_result r = avb_stream_decoder_send_packet(_impl->dec, nullptr);
  if (r != AVB_OK)
    _impl->fail("draining");
  return toResult(r);
}

PhMediaStreamResult
PhMediaStreamDecoder::receiveVideo(std::shared_ptr<PhImage> &out,
                                   double *ptsSec) {
  if (!_impl->dec || !_impl->isVideo) {
    _impl->error = "the decoder is not open for video";
    return PhMediaStreamResult::Error;
  }
  avb_video_frame frame{};
  const avb_result r =
      avb_stream_decoder_receive_video_frame(_impl->dec, &frame);
  if (r != AVB_OK) {
    if (r != AVB_ERROR_AGAIN && r != AVB_ERROR_EOF)
      _impl->fail("receiving a frame");
    return toResult(r);
  }
  std::shared_ptr<PhImage> yuv = phAvbFrameToYuv(frame, _impl->pool);
  if (ptsSec)
    *ptsSec = frame.pts_sec;
  avb_stream_decoder_release_video_frame(_impl->dec, &frame);
  if (!yuv) {
    _impl->error = "the decoder returned a frame that is not CPU NV12";
    return PhMediaStreamResult::Error;
  }
  if (!_impl->rgba) {
    out = std::move(yuv);
    return PhMediaStreamResult::Ok;
  }
  auto rgba = _impl->pool.acquireImage(yuv->width(), yuv->height(),
                                       PhPixelFormat::RGBA8);
  if (!rgba || !phConvertYuvImage(*yuv, *rgba)) {
    _impl->error = "converting the frame to RGBA failed";
    return PhMediaStreamResult::Error;
  }
  out = std::move(rgba);
  return PhMediaStreamResult::Ok;
}

PhMediaStreamResult PhMediaStreamDecoder::receiveAudio(float *out,
                                                       int maxFrames,
                                                       int &frames,
                                                       double *ptsSec) {
  frames = 0;
  if (!_impl->dec || _impl->isVideo) {
    _impl->error = "the decoder is not open for audio";
    return PhMediaStreamResult::Error;
  }
  double pts = -1.0;
  const avb_result r = avb_stream_decoder_receive_audio_f32(
      _impl->dec, out, maxFrames, &frames, &pts);
  if (ptsSec)
    *ptsSec = pts;
  if (r != AVB_OK && r != AVB_ERROR_AGAIN && r != AVB_ERROR_EOF)
    _impl->fail("receiving audio");
  return toResult(r);
}

void PhMediaStreamDecoder::setRgba(bool rgba) { _impl->rgba = rgba; }

bool PhMediaStreamDecoder::reset() {
  if (!_impl->dec)
    return false;
  if (avb_stream_decoder_reset(_impl->dec) == AVB_OK)
    return true;
  _impl->fail("resetting");
  return false;
}

PhMediaStreamInfo PhMediaStreamDecoder::info() const {
  PhMediaStreamInfo result;
  avb_stream_info i{};
  if (!_impl->dec || avb_stream_decoder_get_info(_impl->dec, &i) != AVB_OK)
    return result;
  result.isVideo = i.is_video != 0;
  result.backendName = i.backend_name ? i.backend_name : "";
  result.codecName = i.codec_name ? i.codec_name : "";
  result.width = i.width;
  result.height = i.height;
  result.sampleRate = i.sample_rate;
  result.channels = i.channels;
  if (i.extradata && i.extradata_size > 0)
    result.extraData.assign(i.extradata, i.extradata + i.extradata_size);
  result.timescale = i.time_base_den;
  result.hardware = i.hardware_device != AVB_HW_DEVICE_AUTO;
  return result;
}

std::string PhMediaStreamDecoder::lastError() const { return _impl->error; }
