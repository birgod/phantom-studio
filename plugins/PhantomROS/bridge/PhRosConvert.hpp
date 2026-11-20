#pragma once

#include <core/PhImage.hpp>
#include <core/PhPointCloud.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensor.hpp>

#include <memory>
#include <string>
#include <vector>

#include <builtin_interfaces/msg/time.hpp>
#include <nav_msgs/msg/odometry.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <sensor_msgs/msg/image.hpp>
#include <sensor_msgs/msg/imu.hpp>
#include <sensor_msgs/msg/laser_scan.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <sensor_msgs/msg/range.hpp>

// ROS messages -> the engine's sensor samples. Pure functions: no rclcpp, no
// state beyond the image pool a caller keeps, so they are tested without a
// ROS graph.
//
// Units need no converting -- REP 103 and PhSensor.hpp agree on metres,
// radians and seconds -- and neither do frames: an image arrives in its optical
// frame and a scan in its scanner's, which is what the engine's samples hold.

// Frame buffers kept for the next message, as the RealSense driver keeps them:
// a multi-megabyte allocation is fresh pages from the OS every time, and
// touching them costs more than the copy. A buffer is reused once nothing but
// the pool holds it.
class PhRosImagePool {
public:
  std::shared_ptr<PhImage> acquire(int width, int height, PhPixelFormat format);

private:
  static constexpr size_t kCapacity = 6;
  std::vector<std::shared_ptr<PhImage>> _images;
};

// header.stamp in nanoseconds.
int64_t phRosStampNs(const builtin_interfaces::msg::Time &stamp);

// A colour or monochrome picture as a camera sensor carries it: rgb8 / bgr8 /
// 8UC3 -> RGB8, rgba8 / bgra8 / 8UC4 -> RGBA8, mono8 / 8UC1 -> R8, mono16 /
// 16UC1 -> R8 (high byte). Null with `error` for anything else, or a message
// whose buffer is shorter than its size says.
std::shared_ptr<PhImage> phRosCameraImage(const sensor_msgs::msg::Image &msg,
                                          PhRosImagePool &pool,
                                          std::string &error);

// A depth picture in metres (R32F, 0 = no reading): 16UC1 / mono16 are
// millimetres, 32FC1 is metres with NaN or infinity for no reading.
std::shared_ptr<PhImage> phRosDepthImage(const sensor_msgs::msg::Image &msg,
                                         PhRosImagePool &pool,
                                         std::string &error);

// K and D of a camera_info. plumb_bob and rational_polynomial are OpenCV's
// model (rational's k4..k6 are dropped: the engine keeps five coefficients),
// equidistant is Kannala-Brandt. Invalid (all zero) when K is unset.
PhCameraIntrinsics phRosIntrinsics(const sensor_msgs::msg::CameraInfo &msg);

// An IMU sample. A field whose covariance starts with -1 was not measured
// (REP 145) and is left out.
PhImuFrame phRosImu(const sensor_msgs::msg::Imu &msg);
// Where a robot's base is in its odometry frame (its legs' or wheels' count
// of how it moved), in a scene's axes: the base's forward is +z, its up +y.
// A pose, unlike a sensor's reading, is placed in a scene, so it changes axes
// here.
PhPoseFrame phRosOdometry(const nav_msgs::msg::Odometry &msg);

PhRangeFrame phRosRange(const sensor_msgs::msg::Range &msg);

// A planar scan. Readings that are not finite -- ROS's "no return" -- become 0,
// the engine's.
PhLaserScanFrame phRosScan(const sensor_msgs::msg::LaserScan &msg);

// A cloud's x, y, z (FLOAT32), with its rgb / rgba and intensity when it has
// them, packed as the GPU takes it. Points with a non-finite coordinate are
// dropped. Null with `error` when there is no float x / y / z.
std::shared_ptr<PhPointCloud>
phRosPointCloud(const sensor_msgs::msg::PointCloud2 &msg, std::string &error);
