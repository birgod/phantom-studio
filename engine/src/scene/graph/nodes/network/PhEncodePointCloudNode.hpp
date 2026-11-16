#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// How Encode Point Cloud writes a cloud. Stored by name.
enum class PhPointCloudEncoding : uint8_t {
  // uint32 count, uint32 bytes a point, then the points: float32 x y z, with
  // colour uint8 r g b a, with intensity float32. Little endian.
  Raw,
  // sensor_msgs/msg/PointCloud2 as ROS 2 serializes it (CDR), for a ROS
  // bridge, Foxglove, or ZeroMQ to a ROS-minded receiver. Colour is the
  // packed "rgb" field PCL and RViz read.
  PointCloud2,
  // A PCD file (binary), as PCL and Open3D read it.
  Pcd,
};

// Makes bytes of a point cloud for UDP, TCP, ZeroMQ or shared memory to carry,
// or to save. Positions are the cloud's own (its sensor's axes); `colors` and
// `intensities` say what goes with each.
class PH_API PhEncodePointCloudNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEncodePointCloudNode();
  ~PhEncodePointCloudNode() override;

  PhPointCloudEncoding getEncoding() const;
  void setEncoding(PhPointCloudEncoding encoding);
  bool getColors() const;
  void setColors(bool colors);
  bool getIntensities() const;
  void setIntensities(bool intensities);
  const std::string &getFrameId() const;
  void setFrameId(const std::string &frameId);

  void process() override;
};

class PhPointCloud;
// The bytes, as the node writes them.
PH_API std::string phEncodePointCloud(const PhPointCloud &cloud,
                                      PhPointCloudEncoding encoding,
                                      bool colors, bool intensities,
                                      const std::string &frameId = {});
