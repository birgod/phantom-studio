#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Types shared by PhMediaStreamEncoder and PhMediaStreamDecoder: codec
// packets without a container, as network transports (RTP/WebRTC, HLS,
// RTSP, RTMP) send and receive them.

enum class PhMediaVideoCodec : uint8_t { H264, HEVC, VP8, VP9, AV1 };
enum class PhMediaAudioCodec : uint8_t { AAC, Opus };

// How H.264/HEVC NAL units are framed in a packet. Auto (decoding only)
// detects it per packet.
enum class PhMediaBitstream : uint8_t { Auto, AnnexB, LengthPrefixed };

enum class PhMediaRateControl : uint8_t { Auto, CBR, VBR };

enum class PhMediaVideoProfile : uint8_t {
  Auto,
  H264ConstrainedBaseline, // WebRTC's mandatory profile
  H264Baseline,
  H264Main,
  H264High,
  HevcMain,
  HevcMain10, // 10-bit, from P010: HDR video
};

// Whether the codec runs on the GPU / a hardware block. Prefer falls back to
// software where there is none.
enum class PhMediaHardware : uint8_t { Disabled, Prefer, Require };

// One access unit: a video frame or an audio frame.
struct PhMediaPacket {
  std::vector<uint8_t> data;
  // Ticks of 1/timescale: 90000 for video, the sample rate for audio. Audio
  // can start below zero by the encoder's priming (PhMediaStreamInfo::
  // encoderDelay).
  int64_t pts = 0;
  int64_t dts = 0;
  int64_t duration = 0;
  int timescale = 90000;
  bool keyframe = false;

  double ptsSec() const {
    return timescale > 0 ? double(pts) / timescale : 0.0;
  }
};

struct PhMediaStreamInfo {
  bool isVideo = false;
  std::string backendName;
  std::string codecName; // "h264", "aac", ...
  int width = 0;         // decoder: of the last frame
  int height = 0;
  double frameRate = 0.0;
  int sampleRate = 0;
  int channels = 0;
  int encoderDelay = 0; // audio priming samples, 0 when unknown
  PhMediaBitstream bitstream = PhMediaBitstream::Auto;
  // avcC/hvcC (H.264/HEVC, once the first keyframe is out), AudioSpecificConfig
  // (AAC) or OpusHead (Opus). Empty while unknown.
  std::vector<uint8_t> extraData;
  int timescale = 90000;
  bool hardware = false; // the codec runs on hardware
};

// What a send/receive call came to.
enum class PhMediaStreamResult : uint8_t {
  Ok,    // done / an output was returned
  Again, // nothing ready yet: send more input
  End,   // flushed and fully drained
  Error, // see lastError()
};
