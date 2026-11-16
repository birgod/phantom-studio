#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <string>

// A Spout sender as a project resource: what other applications on this
// computer see a canvas as. Like an NDI stream, everything about it is a
// property of the show -- a name and a size -- so none of it is in
// PhOutputBindings.
class PhSpoutOutputResource : public PhOutputResource {
public:
  PhSpoutOutputResource();
  ~PhSpoutOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  // What receivers see this called. Empty means the asset's own name. A
  // sender of that name already running elsewhere makes this one "<name>_1":
  // Spout's rule, not ours, and describe() says which it got.
  void setSenderName(const std::string &name);
  std::string getSenderName() const;

  // The size the shared texture is. The compositor fits the canvas into it.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

private:
  std::string _senderName;
  PhVector2i _resolution{1920, 1080};
};
