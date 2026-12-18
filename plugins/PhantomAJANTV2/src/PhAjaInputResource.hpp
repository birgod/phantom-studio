#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include <video/PhVideoFrame.hpp>

#include <memory>
#include <string>

class PhMediaSource;

class PhAjaInputResource : public PhDeviceResource {
public:
  PhAjaInputResource();
  ~PhAjaInputResource() override;

  PhAjaInputResource(const PhAjaInputResource &) = delete;
  PhAjaInputResource &operator=(const PhAjaInputResource &) = delete;

  void setDeviceReference(const std::string &reference);
  std::string deviceReference() const;
  std::string deviceOptions() const;

  void setChannel(int channel);
  int channel() const;

  void setInputSource(const std::string &source);
  std::string inputSource() const;
  std::string inputSourceOptions() const;

  void setVideoFormat(const std::string &format);
  std::string videoFormat() const;
  std::string videoFormatOptions() const;

  void setPixelFormat(const std::string &format);
  std::string pixelFormat() const;
  std::string pixelFormatOptions() const;

  bool isCapturing() const;
  std::string signal() const;
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);
  std::shared_ptr<PhMediaSource> openSource();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
