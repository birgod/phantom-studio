#pragma once

#include <PhOutputResource.hpp>
#include <PhVector.hpp>

class PhAjaOutputResource : public PhOutputResource {
public:
  PhAjaOutputResource();
  ~PhAjaOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override;
  PhGpuTextureFormat surfaceFormat() const override {
    return PhGpuTextureFormat::BGRA8;
  }

  void setChannel(int channel);
  int getChannel() const { return _channel; }

  void setDeviceReference(const std::string &reference);
  const std::string &getDeviceReference() const { return _deviceReference; }
  std::string getDeviceOptions() const;

  void setOutputDestination(const std::string &destination);
  const std::string &getOutputDestination() const {
    return _outputDestination;
  }
  std::string getOutputDestinationOptions() const;

  void setVideoFormat(const std::string &format);
  const std::string &getVideoFormat() const { return _videoFormat; }
  std::string getVideoFormatOptions() const;

  void setPixelFormat(const std::string &format);
  const std::string &getPixelFormat() const { return _pixelFormat; }
  std::string getPixelFormatOptions() const;

  // Compatibility alias for resources saved before outputFormat was named for
  // what it actually controls: the AJA frame-buffer pixel format.
  void setOutputFormat(const std::string &format) { setPixelFormat(format); }
  const std::string &getOutputFormat() const { return _pixelFormat; }

private:
  int _channel = 0;
  std::string _deviceReference = "Auto";
  std::string _outputDestination = "Auto";
  std::string _videoFormat = "Auto";
  std::string _pixelFormat = "Auto";
};
