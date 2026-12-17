#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

class PhAjaOutputResource : public PhOutputResource {
public:
  PhAjaOutputResource();
  ~PhAjaOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override;

  void setChannel(int channel);
  int channel() const { return _channel; }

  void setDeviceReference(const std::string &reference);
  const std::string &deviceReference() const { return _deviceReference; }
  std::string deviceOptions() const;

  void setOutputDestination(const std::string &destination);
  const std::string &outputDestination() const { return _outputDestination; }
  std::string outputDestinationOptions() const;

  void setVideoFormat(const std::string &format);
  const std::string &videoFormat() const { return _videoFormat; }
  std::string videoFormatOptions() const;

  void setPixelFormat(const std::string &format);
  const std::string &pixelFormat() const { return _pixelFormat; }
  std::string pixelFormatOptions() const;

  // Compatibility alias for resources saved before outputFormat was named for
  // what it actually controls: the AJA frame-buffer pixel format.
  void setOutputFormat(const std::string &format) { setPixelFormat(format); }
  const std::string &outputFormat() const { return _pixelFormat; }

private:
  int _channel = 0;
  std::string _deviceReference = "Auto";
  std::string _outputDestination = "Auto";
  std::string _videoFormat = "Auto";
  std::string _pixelFormat = "Auto";
};
