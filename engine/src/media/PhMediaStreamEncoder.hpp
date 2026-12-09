#pragma once

#include "core/PhColorSpace.hpp"
#include "core/PhImage.hpp"
#include "media/PhMediaStream.hpp"

#include <memory>
#include <optional>
#include <string>

/**
 * @brief Encodes frames or audio into codec packets, without a container
 *
 * One track per encoder. Send input, then receive() until it answers Again:
 * output lags input (hardware encoders are asynchronous), so a send does not
 * mean a packet is ready. flush() ends the stream; receive() then drains it
 * to End.
 *
 * H.264/HEVC come out Annex-B (or length-prefixed) with the parameter sets on
 * every IDR, so a receiver can join at any keyframe; info().extraData holds
 * the avcC/hvcC once the first keyframe is out. AAC is raw with an
 * AudioSpecificConfig, Opus raw with an OpusHead -- the Windows backend has
 * no Opus encoder.
 *
 * Not thread-safe: call one encoder from one thread at a time.
 */
class PH_API PhMediaStreamEncoder {
public:
  struct VideoConfig {
    PhMediaVideoCodec codec = PhMediaVideoCodec::H264;
    int width = 0;
    int height = 0;
    double frameRate = 30.0;
    // Format of the images sendVideo() takes: RGBA8, BGRA8, NV12, or P010
    // for HEVC Main 10 (and only for it).
    PhPixelFormat inputFormat = PhPixelFormat::RGBA8;
    // What the input's colours mean, stated in the stream's VUI. Unset leaves
    // the encoder's own guess, SDR on BT.709 at HD sizes and BT.601 below.
    // With it set, YUV input is taken to be in `yuv`'s matrix and range, and
    // RGB input is converted with them (BT.709 or BT.601 only). HDR is BT.2020
    // with PQ or HLG, from P010 in BT.2020's matrix.
    std::optional<PhColorSpace> color;
    PhYuvEncoding yuv;
    // HEVC: the mastering display and light levels, as SEI on every keyframe.
    std::optional<PhHdrMetadata> hdr;
    int bitrate = 2000000;
    int maxBitrate = 0; // VBR peak, 0 = unset
    PhMediaRateControl rateControl = PhMediaRateControl::Auto;
    PhMediaVideoProfile profile = PhMediaVideoProfile::Auto;
    int gopSize = 0;     // frames between IDR frames, 0 = encoder default
    int maxBFrames = -1; // -1 = encoder default
    // No lookahead or reordering: each frame leaves as soon as it is encoded.
    bool lowLatency = false;
    bool repeatParameterSets = true;
    PhMediaBitstream bitstream = PhMediaBitstream::AnnexB;
    PhMediaHardware hardware = PhMediaHardware::Prefer;
  };

  struct AudioConfig {
    PhMediaAudioCodec codec = PhMediaAudioCodec::AAC;
    int sampleRate = 48000;
    int channels = 2;
    int bitrate = 128000;
  };

  PhMediaStreamEncoder();
  ~PhMediaStreamEncoder();

  PhMediaStreamEncoder(const PhMediaStreamEncoder &) = delete;
  PhMediaStreamEncoder &operator=(const PhMediaStreamEncoder &) = delete;

  bool openVideo(const VideoConfig &config);
  bool openAudio(const AudioConfig &config);
  void close();
  bool isOpen() const;

  // An image of the configured size and inputFormat. Timestamps must increase.
  PhMediaStreamResult sendVideo(const PhImage &image, double ptsSec);
  // Packed rows of the configured size when inputFormat is RGBA8 or BGRA8: a
  // GPU read-back sent where it lies, without being copied into a PhImage.
  PhMediaStreamResult sendVideo(const uint8_t *pixels, int stride,
                                double ptsSec);
  // Interleaved float. The first call's ptsSec starts the stream; later
  // timestamps follow from the sample count.
  PhMediaStreamResult sendAudio(const float *interleaved, int frames,
                                double ptsSec = -1.0);

  PhMediaStreamResult receive(PhMediaPacket &out);

  // The next frame sent becomes an IDR frame (e.g. on an RTCP PLI).
  void requestKeyframe();
  // Change the target bitrate while encoding. False when the encoder cannot.
  bool setBitrate(int bitrate);
  // End of input; receive() then drains to End.
  bool flush();

  PhMediaStreamInfo info() const;
  std::string lastError() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
