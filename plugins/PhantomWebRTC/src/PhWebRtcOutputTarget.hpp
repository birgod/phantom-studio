#pragma once

#include "PhWebRtcBroadcast.hpp"

#include <output/PhOutputTarget.hpp>

#include <memory>
#include <string>

// One WHEP stream: the composited picture and one audio bus, encoded once and
// sent to every viewer.
//
// Like NDI's sender it has no surface of its own, so it composites into an
// offscreen texture and reads that back; the encoding and the sending happen
// on a sender thread, never on the one that composites.
class PhWebRtcOutputTarget : public PhOutputTarget {
public:
  PhWebRtcOutputTarget(std::string streamName, uint16_t port,
                       PhWebRtcBroadcast::Settings settings);
  ~PhWebRtcOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  void setFrameRate(PhFrameRatio ratio) override;
  void setAudioTap(PhAudioTap *tap) override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
