#pragma once

#include "core/PhRef.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "cv/PhOpticalFlowProvider.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// How a picture moves from frame to frame (PhOpticalFlow.hpp), as a device:
// "Picture" is the flow in colour (RGB8; the hue the direction, the strength
// how far), "Flow" the flow itself (RG32F, (dx, dy) in its own pixels). A
// Camera Sensor node reads either; Flow Stats measures the flow.
//
// The picture comes from what a Media Player shows (PhMediaPlayback): a
// device with a picture (a webcam, a depth camera's Color), or a media input (a
// movie -- played looped and silent --, an NDI stream, a capture card). The
// flow is found on a thread of this asset's own, between each new frame and
// the last, at `resolution`.
class PH_API PhOpticalFlowResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOpticalFlowResource();
  ~PhOpticalFlowResource() override;

  PhRef<PhResource> source() const;
  void setSource(PhRef<PhResource> source);
  std::string sensor() const;
  void setSensor(const std::string &name);
  bool hasDeviceSource() const;
  std::string sourceOptions() const;
  std::string sensorOptions() const;

  // A dense way's name (phFlowMethods); empty, the first needing no
  // model.
  std::string method() const;
  void setMethod(const std::string &method);
  PhRef<PhResource> model() const;
  void setModel(PhRef<PhResource> model);
  bool methodNeedsModel() const;
  std::string methodOptions() const;
  std::string modelOptions() const;

  PhFlowQuality quality() const;
  void setQuality(PhFlowQuality quality);
  PhFlowModelValues modelValues() const;
  void setModelValues(PhFlowModelValues values);
  int resolution() const;
  void setResolution(int pixels);
  // The motion "Picture" draws in full colour, in the picture's widths.
  float maxMotion() const;
  void setMaxMotion(float widths);
  PhFlowColours colours() const;
  void setColours(PhFlowColours colours);

  // Flows found per second.
  float rate() const;

  // The choices of ways for a property: dense ones, or (`points`) every way
  // (a dense way follows points through its flow). The first is Default,
  // naming the way it stands for.
  static std::string methodOptionsOf(bool points);
  // The model assets the way takes.
  static std::string modelOptionsOf(const std::string &method);
  // A model asset's file.
  static std::string modelFileOf(const PhResource *model);

protected:
  void onEnable() override;
  void onDisable() override;
};
