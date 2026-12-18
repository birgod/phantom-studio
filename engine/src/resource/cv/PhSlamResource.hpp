#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <map>
#include <memory>
#include <string>

class PhModelResource;

// A moving depth camera mapping where it goes while finding where it is in
// that map (PhSlam.hpp): the way of doing it comes from a provider (RTAB-Map),
// the map is built here (PhSlamMap).
//
// Sensors: "Pose" (the camera in the map, scene axes), "Map" (one point per
// voxel, coloured as seen), "Path" (where the keyframes were taken) and
// "Occupancy" (where on the floor a robot can go, PhOccupancyGrid.hpp), and
// with `surface` on, "Surface" (the map as triangles, PhTsdfVolume), with
// `roomPlanes` on, "Room" (its floor, walls and ceiling, PhRoomPlanes), and
// with a `classModel`, "Classes" (the map coloured by what each voxel is) and
// "Objects" (the things in the map, each with its class and box). All
// are in the map's frame, which starts where the camera started (its
// up turned to gravity when there is an IMU). Shown under a node, that node
// is the map's origin.
class PH_API PhSlamResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSlamResource();
  ~PhSlamResource() override;

  // The depth camera: a camera, or a Depth Filter in front of one.
  PhRef<PhSensorSourceResource> camera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  // Its depth sensor; empty, its first.
  const std::string &depthSensor() const;
  void setDepthSensor(const std::string &name);
  std::string depthSensorOptions() const;
  // Where the IMU is: a device of its own, or empty for the camera's (or,
  // behind a Depth Filter, the camera the filter reads).
  PhRef<PhSensorSourceResource> imuSource() const;
  void setImuSource(PhRef<PhSensorSourceResource> source);
  // Its IMU sensor; empty, its first.
  const std::string &imuSensor() const;
  void setImuSensor(const std::string &name);
  std::string imuSensorOptions() const;
  bool useImu() const;
  void setUseImu(bool use);

  // Where the robot's legs or wheels say it is: a Pose sensor (a ROS
  // Device's Odometry), its base in its own odometry frame, scene axes. What
  // a way of mapping may use to guess each step and to carry on where it
  // cannot see. Empty: none.
  PhRef<PhSensorSourceResource> odometrySource() const;
  void setOdometrySource(PhRef<PhSensorSourceResource> source);
  const std::string &odometrySensor() const;
  void setOdometrySensor(const std::string &name);
  std::string odometrySensorOptions() const;
  // Where the camera sits on the robot's base: metres, and degrees as the
  // editor shows a node's rotation, in the base's scene axes (its forward
  // +z, its up +y).
  PhVector3f cameraOnRobot() const;
  void setCameraOnRobot(PhVector3f position);
  PhVector3f cameraOnRobotRotation() const;
  void setCameraOnRobotRotation(PhVector3f degrees);

  // One of the ways the providers offer (PhSlamMethod::name); empty, the
  // first.
  const std::string &method() const;
  void setMethod(const std::string &method);
  std::string methodOptions() const;
  // A map saved before, to start from; empty starts a new one.
  const std::string &mapFile() const;
  void setMapFile(const std::string &path);
  // With a map file: find where the camera is in it and follow, adding
  // nothing.
  bool localizeOnly() const;
  void setLocalizeOnly(bool on);

  // The provider's own settings by its names (RTAB-Map's
  // "Odom/ImageDecimation"), for what only one way has.
  std::map<std::string, std::string> options() const;
  void setOptions(const std::map<std::string, std::string> &options);

  float maxDepth() const;
  void setMaxDepth(float metres);
  float resolution() const;
  void setResolution(float metres);
  int stride() const;
  void setStride(int stride);
  // Also a surface: the "Surface" sensor (PhSlamMap::surface).
  bool surface() const;
  void setSurface(bool on);
  // How: empty is the map's own (a distance field, Surface Nets: quick, kept
  // up as the map grows); a surface provider's way (PhPointCloudSurface.hpp,
  // "Open3D Poisson": closed and smooth, made again every few seconds).
  const std::string &surfaceMethod() const;
  void setSurfaceMethod(const std::string &name);
  std::string surfaceMethodOptions() const;
  // Also the room's flat parts: the "Room" sensor (phFindRoomPlanes).
  bool roomPlanes() const;
  void setRoomPlanes(bool on);
  // A segmentation model (.onnx, PhSegmentation) for what is in the map:
  // each keyframe's colour picture is segmented on a thread of its own, and
  // its classes voted into the voxels it saw. Keyframes taken while there is
  // none stay unnamed.
  PhRef<PhModelResource> classModel() const;
  void setClassModel(PhRef<PhModelResource> model);
  // Class names to keep, comma-separated; empty keeps all.
  const std::string &classes() const;
  void setClasses(const std::string &classes);
  int minKeyframes() const;
  void setMinKeyframes(int keyframes);

  // The occupancy grid ("Occupancy"): what is between these heights over the
  // floor is in the robot's way.
  float obstacleLow() const;
  void setObstacleLow(float metres);
  float obstacleHigh() const;
  void setObstacleHigh(float metres);
  // The floor's height in the map, found from it (the lowest wide layer) or
  // as given.
  bool autoFloor() const;
  void setAutoFloor(bool on);
  float floorHeight() const;
  void setFloorHeight(float y);

  int keyframeCount() const;
  bool isTracking() const;
  // In the map's frame: with a map file loaded, once found in it again.
  bool isLocated() const;

  // Starts again from nothing (or from the map file).
  void reset();
  // Writes the map to the map file (asked of the running SLAM; done between
  // two frames).
  void saveMap();

  // Where Save Surface writes the surface (.glb); empty names a new file in
  // the project's scans folder after the asset and the time.
  const std::string &surfaceFile() const;
  void setSurfaceFile(const std::string &path);
  // Writes the surface as it is now (needs `surface` on); done between two
  // frames, the file written then in lastSurface().
  void saveSurface();
  std::string lastSurface() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
