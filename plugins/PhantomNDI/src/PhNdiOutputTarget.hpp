#pragma once

#include <PhOutputTarget.hpp>
#include <memory>

// One NDI sender: the composited picture and one audio bus, on the network.
//
// Unlike a window this has no surface of its own, so it composites into an
// offscreen texture and reads that back -- which means crop, placement and edge
// blend are already applied to what leaves the machine, exactly as they are on
// a screen.
class PhNdiOutputTarget : public PhOutputTarget {
public:
  explicit PhNdiOutputTarget(const PhOutputTargetParams &params);
  ~PhNdiOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhLayerCompositor &compositor,
               const std::vector<PhCompositeLayer> &layers) override;
  void setFrameRate(PhFrameRatio ratio) override;
  void setAudioTap(PhAudioTap *tap) override;
  std::string describe() const override;

  // Whether an NDI sender can be created at all here (the runtime is present).
  static bool available();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
