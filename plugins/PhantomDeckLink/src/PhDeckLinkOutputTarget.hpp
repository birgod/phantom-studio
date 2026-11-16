#pragma once

#include <output/PhOutputTarget.hpp>

#include <cstdint>
#include <memory>
#include <string>

// One DeckLink output: the composited picture and one audio bus, out of an SDI
// or HDMI port.
//
// Like NDI this has no surface of its own, so it composites into an offscreen
// texture and reads that back as BGRA8. A BGRA signal uses it directly; a YUV
// signal is converted only when the selected card mode requires it.
class PhDeckLinkOutputTarget : public PhOutputTarget {
public:
  // `deviceId` names the card (empty = the first one found) and comes from
  // this machine's binding. The format supplies the exact raster and wire
  // frame rate; width and height are only the legacy Auto-mode preference.
  PhDeckLinkOutputTarget(const std::string &deviceId,
                         const std::string &outputFormat,
                         const std::string &pixelFormat, int preferredWidth,
                         int preferredHeight);
  PhDeckLinkOutputTarget(const std::string &deviceId, int width, int height);
  ~PhDeckLinkOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  void setAudioTap(PhAudioTap *tap) override;
  void setTimecodeSource(
      std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) override;
  std::string describe() const override;

  // How many frames the card has taken off the queue, and how many of those
  // were late or dropped. Together they are what "the card is clocking us"
  // looks like from outside: the first rises on its own once playback starts,
  // and the second stays put while the queue is kept fed.
  uint64_t framesDisplayed() const;
  uint64_t framesLate() const;
  uint64_t sourceFramesPrepared() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
