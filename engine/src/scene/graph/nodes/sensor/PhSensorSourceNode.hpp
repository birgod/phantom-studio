#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

class PhSensorServer;

// Source node: claims a sensor device through PhSensorServer (shared across
// nodes and scenes) and puts its newest frames on the pins once per step.
//
// "frames" is the whole PhSensorFrameSet -- what the point cloud and stream
// nodes take, and what keeps colour and depth of one instant together. The
// image pins are the common cameras' streams pulled out of it, for wiring
// straight into image, texture and ML nodes. "received" fires on a step that
// brought new frames; a step without (the sensor is slower than the scene)
// leaves the pins on the last ones.
//
// Which streams to ask for are properties. Changing one while the graph runs
// reconfigures the device in place: the new request is made before the old one
// is released, so the device stays open across it.
class PH_API PhSensorSourceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorSourceNode();
  ~PhSensorSourceNode() override;

  const std::string &device() const;
  void setDevice(const std::string &deviceId);

  bool color() const;
  void setColor(bool enabled);
  bool depth() const;
  void setDepth(bool enabled);
  bool infrared() const;
  void setInfrared(bool enabled);
  // Accelerometer and gyroscope.
  bool motion() const;
  void setMotion(bool enabled);
  // Rangefinders and planar scanners.
  bool range() const;
  void setRange(bool enabled);

  bool alignDepthToColor() const;
  void setAlignDepthToColor(bool align);

  // Image stream profile; 0 = the device's default.
  int width() const;
  void setWidth(int width);
  int height() const;
  void setHeight(int height);
  int fps() const;
  void setFps(int fps);

  // Dependency injection for testing; defaults to the engine's PhSensorServer.
  void setSensorServer(PhSensorServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void requestChanged(const char *property);
};
