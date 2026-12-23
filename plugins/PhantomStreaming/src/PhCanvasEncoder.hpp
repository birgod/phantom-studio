#pragma once

#include <audio/PhResample.hpp>
#include <core/PhImage.hpp>
#include <media/PhMediaStreamEncoder.hpp>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// A canvas and its sound into H.264 + AAC packets, for every protocol this
// plugin serves (HLS, RTMP, RTSP), through the engine's platform encoders.
// An HDR picture (PQ or HLG) goes out HEVC Main 10 instead, which only HLS
// carries.
//
// Audio is always a track: AAC 48 kHz stereo. Where no sound comes in, or it
// stops, silence fills it up to the picture's time -- a player waits for both
// tracks, and an audio track that goes quiet in the data stalls the picture.
//
// One thread at a time (the output's sender thread).
class PhCanvasEncoder {
public:
  struct Settings {
    int width = 1280;
    int height = 720;
    double frameRate = 30.0;
    int bitrate = 4000000;
    int audioBitrate = 128000;
    double keyframeInterval = 2.0; // seconds
    bool lowLatency = true;        // no B-frames
    PhMediaVideoProfile profile = PhMediaVideoProfile::H264High;
    PhMediaBitstream bitstream = PhMediaBitstream::LengthPrefixed;
    bool repeatParameterSets = false;
    // SDR is H.264 (`profile`) from RGBA8. PQ or HLG on BT.2020 is HEVC
    // Main 10 from RGB10A2 words, made P010 here; `hdr` rides along as SEI.
    PhColorSpace color;
    PhHdrMetadata hdr;
  };

  // What the packets need to be understood: known once the first keyframe
  // carried its parameter sets.
  struct Config {
    int width = 0;
    int height = 0;
    double frameRate = 0.0;
    PhMediaVideoCodec codec = PhMediaVideoCodec::H264;
    // avcC for H.264, hvcC for HEVC.
    std::vector<uint8_t> videoConfig;
    PhColorSpace color;
    PhHdrMetadata hdr;
    int sampleRate = 48000;
    int channels = 2;
    std::vector<uint8_t> audioSpecificConfig;
    int audioDelay = 0; // samples of priming before the first one sent
  };

  class Sink {
  public:
    virtual ~Sink() = default;
    virtual void configure(const Config &config) = 0;
    // Video ticks are 1/90000 s, audio ones samples; both from the same
    // origin (the first frame's ptsSec).
    virtual void video(const PhMediaPacket &packet) = 0;
    virtual void audio(const PhMediaPacket &packet) = 0;
    virtual void finish() {}
  };

  PhCanvasEncoder(Settings settings, Sink &sink);

  // Whether this machine encodes HEVC Main 10 at that size: an encoder is
  // opened and closed again. `error` says why not.
  static bool canEncodeHdr(int width, int height, std::string *error = nullptr);

  // Pixels of the configured size, ptsSec increasing: packed RGBA8, or
  // RGB10A2 words (R in the low bits) in `color` when that is HDR. True also
  // when the frame was left out (leftOut()).
  bool sendVideo(const uint8_t *pixels, int stride, double ptsSec);
  // Interleaved float at any rate and channel count.
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate);
  void requestKeyframe();
  void finish();

  const Settings &settings() const { return _settings; }
  bool hardware() const { return _hardware; }
  // Frames sent and not come out yet, and how many there may be. A platform's
  // encoder queues whatever it is given, whole frames, without an end: one that
  // is slower than the pictures would fill the memory.
  size_t waiting() const { return _waiting.size(); }
  size_t mostWaiting() const;
  // Whether a frame sent now is encoded rather than left out: for a sender
  // that would sooner wait. Hands on what has come out.
  bool takesFrame();
  // Frames not encoded because that many were waiting.
  uint64_t leftOut() const { return _leftOut; }
  const std::string &lastError() const { return _error; }

private:
  bool open(double ptsSec);
  void pushAudio48k(const float *stereo, int frames);
  void deliverVideo(const PhMediaPacket &packet);
  void deliverAudio(PhMediaPacket &packet);
  void drain();
  bool hdr() const { return _settings.color.isHdr(); }

  Settings _settings;
  PhImage _p010; // HDR: the frame as the encoder takes it
  Sink &_sink;
  PhMediaStreamEncoder _video;
  PhMediaStreamEncoder _audio;
  bool _open = false;
  bool _failed = false;
  bool _configured = false;
  // Sound that came out before the first picture did: a video encoder takes
  // longer to give up its first packet, and the sink knows nothing until then.
  std::deque<PhMediaPacket> _earlyAudio;
  bool _finished = false;
  bool _hardware = false;
  std::string _error;

  // By time rather than by count: an encoder may drop a frame itself.
  std::deque<double> _waiting;
  uint64_t _leftOut = 0;
  // The encoder counts frames from one keyframe to the next; with some left
  // out that is too long a time, and one is asked for when it is due.
  double _keyframeDue = 0.0;
  bool _keyframeLate = false;

  double _audioStart = 0.0;
  int64_t _audioSamples = 0;
  PhStereoResampler _toStereo{48000};
  std::vector<float> _stereo;
};
