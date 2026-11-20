#include "PhRtabmapSlam.hpp"

#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>

#include <cstring>
#include <filesystem>
#include <format>
#include <random>
#include <set>

#include <opencv2/imgproc.hpp>
#include <rtabmap/core/CameraModel.h>
#include <rtabmap/core/IMU.h>
#include <rtabmap/core/IMUFilter.h>
#include <rtabmap/core/Memory.h>
#include <rtabmap/core/Odometry.h>
#include <rtabmap/core/OdometryInfo.h>
#include <rtabmap/core/Parameters.h>
#include <rtabmap/core/Rtabmap.h>
#include <rtabmap/core/SensorData.h>
#include <rtabmap/core/Statistics.h>
#include <rtabmap/utilite/ULogger.h>

using rtabmap::Parameters;
using rtabmap::Transform;

namespace {

// ROS's axes (x forward, y left, z up), which RTAB-Map's base frame and map
// are in, to a scene's (x right, y up, z forward). A mirror: both ends of a
// pose go through it, so the pose comes out a turn and a shift again.
Eigen::Matrix4f rosToScene() {
  Eigen::Matrix4f m = Eigen::Matrix4f::Zero();
  m(0, 1) = -1.0f; // right = -left
  m(1, 2) = 1.0f;  // up
  m(2, 0) = 1.0f;  // forward
  m(3, 3) = 1.0f;
  return m;
}

PhMatrix4f toScene(const Transform &pose) {
  const Eigen::Matrix4f m = rosToScene();
  return PhMatrix4f(Eigen::Matrix4f(m * pose.toEigen4f() * m.transpose()));
}

// The IMU in the base frame: the camera's optical frame sits in the base as
// RTAB-Map's optical rotation says.
Transform imuInBase(const PhMatrix4f &imuToOptical) {
  return rtabmap::CameraModel::opticalRotation() *
         Transform::fromEigen4f(imuToOptical.toEigen());
}

cv::Mat depthMat(const PhImage &depth) {
  return cv::Mat(depth.height(), depth.width(), CV_32FC1,
                 const_cast<uint8_t *>(depth.data()))
      .clone();
}

// RTAB-Map takes colour as BGR.
cv::Mat bgrMat(const PhImage &color) {
  const int w = color.width(), h = color.height();
  auto *data = const_cast<uint8_t *>(color.data());
  cv::Mat bgr;
  switch (color.format()) {
  case PhPixelFormat::RGB8:
    cv::cvtColor(cv::Mat(h, w, CV_8UC3, data), bgr, cv::COLOR_RGB2BGR);
    break;
  case PhPixelFormat::RGBA8:
    cv::cvtColor(cv::Mat(h, w, CV_8UC4, data), bgr, cv::COLOR_RGBA2BGR);
    break;
  case PhPixelFormat::R8:
    bgr = cv::Mat(h, w, CV_8UC1, data).clone();
    break;
  default:
    break;
  }
  return bgr;
}

// A keyframe's depth as kept in the database: millimetres (16 bit) or metres.
std::shared_ptr<PhImage> depthImage(const cv::Mat &depth) {
  if (depth.empty())
    return nullptr;
  cv::Mat metres;
  if (depth.type() == CV_16UC1)
    depth.convertTo(metres, CV_32FC1, 0.001);
  else if (depth.type() == CV_32FC1)
    metres = depth;
  else
    return nullptr;
  auto out =
      std::make_shared<PhImage>(metres.cols, metres.rows, PhPixelFormat::R32F);
  for (int y = 0; y < metres.rows; ++y)
    std::memcpy(out->data() + static_cast<size_t>(y) * metres.cols * 4,
                metres.ptr(y), static_cast<size_t>(metres.cols) * 4);
  return out;
}

std::shared_ptr<PhImage> colorImage(const cv::Mat &bgr) {
  if (bgr.empty() || bgr.type() != CV_8UC3)
    return nullptr;
  cv::Mat rgb;
  cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
  auto out = std::make_shared<PhImage>(rgb.cols, rgb.rows, PhPixelFormat::RGB8);
  for (int y = 0; y < rgb.rows; ++y)
    std::memcpy(out->data() + static_cast<size_t>(y) * rgb.cols * 3,
                rgb.ptr(y), static_cast<size_t>(rgb.cols) * 3);
  return out;
}

// In the cache, not the temporary folder: a map is hundreds of megabytes, and
// a temporary folder in memory with a quota (tmpfs) fills, SQLite fails, and
// RTAB-Map's assertion on it throws from its own thread -- which ends the
// process.
std::filesystem::path workingDatabase() {
  std::filesystem::path folder = PhFilePath::cacheRoot();
  folder = folder.empty() ? std::filesystem::temp_directory_path()
                          : folder / "rtabmap";
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  std::random_device random;
  return folder /
         std::format("phantom-rtabmap-{:08x}{:08x}.db", random(), random());
}

cv::Mat covariance(double variance) {
  return cv::Mat::eye(3, 3, CV_64FC1) * variance;
}

class RtabmapSession final : public PhSlamSession {
public:
  explicit RtabmapSession(const PhSlamSettings &settings)
      : _localizeOnly(settings.localizeOnly) {
    _parameters[Parameters::kRGBDEnabled()] = "true";
    // Frame-to-map odometry; when it loses its way it starts again from the
    // last pose, and the graph joins the pieces at the next loop closure.
    _parameters[Parameters::kOdomStrategy()] = "0";
    _parameters[Parameters::kOdomResetCountdown()] = "1";
    // Its own TORO: g2o and GTSAM are not built.
    _parameters[Parameters::kOptimizerStrategy()] = "0";
    _parameters[Parameters::kOdomF2MBundleAdjustment()] = "0";
    // Every keyframe stays at hand, with its pictures for keyframeFrame().
    _parameters[Parameters::kRtabmapTimeThr()] = "0";
    _parameters[Parameters::kMemBinDataKept()] = "true";
    // Only keyframes go in the database. By default every frame RTAB-Map
    // looked at and let go is kept too, pictures and all: 300 MB in 40 s of
    // a camera standing still.
    _parameters[Parameters::kMemNotLinkedNodesKept()] = "false";
    // The map is in memory and written to a file only when saved: nothing
    // grows on the disk while it runs.
    _parameters[Parameters::kDbSqlite3InMemory()] = "true";
    _parameters[Parameters::kMemIncrementalMemory()] =
        settings.localizeOnly ? "false" : "true";
    _parameters[Parameters::kMemInitWMWithAllNodes()] =
        settings.localizeOnly ? "true" : "false";
    if (settings.maxDepth > 0.0f)
      _parameters[Parameters::kVisMaxDepth()] =
          std::to_string(settings.maxDepth);

    _database = workingDatabase();
    if (!settings.mapFile.empty()) {
      std::error_code ec;
      std::filesystem::copy_file(settings.mapFile, _database, ec);
      if (ec)
        _error = "Cannot read the map " + settings.mapFile + ": " +
                 ec.message();
      _loaded = !ec;
    }
    _odometry.reset(rtabmap::Odometry::create(_parameters));
    _imuFilter.reset(
        rtabmap::IMUFilter::create(rtabmap::IMUFilter::kMadgwick, _parameters));
    _rtabmap.init(_parameters, _database.string());
  }

  ~RtabmapSession() override {
    _rtabmap.close(false);
    std::error_code ec;
    std::filesystem::remove(_database, ec);
  }

  const std::string &error() const { return _error; }

  bool process(const PhSlamFrame &frame, PhSlamResult &result,
               std::string &error) override {
    if (!frame.depth || !frame.color) {
      error = "RTAB-Map needs colour on the depth's pixels: turn on the "
              "camera's registered colour.";
      return false;
    }
    const double stamp = static_cast<double>(frame.timeNs) * 1e-9;
    feedImu(frame);

    const PhCameraIntrinsics &k = frame.intrinsics;
    rtabmap::CameraModel model(
        k.fx, k.fy, k.cx, k.cy, rtabmap::CameraModel::opticalRotation(), 0.0,
        cv::Size(frame.depth->width(), frame.depth->height()));
    rtabmap::SensorData data(bgrMat(*frame.color), depthMat(*frame.depth),
                             model, _nextId++, stamp);

    rtabmap::OdometryInfo info;
    const Transform odometry = _odometry->process(data, &info);
    result.tracking = !odometry.isNull();
    result.pose = _lastPose;
    if (odometry.isNull()) {
      result.graphVersion = _graph;
      result.note = "odometry lost";
      return true;
    }

    const bool added = _rtabmap.process(data, odometry, info.reg.covariance);
    const rtabmap::Statistics &stats = _rtabmap.getStatistics();
    if (_loaded) {
      // The keyframes of the map that was loaded are there to be fetched.
      _loaded = false;
      ++_graph;
    }
    if (stats.loopClosureId() > 0 || stats.proximityDetectionId() > 0) {
      ++_graph;
      result.note = "loop closed";
    }

    const Transform pose = _rtabmap.getMapCorrection() * odometry;
    _lastPose = toScene(pose);
    result.pose = _lastPose;
    if (added && !_localizeOnly) {
      const int id = _rtabmap.getLastLocationId();
      if (id > 0 && _rtabmap.getLocalOptimizedPoses().contains(id) &&
          _given.insert(id).second)
        result.keyframe = id;
    }
    result.graphVersion = _graph;
    return true;
  }

  std::vector<PhSlamKeyframe> keyframes() const override {
    std::vector<PhSlamKeyframe> out;
    for (const auto &[id, pose] : _rtabmap.getLocalOptimizedPoses())
      out.push_back({id, 0, toScene(pose)});
    return out;
  }

  bool keyframeFrame(int64_t id, PhSlamFrame &frame) const override {
    const rtabmap::Memory *memory = _rtabmap.getMemory();
    if (!memory)
      return false;
    rtabmap::SensorData data = memory->getNodeData(static_cast<int>(id), true,
                                                   false, false, false);
    cv::Mat image, depth;
    data.uncompressData(&image, &depth);
    if (data.cameraModels().empty())
      return false;
    const rtabmap::CameraModel &model = data.cameraModels().front();
    frame.timeNs = static_cast<int64_t>(data.stamp() * 1e9);
    frame.depth = depthImage(depth);
    frame.color = colorImage(image);
    frame.intrinsics.width = depth.cols;
    frame.intrinsics.height = depth.rows;
    frame.intrinsics.fx = static_cast<float>(model.fx());
    frame.intrinsics.fy = static_cast<float>(model.fy());
    frame.intrinsics.cx = static_cast<float>(model.cx());
    frame.intrinsics.cy = static_cast<float>(model.cy());
    return frame.depth != nullptr;
  }

  // Closing is what writes the map out; mapping goes on in a copy of what
  // was written, as a new session of it that the graph joins at the next
  // loop closure.
  bool save(const std::string &path, std::string &error) override {
    _rtabmap.close(true, path);
    _database = workingDatabase();
    std::error_code ec;
    std::filesystem::copy_file(path, _database, ec);
    if (ec) {
      error = "Cannot write the map " + path + ": " + ec.message();
      _database = workingDatabase();
    }
    _rtabmap.init(_parameters, _database.string());
    _loaded = !ec;
    return !ec;
  }

private:
  // The IMU's samples, each with the orientation the filter makes of them so
  // far (RTAB-Map's odometry takes only samples that have one).
  void feedImu(const PhSlamFrame &frame) {
    for (const PhImuFrame &sample : frame.imu) {
      if (sample.hasGyro) {
        _gyro = sample.gyro;
        _hasGyro = true;
      }
      if (sample.hasAccel) {
        _accel = sample.accel;
        _hasAccel = true;
      }
      if (!_hasGyro || !_hasAccel)
        continue;
      const double stamp =
          static_cast<double>(sample.stamp.hostTimeNs) * 1e-9;
      _imuFilter->update(_gyro.x(), _gyro.y(), _gyro.z(), _accel.x(),
                         _accel.y(), _accel.z(), stamp);
      double qx = 0, qy = 0, qz = 0, qw = 1;
      _imuFilter->getOrientation(qx, qy, qz, qw);
      rtabmap::IMU imu(cv::Vec4d(qx, qy, qz, qw), covariance(0.01),
                       cv::Vec3d(_gyro.x(), _gyro.y(), _gyro.z()),
                       covariance(0.01),
                       cv::Vec3d(_accel.x(), _accel.y(), _accel.z()),
                       covariance(0.04), imuInBase(frame.imuToOptical));
      rtabmap::SensorData data(imu, 0, stamp);
      _odometry->process(data);
    }
  }

  rtabmap::ParametersMap _parameters;
  std::unique_ptr<rtabmap::Odometry> _odometry;
  std::unique_ptr<rtabmap::IMUFilter> _imuFilter;
  rtabmap::Rtabmap _rtabmap;
  std::filesystem::path _database;
  std::string _error;
  bool _localizeOnly = false;
  bool _loaded = false;
  int _nextId = 1;
  uint64_t _graph = 0;
  std::set<int> _given;
  PhMatrix4f _lastPose = PhMatrix4f::Identity();
  PhVector3f _gyro = PhVector3f::Zero(), _accel = PhVector3f::Zero();
  bool _hasGyro = false, _hasAccel = false;
};

} // namespace

std::vector<PhSlamMethod> PhRtabmapSlamProvider::methods() const {
  return {{kRgbd, true, true,
           "Visual odometry from colour and depth (with the IMU's "
           "orientation when there is one), loop closure by appearance."}};
}

std::unique_ptr<PhSlamSession>
PhRtabmapSlamProvider::createSession(const PhSlamSettings &settings,
                                     std::string &error) {
  // RTAB-Map writes to the console on its own; only what went wrong is kept.
  ULogger::setType(ULogger::kTypeConsole);
  ULogger::setLevel(ULogger::kError);
  auto session = std::make_unique<RtabmapSession>(settings);
  if (!session->error().empty()) {
    error = session->error();
    return nullptr;
  }
  return session;
}
