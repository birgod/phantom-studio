#pragma once

#include <PhOutputResource.hpp>
#include <PhVector.hpp>

class PhAjaOutputResource : public PhOutputResource {
public:
  PhAjaOutputResource();
  ~PhAjaOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }
  PhGpuTextureFormat surfaceFormat() const override {
    return PhGpuTextureFormat::BGRA8;
  }

  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

  void setChannel(int channel);
  int getChannel() const { return _channel; }

private:
  PhVector2i _resolution{1920, 1080};
  int _channel = 0;
};
