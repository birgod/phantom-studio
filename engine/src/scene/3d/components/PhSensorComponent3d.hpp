#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhPointCloudDraw3d.hpp"

#include <memory>
#include <string>

class PhMesh3dResource;
class PhPointCloudResource;
class PhSensorSourceResource;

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
//   surface       triangles, lit in their measured colours (a SLAM's Surface)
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
  void renderSurface(const PhRender3dContext &context,
                     const PhMesh3dResource &mesh, const PhMatrix4f &model);

public:
  PhSensorComponent3d();
  ~PhSensorComponent3d() override;

  PhSensorComponent3d(const PhSensorComponent3d &) = delete;
  PhSensorComponent3d &operator=(const PhSensorComponent3d &) = delete;

  PhRef<PhSensorSourceResource> device() const;

  void setDevice(PhRef<PhSensorSourceResource> device);

  // Show only this sensor of the device, by name; empty shows them all.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string sensorOptions() const;

  bool showPoints() const;
  void setShowPoints(bool show);
  // Every stride-th depth pixel in each direction becomes a point.
  int stride() const;
  void setStride(int stride);
  // Depth readings beyond this are left out; 0 = the sensor's own range.
  float maxDepth() const;
  void setMaxDepth(float metres);
  // In pixels or metres, as the size unit says.
  float pointSize() const;
  void setPointSize(float size);
  PhPointSizeUnit sizeUnit() const;
  void setSizeUnit(PhPointSizeUnit unit);
  PhPointShape pointShape() const;
  void setPointShape(PhPointShape shape);
  // Eye-dome lighting over the picture while the points are in view
  // (PhPointCloudRendererComponent3d::setEyeDome).
  float eyeDome() const;
  void setEyeDome(float strength);
  float eyeDomeRadius() const;
  void setEyeDomeRadius(float pixels);
  // Whether the points and surfaces stop light
  // (PhPointCloudRendererComponent3d::setCastShadows).
  bool castShadows() const;
  void setCastShadows(bool castShadows);
  PhPointCloudColorMode colorMode() const;
  void setColorMode(PhPointCloudColorMode mode);
  PhColor constantColor() const;
  void setConstantColor(const PhColor &color);

  bool showFrustums() const;
  void setShowFrustums(bool show);
  // How far out a frustum is drawn, in metres.
  float frustumDepth() const;
  void setFrustumDepth(float metres);

  bool showActuators() const;
  void setShowActuators(bool show);
  // How big an actuator is drawn: a servo's arc radius, in metres.
  float actuatorSize() const;
  void setActuatorSize(float metres);

  // Points shown now, over every sensor.
  uint32_t pointCount() const;

  // The points of the first sensor that shows any, and where they are on the
  // node. Null when none does.
  struct ShownPoints {
    std::shared_ptr<PhPointCloudResource> cloud;
    PhMatrix4f toNode = PhMatrix4f::Identity();
  };
  ShownPoints shownPoints() const;

  bool hasLiveContent() const override;
  void render3d(const PhRender3dContext &context) override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  uint64_t depthSignature() const override;
  PhAABB worldBounds() const override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStop() override;
  void onUpdateContent() override;
};
