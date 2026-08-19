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

  PhVector2i defaultResolution() const override { return _resolution; }

  // BGRA because that is what the card takes directly: choosing the layout the
  // device already speaks is the whole of the pixel conversion.
  PhGpuTextureFormat surfaceFormat() const override {
    return PhGpuTextureFormat::BGRA8;
  }

  // Matched against the modes the card actually has -- the nearest it offers
  // wins, because a mode it does not have cannot be opened.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

private:
  PhVector2i _resolution{1920, 1080};
};
