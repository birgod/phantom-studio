#pragma once

#include <PhOutputTarget.hpp>
#include <memory>

// One DeckLink output: the composited picture and one audio bus, out of an SDI
// or HDMI port.
//
// Like NDI this has no surface of its own, so it composites into an offscreen
// texture and reads that back -- but into a BGRA8 one, because that is a pixel
// format the card takes directly. Choosing the compositor's target format is
// the whole conversion step.
class PhDeckLinkOutputTarget : public PhOutputTarget {
public:
  explicit PhDeckLinkOutputTarget(const PhOutputTargetParams &params);
  ~PhDeckLinkOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhLayerCompositor &compositor,
               const std::vector<PhCompositeLayer> &layers) override;
  void setAudioTap(PhAudioTap *tap) override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
