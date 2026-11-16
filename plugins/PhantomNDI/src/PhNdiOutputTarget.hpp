#pragma once

#include <output/PhOutputTarget.hpp>

#include <memory>
#include <string>

// One NDI sender: the composited picture and one audio bus, on the network.
//
// Unlike a window this has no surface of its own, so it composites into an
// offscreen texture and reads that back -- which means crop, placement and edge
// blend are already applied to what leaves the machine, exactly as they are on
// a screen.
class PhNdiOutputTarget : public PhOutputTarget {
public:
  // The stream name receivers see, and the size frames go out at. Both
  // come from the PhNdiOutputResource that built this: they describe the
  // signal, so they belong to the project rather than to one machine.
  PhNdiOutputTarget(const std::string &streamName, int width, int height);
  ~PhNdiOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  void setFrameRate(PhFrameRatio ratio) override;
  void setAudioTap(PhAudioTap *tap) override;
  void setTimecodeSource(
      std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) override;
  std::string describe() const override;

  // Whether an NDI sender can be created at all here (the runtime is present).
  static bool available();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
