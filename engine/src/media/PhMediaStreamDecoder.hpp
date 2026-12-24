#pragma once

#include "media/PhMediaStream.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;

/**
 * @brief Decodes codec packets into frames or audio, without a container
 *
 * One track per decoder; send a packet, then receive until Again. H.264/HEVC
 * packets are dropped until a keyframe with known parameter sets arrives --
 * after open and after reset(), which is what to call on packet loss before
 * asking the sender for a keyframe. The frame size can change mid-stream:
 * read it from every image.
 *
 * Video arrives as NV12 PhImages carrying their YUV encoding (the form a
 * texture takes; PhImageOps::convert expands it), or RGBA8 when asked for.
 *
 * Not thread-safe: call one decoder from one thread at a time.
 */
class PH_API PhMediaStreamDecoder {
public:
  struct VideoConfig {
    PhMediaVideoCodec codec = PhMediaVideoCodec::H264;
    // Optional avcC/hvcC or Annex-B parameter sets (SDP sprop-parameter-sets);
    // in-band ones are picked up as they arrive.
    std::vector<uint8_t> extraData;
    PhMediaBitstream bitstream = PhMediaBitstream::Auto;
    // Emit each frame as soon as it is decoded (streams without B-frames).
    bool lowLatency = false;
    bool rgba = false; // RGBA8 instead of NV12
    PhMediaHardware hardware = PhMediaHardware::Prefer;
  };

  struct AudioConfig {
    PhMediaAudioCodec codec = PhMediaAudioCodec::AAC;
    // AudioSpecificConfig (AAC; or give sampleRate/channels) or OpusHead
    // (Opus, optional).
    std::vector<uint8_t> extraData;
    int sampleRate = 0;
    int channels = 0;
  };

  PhMediaStreamDecoder();
  ~PhMediaStreamDecoder();

  PhMediaStreamDecoder(const PhMediaStreamDecoder &) = delete;
  PhMediaStreamDecoder &operator=(const PhMediaStreamDecoder &) = delete;

  bool openVideo(const VideoConfig &config);
  bool openAudio(const AudioConfig &config);
  void close();
  bool isOpen() const;

  // ptsSec < 0 when unknown.
  PhMediaStreamResult send(const uint8_t *data, size_t size, double ptsSec,
                           bool keyframe = false);
  PhMediaStreamResult send(const PhMediaPacket &packet);
  // End of input; receive then drains to End.
  PhMediaStreamResult drain();

  PhMediaStreamResult receiveVideo(std::shared_ptr<PhImage> &out,
                                   double *ptsSec = nullptr);
  // Up to maxFrames interleaved float frames at info().sampleRate/channels.
  PhMediaStreamResult receiveAudio(float *out, int maxFrames, int &frames,
                                   double *ptsSec = nullptr);

  // RGBA8 instead of NV12, from the next picture received on
  // (VideoConfig::rgba).
  void setRgba(bool rgba);

  // Drop buffered input and output and wait for the next keyframe.
  bool reset();

  PhMediaStreamInfo info() const;
  std::string lastError() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
