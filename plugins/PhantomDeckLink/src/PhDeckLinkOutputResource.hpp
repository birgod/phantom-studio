#pragma once

#include <PhOutputResource.hpp>
#include <PhVector.hpp>

// A DeckLink port as a project resource.
//
// The signal is here; the card is not. Which piece of hardware fills this role
// is what PhOutputBindings answers for the machine it runs on, so a show
// authored on one rig opens on another without pointing at a card that is not
// there.
class PhDeckLinkOutputResource : public PhOutputResource {
public:
  PhDeckLinkOutputResource();
  ~PhDeckLinkOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override;

  // The compositor and GPU readback use BGRA. BGRA output takes that data
  // directly; optional YUV output converts it before writing the card buffer.
  PhGpuTextureFormat surfaceFormat() const override {
    return PhGpuTextureFormat::BGRA8;
  }

  void setDeviceName(const std::string &name);
  const std::string &getDeviceName() const { return _deviceName; }
  std::string getDeviceOptions() const;

  void setOutputFormat(const std::string &format);
  const std::string &getOutputFormat() const { return _outputFormat; }
  std::string getOutputFormatOptions() const;

  void setPixelFormat(const std::string &format);
  const std::string &getPixelFormat() const { return _pixelFormat; }
  std::string getPixelFormatOptions() const;

  // Compatibility for projects authored before the output mode supplied the
  // raster. It is only the Auto-mode preference now and is hidden in the UI.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

private:
  std::string _deviceName = "Auto";
  std::string _outputFormat = "Auto";
  std::string _pixelFormat = "Auto";
  PhVector2i _resolution{1920, 1080};
};
