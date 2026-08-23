#pragma once

#include <PhMediaResource.hpp>
#include <PhVideoFrame.hpp>

#include <memory>
#include <string>

class PhAjaInputResource : public PhMediaResource {
public:
  PhAjaInputResource();
  ~PhAjaInputResource() override;

  PhAjaInputResource(const PhAjaInputResource &) = delete;
  PhAjaInputResource &operator=(const PhAjaInputResource &) = delete;

  void setDeviceReference(const std::string &reference);
  std::string getDeviceReference() const;
  std::string getDeviceListStr() const;

  void setChannel(int channel);
  int getChannel() const;

  void setInputSource(const std::string &source);
  std::string getInputSource() const;
  std::string getInputSourceOptions() const;

  void setVideoFormat(const std::string &format);
  std::string getVideoFormat() const;
  std::string getVideoFormatOptions() const;

  void setPixelFormat(const std::string &format);
  std::string getPixelFormat() const;
  std::string getPixelFormatOptions() const;

  bool isCapturing() const;
  std::string getSignal() const;
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);
  std::shared_ptr<PhMediaSource> openSource() override;

  // A capture: a card has only "now", nothing to seek to.
  bool isPositioned() const override { return false; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
