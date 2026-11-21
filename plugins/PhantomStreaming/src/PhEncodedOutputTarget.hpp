#pragma once

#include "PhCanvasEncoder.hpp"

#include <output/PhOutputTarget.hpp>

#include <atomic>
#include <memory>
#include <string>

// What every output of this plugin shares: the picture composited into an
// offscreen texture and read back, one audio bus, both encoded by a
// PhCanvasEncoder on a sender thread, and the packets handed to a protocol's
// sink. A protocol supplies the sink and says when it wants pictures.
//
// Subclasses call close() in their own destructor: closing reaches back into
// their sink.
class PhEncodedOutputTarget : public PhOutputTarget {
public:
  explicit PhEncodedOutputTarget(PhCanvasEncoder::Settings settings);
  ~PhEncodedOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() final;
  void close() final;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) final;
  void setFrameRate(PhFrameRatio ratio) final;
  void setAudioTap(PhAudioTap *tap) final;

protected:
  // Main thread, at open: false with `error` keeps the output closed.
  virtual bool openSink(std::string &error) = 0;
  // Where packets go; valid between openSink() and closeSink().
  virtual PhCanvasEncoder::Sink &sink() = 0;
  // After the sender thread stopped and the encoder flushed into the sink.
  virtual void closeSink() = 0;
  // Whether anyone takes pictures now (a client is connected). Nothing is
  // composited or encoded while this is false.
  virtual bool wanted() const { return true; }

  // The next frame becomes a keyframe: a client that just started needs one.
  // Any thread.
  void requestKeyframe() { _keyframe = true; }
  const PhCanvasEncoder::Settings &settings() const { return _settings; }

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  PhCanvasEncoder::Settings _settings;
  std::atomic<bool> _keyframe{false};
};
