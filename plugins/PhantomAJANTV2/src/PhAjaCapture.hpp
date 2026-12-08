#pragma once

#include <media/PhMediaSource.hpp>
#include <video/PhVideoFrame.hpp>
#include "PhAjaApi.hpp"

#include <memory>

// One SDI input channel captured through AJA AutoCirculate.
class PhAjaCapture : public PhMediaSource {
public:
  PhAjaCapture();
  ~PhAjaCapture() override;

  PhAjaCapture(const PhAjaCapture &) = delete;
  PhAjaCapture &operator=(const PhAjaCapture &) = delete;

  void setDeviceReference(const std::string &reference);
  const std::string &deviceReference() const;
  void setChannel(int channel);
  int channel() const;
  void setInputSource(const std::string &source);
  void setVideoFormat(const std::string &format);
  void setPixelFormat(const std::string &format);

  bool open() override;
  void close() override;
  bool isOpen() const override;
  std::string describeSignal() const;

  uint64_t frameCount() const override;
  PhVideoFrame acquireFrame() override;
  // An 8-bit YCbCr signal is then handed on as UYVY, for the GPU to convert.
  void setAcceptCompressedVideo(bool accept) override;
  int readAudio(float *out, int frames, int channels) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

std::vector<PhAjaDeviceInfo> phAjaInputDevices();
