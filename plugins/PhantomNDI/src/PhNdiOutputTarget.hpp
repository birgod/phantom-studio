#pragma once

#include <output/PhReadbackOutputTarget.hpp>

#include <memory>
#include <string>

// One NDI sender: the composited picture and one audio bus, on the network.
//
// Unlike a window this has no surface of its own, so it composites into an
// offscreen texture and reads that back (PhReadbackOutputTarget) -- which means
// crop, placement and edge blend are already applied to what leaves the
// machine, exactly as they are on a screen.
class PhNdiOutputTarget : public PhReadbackOutputTarget {
public:
  // The stream name receivers see, and the size frames go out at. Both
  // come from the PhNdiOutputResource that built this: they describe the
  // signal, so they belong to the project rather than to one machine.
  PhNdiOutputTarget(const std::string &streamName, int width, int height);
  ~PhNdiOutputTarget() override;

  void setTimecodeSource(
      std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) override;
  std::string describe() const override;

  // Whether an NDI sender can be created at all here (the runtime is present).
  static bool available();

private:
  bool openOutput() override;
  void closeOutput() override;
  void sendVideo(const uint8_t *rgba, int width, int height) override;
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate) override;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
