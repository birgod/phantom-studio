#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <string>

// An NDI sender as a project resource.
//
// The mirror of PhNdiInputResource, and the same two levels: a resource that
// says what the signal is, and consumers -- here output nodes in a 2D scene --
// that point at it. Everything here is a property of the show, which is why
// none of it is in PhOutputBindings: a stream keeps its name and its size
// wherever the project is opened.
class PhNdiOutputResource : public PhOutputResource {
public:
  PhNdiOutputResource();
  ~PhNdiOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  // What receivers see this called. Empty means the asset's own name, so a
  // stream is named by naming the asset and nothing has to be typed twice.
  void setStreamName(const std::string &name);
  std::string getStreamName() const;

  // The size frames go out at. Not the surface's: a 4K canvas may legitimately
  // be sent at 1080, and the compositor scales into whatever this asks for.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

private:
  std::string _streamName;
  PhVector2i _resolution{1920, 1080};
};
