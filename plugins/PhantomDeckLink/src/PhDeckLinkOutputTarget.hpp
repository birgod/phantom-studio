#pragma once

#include <PhOutputTarget.hpp>
#include <cstdint>
#include <memory>
#include <string>

// One DeckLink output: the composited picture and one audio bus, out of an SDI
// or HDMI port.
//
// Like NDI this has no surface of its own, so it composites into an offscreen
// texture and reads that back -- but into a BGRA8 one, because that is a pixel
// format the card takes directly. Choosing the compositor's target format is
// the whole conversion step.
class PhDeckLinkOutputTarget : public PhOutputTarget {
public:
  // `deviceId` names the card (empty = the first one found) and comes from
  // this machine's binding; the size is the signal the project asks for,
  // matched against the modes the card actually has.
  PhDeckLinkOutputTarget(const std::string &deviceId, int width, int height);
  ~PhDeckLinkOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhLayerCompositor &compositor,
               const std::vector<PhCompositeLayer> &layers) override;
  void setAudioTap(PhAudioTap *tap) override;
  std::string describe() const override;

  // How many frames the card has taken off the queue, and how many of those
  // were late or dropped. Together they are what "the card is clocking us"
  // looks like from outside: the first rises on its own once playback starts,
  // and the second stays put while the queue is kept fed.
  uint64_t framesDisplayed() const;
  uint64_t framesLate() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
