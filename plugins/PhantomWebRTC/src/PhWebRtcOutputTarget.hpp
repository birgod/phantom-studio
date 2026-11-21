#pragma once

#include "PhWebRtcBroadcast.hpp"

#include <output/PhReadbackOutputTarget.hpp>

#include <memory>
#include <string>

// One WHEP stream: the composited picture and one audio bus, encoded once and
// sent to every viewer. Composited and read back only while someone watches;
// encoded and sent on the readback's sender thread.
class PhWebRtcOutputTarget : public PhReadbackOutputTarget {
public:
  PhWebRtcOutputTarget(std::string streamName, uint16_t port,
                       PhWebRtcBroadcast::Settings settings);
  ~PhWebRtcOutputTarget() override;

  std::string describe() const override;

private:
  bool openOutput() override;
  void closeOutput() override;
  void sendVideo(const uint8_t *rgba, int width, int height) override;
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate) override;
  bool wanted() const override;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
