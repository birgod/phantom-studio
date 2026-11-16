#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <string>

// A Syphon server as a project resource: what other applications on this
// computer see a canvas as. Like an NDI stream, everything about it is a
// property of the show -- a name and a size -- so none of it is in
// PhOutputBindings.
class PhSyphonOutputResource : public PhOutputResource {
public:
  PhSyphonOutputResource();
  ~PhSyphonOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  // What clients see this called, beside this application's name. Empty means
  // the asset's own name. Syphon names need not be unique; a client tells two
  // of the same name apart by their applications, and not at all within one.
  void setServerName(const std::string &name);
  std::string getServerName() const;

  // The size the shared surface is. The compositor fits the canvas into it.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

private:
  std::string _serverName;
  PhVector2i _resolution{1920, 1080};
};
