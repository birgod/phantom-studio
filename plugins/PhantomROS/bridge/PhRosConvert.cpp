#include "PhRosConvert.hpp"

#include "device/range/PhRange.hpp"
#include <core/PhByteArray.hpp>
#include "PhRosAxes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace {

// The message's own byte order, for its 16-bit samples.
uint16_t read16(const uint8_t *p, bool bigEndian) {
  return bigEndian ? static_cast<uint16_t>(p[0] << 8 | p[1])
                   : static_cast<uint16_t>(p[1] << 8 | p[0]);
}

// Whether a message's buffer holds the rows its size and step promise.
bool fits(const sensor_msgs::msg::Image &msg, size_t pixelBytes,
          std::string &error) {
  if (msg.width == 0 || msg.height == 0) {
    error = "empty image";
    return false;
  }
  if (msg.step < msg.width * pixelBytes ||
      msg.data.size() < static_cast<size_t>(msg.step) * msg.height) {
    error = "image buffer shorter than its " + std::to_string(msg.width) + "x" +
            std::to_string(msg.height) + " " + msg.encoding + " size";
    return false;
  }
  return true;
}

enum class Layout { RGB, BGR, RGBA, BGRA, Mono8, Mono16 };

std::optional<Layout> cameraLayout(const std::string &encoding) {
  if (encoding == "rgb8")
    return Layout::RGB;
  // 8UC3 / 8UC4 are OpenCV's, which means BGR.
  if (encoding == "bgr8" || encoding == "8UC3")
    return Layout::BGR;
  if (encoding == "rgba8")
    return Layout::RGBA;
  if (encoding == "bgra8" || encoding == "8UC4")
    return Layout::BGRA;
  if (encoding == "mono8" || encoding == "8UC1")
    return Layout::Mono8;
  if (encoding == "mono16" || encoding == "16UC1")
    return Layout::Mono16;
  return std::nullopt;
}

} // namespace

std::shared_ptr<PhImage> PhRosImagePool::acquire(int width, int height,
                                                 PhPixelFormat format) {
  for (const auto &image : _images)
    if (image.use_count() == 1 && image->width() == width &&
        image->height() == height && image->format() == format)
      return image;
  auto image = std::make_shared<PhImage>(width, height, format);
  // Bounded: a consumer that holds on to many frames gets fresh ones rather
  // than the pool growing with it.
  if (_images.size() >= kCapacity)
    _images.erase(_images.begin());
  _images.push_back(image);
  return image;
}

int64_t phRosStampNs(const builtin_interfaces::msg::Time &stamp) {
  return static_cast<int64_t>(stamp.sec) * 1000000000LL + stamp.nanosec;
}

std::shared_ptr<PhImage> phRosCameraImage(const sensor_msgs::msg::Image &msg,
                                          PhRosImagePool &pool,
                                          std::string &error) {
  const auto layout = cameraLayout(msg.encoding);
  if (!layout) {
    error = "unsupported camera encoding '" + msg.encoding + "'";
    return nullptr;
  }
  size_t srcBytes = 1;
  PhPixelFormat format = PhPixelFormat::R8;
  switch (*layout) {
  case Layout::RGB:
  case Layout::BGR:
    srcBytes = 3;
    format = PhPixelFormat::RGB8;
    break;
  case Layout::RGBA:
  case Layout::BGRA:
    srcBytes = 4;
    format = PhPixelFormat::RGBA8;
    break;
  case Layout::Mono8:
    break;
  case Layout::Mono16:
    srcBytes = 2;
    break;
  }
  if (!fits(msg, srcBytes, error))
    return nullptr;

  const int w = static_cast<int>(msg.width);
  const int h = static_cast<int>(msg.height);
  auto image = pool.acquire(w, h, format);
  const size_t rowBytes = phImageRowBytes(w, format);
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = msg.data.data() + static_cast<size_t>(y) * msg.step;
    uint8_t *dst = image->data() + static_cast<size_t>(y) * rowBytes;
    switch (*layout) {
    case Layout::RGB:
    case Layout::RGBA:
    case Layout::Mono8:
      std::memcpy(dst, src, rowBytes);
      break;
    case Layout::BGR:
    case Layout::BGRA:
      for (int x = 0; x < w; ++x) {
        const uint8_t *s = src + x * srcBytes;
        uint8_t *d = dst + x * srcBytes;
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        if (srcBytes == 4)
          d[3] = s[3];
      }
      break;
    case Layout::Mono16:
      for (int x = 0; x < w; ++x)
        dst[x] =
            static_cast<uint8_t>(read16(src + x * 2, msg.is_bigendian) >> 8);
      break;
    }
  }
  return image;
}

std::shared_ptr<PhImage> phRosDepthImage(const sensor_msgs::msg::Image &msg,
                                         PhRosImagePool &pool,
                                         std::string &error) {
  const bool millimetres = msg.encoding == "16UC1" || msg.encoding == "mono16";
  if (!millimetres && msg.encoding != "32FC1") {
    error =
        "unsupported depth encoding '" + msg.encoding + "' (16UC1 or 32FC1)";
    return nullptr;
  }
  if (!fits(msg, millimetres ? 2 : 4, error))
    return nullptr;

  const int w = static_cast<int>(msg.width);
  const int h = static_cast<int>(msg.height);
  auto image = pool.acquire(w, h, PhPixelFormat::R32F);
  auto *out = reinterpret_cast<float *>(image->data());
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = msg.data.data() + static_cast<size_t>(y) * msg.step;
    float *row = out + static_cast<size_t>(y) * w;
    if (millimetres) {
      for (int x = 0; x < w; ++x)
        row[x] =
            static_cast<float>(read16(src + x * 2, msg.is_bigendian)) * 0.001f;
    } else {
      for (int x = 0; x < w; ++x) {
        uint32_t bits;
        std::memcpy(&bits, src + x * 4, 4);
        if (msg.is_bigendian)
          bits = (bits >> 24) | ((bits >> 8) & 0xff00u) |
                 ((bits << 8) & 0xff0000u) | (bits << 24);
        float z;
        std::memcpy(&z, &bits, 4);
        row[x] = std::isfinite(z) && z > 0.0f ? z : 0.0f;
      }
    }
  }
  return image;
}

PhCameraIntrinsics phRosIntrinsics(const sensor_msgs::msg::CameraInfo &msg) {
  PhCameraIntrinsics k;
  if (msg.k[0] <= 0.0 || msg.k[4] <= 0.0)
    return k;
  k.width = static_cast<int>(msg.width);
  k.height = static_cast<int>(msg.height);
  k.fx = static_cast<float>(msg.k[0]);
  k.fy = static_cast<float>(msg.k[4]);
  k.cx = static_cast<float>(msg.k[2]);
  k.cy = static_cast<float>(msg.k[5]);

  const bool any =
      std::ranges::any_of(msg.d, [](double c) { return c != 0.0; });
  if (!any)
    return k;
  size_t count = 0;
  if (msg.distortion_model == "plumb_bob" ||
      msg.distortion_model == "rational_polynomial") {
    k.distortion = PhLensDistortion::BrownConrady;
    count = msg.distortion_model == "plumb_bob" ? 5 : 8;
  } else if (msg.distortion_model == "equidistant") {
    k.distortion = PhLensDistortion::KannalaBrandt4;
    count = 4;
  }
  for (size_t i = 0; i < count && i < msg.d.size(); ++i)
    k.coeffs[i] = static_cast<float>(msg.d[i]);
  return k;
}

PhImuFrame phRosImu(const sensor_msgs::msg::Imu &msg) {
  PhImuFrame frame;
  frame.stamp.deviceTimeNs = phRosStampNs(msg.header.stamp);
  frame.hasAccel = msg.linear_acceleration_covariance[0] != -1.0;
  frame.hasGyro = msg.angular_velocity_covariance[0] != -1.0;
  frame.accel = PhVector3f(static_cast<float>(msg.linear_acceleration.x),
                           static_cast<float>(msg.linear_acceleration.y),
                           static_cast<float>(msg.linear_acceleration.z));
  frame.gyro = PhVector3f(static_cast<float>(msg.angular_velocity.x),
                          static_cast<float>(msg.angular_velocity.y),
                          static_cast<float>(msg.angular_velocity.z));
  return frame;
}

PhPoseFrame phRosOdometry(const nav_msgs::msg::Odometry &msg) {
  PhPoseFrame frame;
  frame.stamp.deviceTimeNs = phRosStampNs(msg.header.stamp);
  const auto &position = msg.pose.pose.position;
  const auto &orientation = msg.pose.pose.orientation;
  frame.position = PhRosAxes::point(PhVector3f(static_cast<float>(position.x),
                                               static_cast<float>(position.y),
                                               static_cast<float>(position.z)));
  frame.rotation =
      PhRosAxes::rotation(PhQuaternionf(static_cast<float>(orientation.w),
                                        static_cast<float>(orientation.x),
                                        static_cast<float>(orientation.y),
                                        static_cast<float>(orientation.z))
                              .normalized());
  return frame;
}

PhRangeFrame phRosRange(const sensor_msgs::msg::Range &msg) {
  PhRangeFrame frame;
  frame.stamp.deviceTimeNs = phRosStampNs(msg.header.stamp);
  frame.range = std::isfinite(msg.range) ? msg.range : 0.0f;
  frame.minRange = msg.min_range;
  frame.maxRange = msg.max_range;
  return frame;
}

PhLaserScanFrame phRosScan(const sensor_msgs::msg::LaserScan &msg) {
  PhLaserScanFrame frame;
  frame.stamp.deviceTimeNs = phRosStampNs(msg.header.stamp);
  frame.ranges.reserve(msg.ranges.size());
  for (float r : msg.ranges)
    frame.ranges.push_back(std::isfinite(r) ? r : 0.0f);
  frame.intensities = msg.intensities;
  frame.angleMin = msg.angle_min;
  frame.angleIncrement = msg.angle_increment;
  frame.minRange = msg.range_min;
  frame.maxRange = msg.range_max;
  return frame;
}

std::shared_ptr<PhPointCloud>
phRosPointCloud(const sensor_msgs::msg::PointCloud2 &msg, std::string &error) {
  using Field = sensor_msgs::msg::PointField;
  const Field *x = nullptr, *y = nullptr, *z = nullptr;
  const Field *rgb = nullptr, *intensity = nullptr;
  for (const Field &field : msg.fields) {
    if (field.name == "x")
      x = &field;
    else if (field.name == "y")
      y = &field;
    else if (field.name == "z")
      z = &field;
    else if (field.name == "rgb" || field.name == "rgba")
      rgb = &field;
    else if (field.name == "intensity")
      intensity = &field;
  }
  if (!x || !y || !z || x->datatype != Field::FLOAT32 ||
      y->datatype != Field::FLOAT32 || z->datatype != Field::FLOAT32) {
    error = "point cloud without float32 x, y, z";
    return nullptr;
  }
  if (rgb && rgb->datatype != Field::FLOAT32 && rgb->datatype != Field::UINT32)
    rgb = nullptr;
  if (msg.is_bigendian) {
    error = "big-endian point clouds are not supported";
    return nullptr;
  }
  const size_t count = static_cast<size_t>(msg.width) * msg.height;
  if (count == 0)
    return std::make_shared<PhPointCloud>();
  if (msg.data.size() < static_cast<size_t>(msg.row_step) * (msg.height - 1) +
                            static_cast<size_t>(msg.point_step) * msg.width) {
    error = "point cloud buffer shorter than its size";
    return nullptr;
  }

  // Reads one scalar of any of PointField's types as a float.
  auto readScalar = [](const uint8_t *p, uint8_t type) -> float {
    switch (type) {
    case Field::INT8:
      return static_cast<float>(*reinterpret_cast<const int8_t *>(p));
    case Field::UINT8:
      return static_cast<float>(*p);
    case Field::INT16: {
      int16_t v;
      std::memcpy(&v, p, 2);
      return v;
    }
    case Field::UINT16: {
      uint16_t v;
      std::memcpy(&v, p, 2);
      return v;
    }
    case Field::INT32: {
      int32_t v;
      std::memcpy(&v, p, 4);
      return static_cast<float>(v);
    }
    case Field::UINT32: {
      uint32_t v;
      std::memcpy(&v, p, 4);
      return static_cast<float>(v);
    }
    case Field::FLOAT32: {
      float v;
      std::memcpy(&v, p, 4);
      return v;
    }
    case Field::FLOAT64: {
      double v;
      std::memcpy(&v, p, 8);
      return static_cast<float>(v);
    }
    default:
      return 0.0f;
    }
  };

  PhByteArray data(count * sizeof(PhPointCloud::PackedPoint));
  auto *points = reinterpret_cast<PhPointCloud::PackedPoint *>(data.data());
  uint32_t kept = 0;
  for (uint32_t row = 0; row < msg.height; ++row) {
    const uint8_t *rowData =
        msg.data.data() + static_cast<size_t>(row) * msg.row_step;
    for (uint32_t col = 0; col < msg.width; ++col) {
      const uint8_t *p = rowData + static_cast<size_t>(col) * msg.point_step;
      float px, py, pz;
      std::memcpy(&px, p + x->offset, 4);
      std::memcpy(&py, p + y->offset, 4);
      std::memcpy(&pz, p + z->offset, 4);
      if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz))
        continue;
      PhPointCloud::PackedPoint &out = points[kept++];
      out = {};
      out.position = PhVector3f(px, py, pz);
      if (rgb) {
        // PCL packs colour as 0x00RRGGBB (0xAARRGGBB for rgba), stored in a
        // float's bits or a uint32.
        uint32_t packed;
        std::memcpy(&packed, p + rgb->offset, 4);
        out.color[0] = static_cast<uint8_t>(packed >> 16);
        out.color[1] = static_cast<uint8_t>(packed >> 8);
        out.color[2] = static_cast<uint8_t>(packed);
        out.color[3] =
            rgb->name == "rgba" ? static_cast<uint8_t>(packed >> 24) : 255;
      }
      out.intensity =
          intensity ? readScalar(p + intensity->offset, intensity->datatype)
                    : std::sqrt(px * px + py * py + pz * pz);
    }
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPackedPoints(std::move(data), kept);
  cloud->setFrameId(msg.header.frame_id);
  cloud->setTimestampNs(static_cast<uint64_t>(phRosStampNs(msg.header.stamp)));
  return cloud;
}
