#pragma once

#include <output/PhReadbackOutputTarget.hpp>
#include "PhCanvasEncoder.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// What every output of this plugin shares beyond the engine's readback: the
// picture and the sound encoded by a PhCanvasEncoder on the sender thread,
// and the packets handed to a protocol's sink. A protocol supplies the sink
// and says when it wants pictures (wanted()).
//
// Subclasses call close() in their own destructor: closing reaches back into
// their sink.
class PhEncodedOutputTarget : public PhReadbackOutputTarget {
public:
  explicit PhEncodedOutputTarget(PhCanvasEncoder::Settings settings);
  ~PhEncodedOutputTarget() override;

protected:
  // Main thread, at open: false with `error` keeps the output closed.
  virtual bool openSink(std::string &error) = 0;
  // Where packets go; valid between openSink() and closeSink().
  virtual PhCanvasEncoder::Sink &sink() = 0;
  // After the sender thread stopped and the encoder flushed into the sink.
  virtual void closeSink() = 0;

  // Whether the protocol carries HEVC Main 10, and so HDR. Only HLS does;
  // the others send SDR whatever the device asks for.
  virtual bool protocolCarriesHdr() const { return false; }

  // Sender thread: when a frame reaching the encoder `seconds` after open is
  // to be shown, rising from one to the next; nothing leaves the frame out. A
  // live stream shows it as it comes.
  virtual std::optional<double> frameTime(double seconds, double frameRate) {
    (void)frameRate;
    return seconds;
  }
  // Sender thread: a frame could not be encoded.
  virtual void encodingFailed(const std::string &why) { (void)why; }

  // Sender thread: the encoder does not keep up, and a frame was left out.
  virtual void frameLeftOut() {}

  // Seconds since open, standing still from close() on: emptying the encoder
  // takes a while that is no part of what was sent.
  double timeline() const;
  // Frames since open that were not sent, wherever they were given up on.
  uint64_t missedFrames() const { return droppedFrames() + _leftOut; }

  // The next frame becomes a keyframe: a client that just started needs one.
  // Any thread.
  void requestKeyframe() { _keyframe = true; }
  const PhCanvasEncoder::Settings &settings() const { return _settings; }

private:
  bool openOutput() final;
  void closeOutput() final;
  bool carriesHdr() const final { return _hdr; }
  void sendVideo(const uint8_t *pixels, int width, int height) final;
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate) final;

  PhCanvasEncoder::Settings _settings;
  // Decided at open: the protocol carries HDR, one is asked for, and the
  // machine can encode it.
  bool _hdr = false;
  std::unique_ptr<PhCanvasEncoder>
      _encoder; // sender thread, made at the first frame
  std::atomic<bool> _keyframe{false};
  std::atomic<uint64_t> _leftOut{0};
  std::optional<double> _closedAt; // main thread, the sender being gone
};
