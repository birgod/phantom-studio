#pragma once

#include <audio/PhResample.hpp>
#include <media/PhMediaStreamEncoder.hpp>

#include <cstdint>
#include <string>
#include <vector>

// A canvas and its sound into H.264 + AAC packets, for every protocol this
// plugin serves (HLS, RTMP, RTSP), through the engine's platform encoders.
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
  };

  // What the packets need to be understood: known once the first keyframe
  // carried its SPS/PPS.
  struct Config {
    int width = 0;
    int height = 0;
    double frameRate = 0.0;
    std::vector<uint8_t> avcC;
    int sampleRate = 48000;
    int channels = 2;
    std::vector<uint8_t> audioSpecificConfig;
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

  // Packed RGBA8 of the configured size; ptsSec increasing.
  bool sendVideo(const uint8_t *rgba, int stride, double ptsSec);
  // Interleaved float at any rate and channel count.
  void sendAudio(const float *interleaved, int frames, int channels, int sampleRate);
  void requestKeyframe();
  void finish();

  const Settings &settings() const { return _settings; }
  bool hardware() const { return _hardware; }
  const std::string &lastError() const { return _error; }

private:
  bool open(double ptsSec);
  void pushAudio48k(const float *stereo, int frames);
  void drain();

  Settings _settings;
  Sink &_sink;
  PhMediaStreamEncoder _video;
  PhMediaStreamEncoder _audio;
  bool _open = false;
  bool _failed = false;
  bool _configured = false;
  bool _finished = false;
  bool _hardware = false;
  std::string _error;

  double _audioStart = 0.0;
  int64_t _audioSamples = 0;
  int _inputRate = 0;
  std::vector<PhStreamResampler> _resamplers;
  std::vector<float> _planar[2];
  std::vector<float> _resampled[2];
  std::vector<float> _stereo;
};
