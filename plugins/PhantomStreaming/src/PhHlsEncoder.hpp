#pragma once

#include "PhCanvasEncoder.hpp"

#include <memory>
#include <string>

class PhHlsStream;

// An HLS stream as the place a PhCanvasEncoder's packets go.
class PhHlsSink : public PhCanvasEncoder::Sink {
public:
  explicit PhHlsSink(std::shared_ptr<PhHlsStream> stream)
      : _stream(std::move(stream)) {}
  void configure(const PhCanvasEncoder::Config &config) override;
  void video(const PhMediaPacket &packet) override;
  void audio(const PhMediaPacket &packet) override;
  void finish() override;

private:
  std::shared_ptr<PhHlsStream> _stream;
};

// A canvas into an HLS stream: a keyframe at every segment boundary,
// length-prefixed H.264 (HEVC Main 10 for HDR) for fMP4.
class PhHlsEncoder {
public:
  struct Settings {
    int width = 1280;
    int height = 720;
    double frameRate = 30.0;
    int bitrate = 4000000;
    int audioBitrate = 128000;
    double segmentDuration = 2.0;
    bool lowLatency = true; // no B-frames: parts can be cut at any frame
    // HDR (PQ or HLG): frames are RGB10A2 words, encoded HEVC Main 10.
    PhColorSpace color;
    PhHdrMetadata hdr;
  };

  static PhCanvasEncoder::Settings canvasSettings(const Settings &settings);

  PhHlsEncoder(Settings settings, std::shared_ptr<PhHlsStream> stream)
      : _sink(std::move(stream)), _encoder(canvasSettings(settings), _sink) {}

  bool sendVideo(const uint8_t *pixels, int stride, double ptsSec) {
    return _encoder.sendVideo(pixels, stride, ptsSec);
  }
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate) {
    _encoder.sendAudio(interleaved, frames, channels, sampleRate);
  }
  bool takesFrame() { return _encoder.takesFrame(); }
  void finish() { _encoder.finish(); }
  bool hardware() const { return _encoder.hardware(); }
  const std::string &lastError() const { return _encoder.lastError(); }

private:
  PhHlsSink _sink;
  PhCanvasEncoder _encoder;
};
