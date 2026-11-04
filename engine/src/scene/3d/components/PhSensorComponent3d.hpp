#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhPointCloudDraw3d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhLidarCameraCalibratorResource;
class PhDeviceResource;

// Places a device in a 3D scene and shows what it measures, and where its
// actuators are told to go, live.
//
// The node is the device: it looks down the node's +z like a camera node, and
// each sensor sits at its pose on the device (PhSensor::toDevice), so moving
// the node moves the measurements with it -- mount it under a robot's link and
// the points land where the robot sees them. Actuators sit at theirs
// (PhActuator::toDevice) the same way.
//
// What is shown is whatever views a sensor's kind offers (PhSensor.hpp), so a
// kind a plugin adds is shown here too:
//   points        Depth (coloured by the registered colour image when there
//                 is one, or by the colour mode chosen here), LaserScan and
//                 PointCloud returns, the point a Range beam hit
//   camera model  the field of view, as a frustum (Camera, Depth; editor only)
//   beam          a line along it (Range; editor only)
//   Actuators     each one's travel, its command and what it measured
//                 (PhActuatorGlyph; editor only)
//
// Like every user of the device, this keeps it streaming while it is loaded.
class PH_API PhSensorComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void renderActuators(const PhEditorDrawContext &context,
                       const PhMatrix4f &world);

public:
  PhSensorComponent3d();
  ~PhSensorComponent3d() override;

  PhSensorComponent3d(const PhSensorComponent3d &) = delete;
  PhSensorComponent3d &operator=(const PhSensorComponent3d &) = delete;

  PhSharedRef<PhDeviceResource> getDevice() const;

  // Where the card's commands take their answer. Nothing follows it by itself.
  PhSharedRef<PhLidarCameraCalibratorResource> getCameraCalibrator() const;
  void
  setCameraCalibrator(PhSharedRef<PhLidarCameraCalibratorResource> calibrator);
  void setDevice(PhSharedRef<PhDeviceResource> device);

  // Show only this sensor of the device, by name; empty shows them all.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  bool getShowPoints() const;
  void setShowPoints(bool show);
  // Every stride-th depth pixel in each direction becomes a point.
  int getStride() const;
  void setStride(int stride);
  // Depth readings beyond this are left out; 0 = the sensor's own range.
  float getMaxDepth() const;
  void setMaxDepth(float metres);
  float getPointSize() const;
  void setPointSize(float pixels);
  PhPointCloudColorMode getColorMode() const;
  void setColorMode(PhPointCloudColorMode mode);
  PhColor getConstantColor() const;
  void setConstantColor(const PhColor &color);

  bool getShowFrustums() const;
  void setShowFrustums(bool show);
  // How far out a frustum is drawn, in metres.
  float getFrustumDepth() const;
  void setFrustumDepth(float metres);

  bool getShowActuators() const;
  void setShowActuators(bool show);
  // How big an actuator is drawn: a servo's arc radius, in metres.
  float getActuatorSize() const;
  void setActuatorSize(float metres);

  // Points shown now, over every sensor.
  uint32_t getPointCount() const;

  bool hasLiveContent() const override;
  void render3d(const PhRender3dContext &context) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStop() override;
  void onUpdateContent() override;
};
