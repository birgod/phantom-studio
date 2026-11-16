#pragma once

#include <output/PhOutputTarget.hpp>

#include <cstdint>
#include <memory>
#include <string>

// One AJA SDI/HDMI output, paced by the card's AutoCirculate queue.
class PhAjaOutputTarget : public PhOutputTarget {
public:
  PhAjaOutputTarget(const std::string &deviceReference, int legacyChannel,
                    const std::string &outputDestination,
                    const std::string &videoFormat,
                    const std::string &pixelFormat);
  ~PhAjaOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  void setAudioTap(PhAudioTap *tap) override;
  void setTimecodeSource(
      std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) override;
  std::string describe() const override;

  uint64_t framesTransferred() const;
  uint64_t transferFailures() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
