#include "PhRtabmapSlam.hpp"

#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>

#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <thread>

#include <opencv2/imgproc.hpp>
#include <pcl/common/io.h>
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
#include <rtabmap/core/util3d.h>
#include <rtabmap/core/util3d_filtering.h>
#include <rtabmap/core/util3d_surface.h>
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

Transform fromScene(const PhMatrix4f &pose) {
  const Eigen::Matrix4f m = rosToScene();
  return Transform::fromEigen4f(m.transpose() * pose.toEigen() * m);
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

// Depth only where there is colour too. Colour registered to a depth camera's
// grid is black where the colour camera, whose view is narrower, saw nothing:
// a frame round the picture. Its inner edge would be the strongest corners
// in the picture, and they stay put on the screen however the camera turns,
// so the odometry matched them and was dragged off. RTAB-Map takes features
// only where there is depth (Vis/DepthAsMask), so there is none there, nor a
// few pixels in from it; the map gets no black points from it either.
std::shared_ptr<PhImage> depthWhereColored(const PhImage &depth,
                                           const PhImage &color) {
  const int w = depth.width(), h = depth.height();
  if (color.width() != w || color.height() != h)
    return nullptr;
  const int channels = color.format() == PhPixelFormat::RGBA8  ? 4
                       : color.format() == PhPixelFormat::RGB8 ? 3
                                                               : 0;
  if (!channels)
    return nullptr;
  cv::Mat blank(h, w, CV_8UC1);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const uint8_t *p =
          color.data() + (static_cast<size_t>(y) * w + x) * channels;
      blank.at<uint8_t>(y, x) = p[0] == 0 && p[1] == 0 && p[2] == 0 ? 255 : 0;
    }
  cv::dilate(blank, blank, cv::Mat(), cv::Point(-1, -1), 4);
  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
  const auto *in = reinterpret_cast<const float *>(depth.data());
  auto *kept = reinterpret_cast<float *>(out->data());
  for (int i = 0; i < w * h; ++i)
    kept[i] = blank.data[i] ? 0.0f : in[i];
  return out;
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
    std::memcpy(out->data() + static_cast<size_t>(y) * rgb.cols * 3, rgb.ptr(y),
                static_cast<size_t>(rgb.cols) * 3);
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
    // Frame-to-map odometry. When it loses its way it is started again here
    // (bridge()), not by itself.
    _parameters[Parameters::kOdomStrategy()] = "0";
    _parameters[Parameters::kOdomResetCountdown()] = "0";
    // GTSAM, keeping every keyframe to the gravity its IMU saw (Optimizer/
    // GravitySigma): TORO cannot, and the map drifted down at one end, its
    // floor tilted by a metre and more.
    _parameters[Parameters::kOptimizerStrategy()] = "2";
    _parameters[Parameters::kOdomF2MBundleAdjustment()] = "0";
    // Odometry on pictures half the size: a D435's 848 x 480 took twice as
    // long as a frame lasts, and live the frames in between were lost.
    _parameters[Parameters::kOdomImageDecimation()] = "2";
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

    for (const auto &[name, value] : settings.options) {
      if (!Parameters::getDefaultParameters().contains(name)) {
        _error = "RTAB-Map has no setting called " + name + ".";
        return;
      }
      _parameters[name] = value;
    }
    _database = workingDatabase();
    // A map file not there yet is where a new map will be saved: start one.
    if (!settings.mapFile.empty() &&
        std::filesystem::exists(settings.mapFile)) {
      std::error_code ec;
      std::filesystem::copy_file(settings.mapFile, _database, ec);
      if (ec)
        _error =
            "Cannot read the map " + settings.mapFile + ": " + ec.message();
      _loaded = !ec;
    }
    _odometry.reset(rtabmap::Odometry::create(_parameters));
    _imuFilter.reset(
        rtabmap::IMUFilter::create(rtabmap::IMUFilter::kMadgwick, _parameters));
    Parameters::parse(_parameters, Parameters::kRtabmapDetectionRate(), _rate);
    int registration = 0;
    Parameters::parse(_parameters, Parameters::kRegStrategy(), registration);
    _depthScan = registration == 1 || registration == 2;
    Parameters::parse(_parameters, Parameters::kIcpVoxelSize(), _scanVoxel);
    if (settings.maxDepth > 0.0f)
      _maxDepth = settings.maxDepth;
    _rtabmap.init(_parameters, _database.string());
    // The keyframes of a map that was loaded are there to be fetched; this
    // run is in the map's frame once it has closed a loop on one of them.
    if (_loaded) {
      _graph = 1;
      if (const rtabmap::Memory *memory = _rtabmap.getMemory())
        _loadedTop = memory->getLastSignatureId();
      _located = false;
    }
    _mapper = std::jthread([this](std::stop_token stop) { mapLoop(stop); });
  }

  ~RtabmapSession() override {
    _mapper.request_stop();
    _wake.notify_all();
    if (_mapper.joinable())
      _mapper.join();
    _rtabmap.close(false);
    std::error_code ec;
    std::filesystem::remove(_database, ec);
  }

  const std::string &error() const { return _error; }

  // Odometry, here, every frame: the pose comes back at once. The map --
  // keyframes, loop closures, the correction they make -- is RTAB-Map's
  // graph, updated on a thread of its own at Rtabmap/DetectionRate from the
  // newest frame, as RTAB-Map's own mapping thread does. Updating it on every
  // frame took several times a frame's time, and live the frames in between
  // were lost: the odometry then had to match pictures far apart.
  bool process(const PhSlamFrame &frame, PhSlamResult &result,
               std::string &error) override {
    if (!frame.depth || !frame.color) {
      error = "RTAB-Map needs colour on the depth's pixels: turn on the "
              "camera's registered colour.";
      return false;
    }
    const double stamp = static_cast<double>(frame.timeNs) * 1e-9;
    // With legs, the map is theirs: it starts where they have the camera,
    // level as their IMU has it -- not at the camera's own first pose, which
    // on a camera tilted down would tilt the map and its floor with it.
    if (!_started) {
      _started = true;
      if (frame.odometry)
        _odometry->reset(fromScene(*frame.odometry));
    }
    feedImu(frame);
    PhSlamFrame seen = frame;
    if (auto masked = depthWhereColored(*frame.depth, *frame.color))
      seen.depth = masked;

    const PhCameraIntrinsics &k = frame.intrinsics;
    rtabmap::CameraModel model(
        k.fx, k.fy, k.cx, k.cy, rtabmap::CameraModel::opticalRotation(), 0.0,
        cv::Size(frame.depth->width(), frame.depth->height()));
    rtabmap::SensorData data(bgrMat(*seen.color), depthMat(*seen.depth), model,
                             _nextId++, stamp);
    if (_depthScan)
      data.setLaserScan(scanFrom(data.depthOrRightRaw(), model));

    // The legs' step since the frame before, as the camera moved: what the
    // odometry starts its search from (in place of its own guess from how it
    // was moving), and what carries it where it cannot see.
    const Transform legs =
        frame.odometry ? fromScene(*frame.odometry) : Transform();
    Transform step;
    if (!legs.isNull() && !_legsBefore.isNull())
      step = _legsBefore.inverse() * legs;
    _legsBefore = legs;

    rtabmap::OdometryInfo info;
    Transform odometry = step.isNull() ? _odometry->process(data, &info)
                                       : _odometry->process(data, step, &info);
    // Lost is what the odometry says, not a null pose.
    result.tracking = !odometry.isNull() && !info.lost;
    if (result.tracking) {
      if (_bridgedSince > 0.0 && info.reg.covariance.at<double>(0, 0) >= 9999)
        info.reg.covariance = gapCovariance(stamp - _bridgedSince, _legsGap);
      _bridgedSince = 0.0;
      _lastGood = odometry;
      _turnAtGood = _turn;
      _legsAtGood = legs;
    } else {
      odometry = bridge(stamp, legs);
    }

    std::lock_guard lock(_stateMutex);
    if (!odometry.isNull()) {
      _lastPose = toScene(_mapCorrection * odometry);
      const bool due = _rate <= 0.0f || stamp - _lastMapped >= 1.0 / _rate;
      if (due && !_job && result.tracking) {
        // The keyframe carries the IMU's way: what its gravity link is
        // made of. (Not given to the odometry, which had its samples.)
        rtabmap::SensorData mapped = data;
        if (!_lastImu.empty())
          mapped.setIMU(_lastImu);
        else if (!legs.isNull())
          mapped.setIMU(levelOf(legs));
        _job = Job{mapped, odometry, info.reg.covariance, seen};
        _lastMapped = stamp;
        _wake.notify_one();
      }
    }
    result.pose = _lastPose;
    result.graphVersion = _graph;
    result.located = _located;
    result.note = result.tracking ? std::move(_note) : "odometry lost";
    _note.clear();
    return true;
  }

  std::vector<PhSlamKeyframe> keyframes() const override {
    std::lock_guard lock(_mapMutex);
    std::vector<PhSlamKeyframe> out;
    for (const auto &[id, pose] : _rtabmap.getLocalOptimizedPoses())
      out.push_back({id, 0, toScene(pose)});
    return out;
  }

  // A keyframe this session made is handed back as it came in (once); one of
  // a loaded map comes out of RTAB-Map's memory.
  bool keyframeFrame(int64_t id, PhSlamFrame &frame) const override {
    std::lock_guard lock(_mapMutex);
    if (const auto kept = _keptFrames.find(static_cast<int>(id));
        kept != _keptFrames.end()) {
      frame = kept->second;
      _keptFrames.erase(kept);
      return true;
    }
    const rtabmap::Memory *memory = _rtabmap.getMemory();
    if (!memory)
      return false;
    rtabmap::SensorData data =
        memory->getNodeData(static_cast<int>(id), true, false, false, false);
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
    std::lock_guard lock(_mapMutex);
    std::error_code made;
    if (const auto folder = std::filesystem::path(path).parent_path();
        !folder.empty())
      std::filesystem::create_directories(folder, made);
    _rtabmap.close(true, path);
    _database = workingDatabase();
    std::error_code ec;
    std::filesystem::copy_file(path, _database, ec);
    if (ec)
      error = "Cannot write the map " + path + ": " + ec.message();
    _rtabmap.init(_parameters, _database.string());
    std::lock_guard state(_stateMutex);
    ++_graph;
    return !ec;
  }

private:
  // Lost: the odometry starts again from the last good pose, moved as the
  // legs say the camera moved since; without them, turned as the IMU says it
  // turned -- a camera turned away and back would otherwise carry on from the
  // way it faced when it was lost, and all it mapped after would lie turned
  // by that. Without legs where it went meanwhile is not known; without an
  // IMU either it does not turn.
  Transform bridge(double stamp, const Transform &legs) {
    if (_lastGood.isNull())
      return {};
    if (_bridgedSince == 0.0)
      _bridgedSince = stamp;
    _legsGap.reset();
    if (!legs.isNull() && !_legsAtGood.isNull()) {
      const Transform moved = _legsAtGood.inverse() * legs;
      _legsGap = moved.getNorm();
      const Transform pose = _lastGood * moved;
      _odometry->reset(pose);
      return pose;
    }
    Transform turn = Transform::getIdentity();
    if (!_turn.isNull() && !_turnAtGood.isNull())
      turn = _turnAtGood.inverse() * _turn;
    const Transform pose =
        Transform(_lastGood.x(), _lastGood.y(), _lastGood.z(), 0, 0, 0) *
        _lastGood.rotation() * turn;
    _odometry->reset(pose);
    return pose;
  }

  // Joined to what came before, loosely: the first frame after a restart
  // says it is not linked (9999), and RTAB-Map would start the graph again
  // there -- a piece of map of its own until a loop closure finds it. The
  // way it faces is the IMU's; where it is, anywhere a walk could take it
  // in the gap -- or, carried by the legs over `legs` metres, within a tenth
  // of that (a legged robot's odometry slips by a few percent).
  static cv::Mat gapCovariance(double seconds, std::optional<double> legs) {
    cv::Mat covariance = cv::Mat::eye(6, 6, CV_64FC1);
    const double metres =
        legs ? std::max(0.02, 0.1 * *legs) : std::max(0.05, 0.5 * seconds);
    for (int i = 0; i < 3; ++i)
      covariance.at<double>(i, i) = metres * metres;
    for (int i = 3; i < 6; ++i)
      covariance.at<double>(i, i) = 0.01 + 0.01 * seconds;
    return covariance;
  }

  // Without an IMU of its own, the keyframe's way up is the legs': their
  // odometry is level as the robot's body IMU has it (its gravity estimate).
  // Without it nothing held the keyframes to gravity, and the visual
  // odometry's tilt -- a few degrees after a turn -- stayed in the map: its
  // floor rose 8 cm and more 3 m off, and the occupancy grid took that floor
  // for something in the way.
  static rtabmap::IMU levelOf(const Transform &legs) {
    const Eigen::Quaterniond q = legs.getQuaterniond();
    return rtabmap::IMU(cv::Vec4d(q.x(), q.y(), q.z(), q.w()), covariance(0.01),
                        cv::Vec3d(0, 0, 0), cv::Mat(), cv::Vec3d(0, 0, 0),
                        cv::Mat());
  }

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
      // The filter steps on the gyroscope's samples, with the newest
      // acceleration: the two come as separate streams whose times
      // interleave, and a step on each would go back in time.
      if (!sample.hasGyro || !_hasAccel)
        continue;
      const double stamp = static_cast<double>(sample.stamp.hostTimeNs) * 1e-9;
      _imuFilter->update(_gyro.x(), _gyro.y(), _gyro.z(), _accel.x(),
                         _accel.y(), _accel.z(), stamp);
      double qx = 0, qy = 0, qz = 0, qw = 1;
      _imuFilter->getOrientation(qx, qy, qz, qw);
      // The base's way in the world, as RTAB-Map's odometry reads it.
      _turn = Transform(0, 0, 0, static_cast<float>(qx), static_cast<float>(qy),
                        static_cast<float>(qz), static_cast<float>(qw)) *
              imuInBase(frame.imuToOptical).rotation().inverse();
      rtabmap::IMU imu(cv::Vec4d(qx, qy, qz, qw), covariance(0.01),
                       cv::Vec3d(_gyro.x(), _gyro.y(), _gyro.z()),
                       covariance(0.01),
                       cv::Vec3d(_accel.x(), _accel.y(), _accel.z()),
                       covariance(0.04), imuInBase(frame.imuToOptical));
      _lastImu = imu;
      rtabmap::SensorData data(imu, 0, stamp);
      _odometry->process(data);
    }
  }

  // The depth's points as a scan, for registration by shape (Reg/Strategy 1
  // or 2): what holds where colour has nothing to match, a white wall or
  // ceiling still having its corners. Thinned to the ICP's voxels, with
  // normals for point-to-plane.
  rtabmap::LaserScan scanFrom(const cv::Mat &depth,
                              const rtabmap::CameraModel &model) const {
    // Organised (a point per pixel, NaN where there is no reading): the
    // valid ones are named, or voxelize returns nothing.
    pcl::IndicesPtr valid(new std::vector<int>);
    auto cloud = rtabmap::util3d::cloudFromDepth(depth, model, 4, _maxDepth,
                                                 0.2f, valid.get());
    cloud = rtabmap::util3d::voxelize(cloud, valid, _scanVoxel);
    if (cloud->size() < 50)
      return {};
    auto normals = rtabmap::util3d::computeNormals(cloud, 10);
    pcl::PointCloud<pcl::PointNormal> withNormals;
    pcl::concatenateFields(*cloud, *normals, withNormals);
    return rtabmap::util3d::laserScanFromPointCloud(withNormals);
  }

  // What the mapping thread takes next: the newest frame due.
  struct Job {
    rtabmap::SensorData data;
    Transform odometry;
    cv::Mat covariance;
    PhSlamFrame frame;
  };

  void mapLoop(std::stop_token stop) {
    while (!stop.stop_requested()) {
      Job job;
      {
        std::unique_lock lock(_stateMutex);
        _wake.wait(lock, [&] { return _job || stop.stop_requested(); });
        if (stop.stop_requested())
          return;
        job = std::move(*_job);
      }
      bool changed = false;
      std::string note;
      Transform correction;
      {
        std::lock_guard lock(_mapMutex);
        const bool added =
            _rtabmap.process(job.data, job.odometry, job.covariance);
        const rtabmap::Statistics &stats = _rtabmap.getStatistics();
        if (stats.loopClosureId() > 0 || stats.proximityDetectionId() > 0) {
          changed = true;
          note = "loop closed";
          const int matched =
              std::max(stats.loopClosureId(), stats.proximityDetectionId());
          if (!_located && matched <= _loadedTop) {
            _located = true;
            note = "found in the loaded map";
          }
        }
        const int id = _rtabmap.getLastLocationId();
        if (added && !_localizeOnly && id > 0 &&
            _rtabmap.getLocalOptimizedPoses().contains(id) &&
            !_keptFrames.contains(id) && _given.insert(id).second) {
          _keptFrames[id] = std::move(job.frame);
          changed = true;
        }
        correction = _rtabmap.getMapCorrection();
      }
      std::lock_guard lock(_stateMutex);
      _mapCorrection = correction;
      if (changed)
        ++_graph;
      if (!note.empty())
        _note = note;
      _job.reset();
    }
  }

  rtabmap::ParametersMap _parameters;
  std::unique_ptr<rtabmap::Odometry> _odometry;
  std::unique_ptr<rtabmap::IMUFilter> _imuFilter;
  // For bridging what the odometry lost: its last good pose, and the IMU's
  // way then and now (null without an IMU).
  Transform _lastGood;
  Transform _turnAtGood;
  Transform _turn;
  // The legs' pose for the camera (PhSlamFrame::odometry, ROS axes): at the
  // frame before, at the last good one, and how far they went while lost.
  Transform _legsBefore;
  bool _started = false; // the first frame placed the map
  // The loaded map's last keyframe id (0 without one), and whether this run
  // has been found in it (under _stateMutex once mapping runs).
  int _loadedTop = 0;
  bool _located = true;
  Transform _legsAtGood;
  std::optional<double> _legsGap;
  double _bridgedSince = 0.0;
  rtabmap::IMU _lastImu;
  float _rate = 1.0f; // Hz; 0 maps every frame
  bool _depthScan = false;
  float _maxDepth = 4.0f;
  float _scanVoxel = 0.05f;
  double _lastMapped = 0.0;

  // The graph, and what the mapping thread made that is yet to be fetched.
  mutable std::mutex _mapMutex;
  rtabmap::Rtabmap _rtabmap;
  mutable std::map<int, PhSlamFrame> _keptFrames;
  std::set<int> _given;
  std::filesystem::path _database;

  // What the two threads hand each other.
  std::mutex _stateMutex;
  std::condition_variable _wake;
  std::optional<Job> _job;
  Transform _mapCorrection = Transform::getIdentity();
  uint64_t _graph = 0;
  std::string _note;
  PhMatrix4f _lastPose = PhMatrix4f::Identity();
  std::jthread _mapper;

  std::string _error;
  bool _localizeOnly = false;
  bool _loaded = false;
  int _nextId = 1;
  PhVector3f _gyro = PhVector3f::Zero(), _accel = PhVector3f::Zero();
  bool _hasGyro = false, _hasAccel = false;
};

} // namespace

std::vector<PhSlamMethod> PhRtabmapSlamProvider::methods() const {
  return {{kRgbd, true, true,
           "Visual odometry from colour and depth (with the IMU's "
           "orientation when there is one, and the robot's own odometry to "
           "guess each step and carry on where it sees nothing), loop "
           "closure by appearance."}};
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
