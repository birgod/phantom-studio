#include "resource/cv/PhSlamResource.hpp"

#include "codec/3d/PhGltfWriter.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "cv/PhPointCloudSurface.hpp"
#include "cv/PhRoomPlanes.hpp"
#include "cv/PhSegmentation.hpp"
#include "cv/PhSlam.hpp"
#include "cv/PhSlamMap.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/cv/PhDepthFilterResource.hpp"
#include "resource/ml/PhModelResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <format>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>

namespace {

// How often the map goes out at most: it is the whole map each time.
constexpr int64_t kMapEveryNs = 500'000'000;
// How long odometry has to have been coming before a map is placed in its
// frame.
constexpr int64_t kOdometrySettleNs = 1'000'000'000;
// A provider's surface (Poisson) takes seconds for a room (5 s for a map of
// 120 000 points): made again no sooner than this after the last was done,
// from the map as it was then, so it does not take a core for good.
constexpr int64_t kProvidedSurfaceEveryNs = 5'000'000'000;
// And the room's planes, a search through every point of it.
constexpr int64_t kRoomEveryNs = 3'000'000'000;

std::string joined(const std::vector<std::string> &names) {
  std::string out;
  for (const auto &name : names)
    out += (out.empty() ? "" : "\n") + name;
  return out;
}

std::shared_ptr<PhPointCloud> pathCloud(const std::vector<PhVector3f> &path) {
  std::vector<PhPointCloud::Point> points;
  points.reserve(path.size());
  for (const PhVector3f &at : path)
    points.push_back({at, PhColor(1.0f, 0.6f, 0.1f), 0.0f});
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

// Keyframes waiting for the segmenter at most: a slow model drops the oldest.
constexpr size_t kMostWaiting = 8;

std::vector<std::string> classList(const std::string &classes) {
  std::vector<std::string> names;
  for (const auto part : PhString::split(classes, ','))
    if (const auto name = PhString::trim(part); !name.empty())
      names.push_back(PhString::toLower(name));
  return names;
}

} // namespace

struct PhSlamResource::Impl {
  PhSlamResource *owner = nullptr;
  std::shared_ptr<PhPoseSensor> pose = std::make_shared<PhPoseSensor>("Pose");
  std::shared_ptr<PhPointCloudSensor> map =
      std::make_shared<PhPointCloudSensor>("Map");
  std::shared_ptr<PhPointCloudSensor> path =
      std::make_shared<PhPointCloudSensor>("Path");
  std::shared_ptr<PhOccupancyGridSensor> occupancy =
      std::make_shared<PhOccupancyGridSensor>("Occupancy");
  std::shared_ptr<PhMeshSensor> surface =
      std::make_shared<PhMeshSensor>("Surface");
  std::shared_ptr<PhMeshSensor> room = std::make_shared<PhMeshSensor>("Room");
  std::shared_ptr<PhPointCloudSensor> classPoints =
      std::make_shared<PhPointCloudSensor>("Classes");
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
  bool roomPlanes = false;
  PhRef<PhModelResource> classModel;
  std::string classes;

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> camera;
  std::string depthSensor;
  PhRef<PhSensorSourceResource> imuSource;
  std::string imuSensor;
  bool useImu = true;
  PhRef<PhSensorSourceResource> odometrySource;
  std::string odometrySensor;
  PhVector3f cameraOnRobot = PhVector3f::Zero();
  PhVector3f cameraOnRobotRotation = PhVector3f::Zero();

  // The camera on the robot's base.
  PhMatrix4f cameraMount() const {
    constexpr float kRadians = 3.14159265358979f / 180.0f;
    PhMatrix4f mount = PhMatrix4f::Identity();
    const PhMatrix3f turn =
        PhQuaternionf::fromEulerYXZ(cameraOnRobotRotation * kRadians)
            .toRotationMatrix();
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c)
        mount(r, c) = turn(r, c);
      mount(r, 3) = cameraOnRobot[r];
    }
    return mount;
  }
  PhSlamSettings settings;
  PhSlamMapOptions mapOptions;
  PhOccupancyOptions occupancyOptions;
  bool autoFloor = true;
  float floorHeight = 0.0f;

  std::atomic<bool> restartAsked{false};
  std::atomic<bool> saveAsked{false};
  std::atomic<bool> surfaceAsked{false};
  std::string surfaceFile;
  std::string lastSurface;
  // Empty: the map's own (TSDF, Surface Nets). Else a surface provider's way.
  std::string surfaceMethod;
  std::atomic<int> keyframes{0};
  std::atomic<bool> tracking{false};
  std::atomic<bool> located{false};

  // The IMU: its own source, else the camera's -- or, behind a Depth Filter,
  // the camera's that the filter reads.
  std::shared_ptr<PhImuSensor> findImu() const {
    if (!useImu)
      return nullptr;
    if (auto *source = imuSource.get())
      return source->find<PhImuSensor>(imuSensor);
    PhSensorSourceResource *device = camera.get();
    for (int hops = 0; device && hops < 4; ++hops) {
      if (auto imu = device->find<PhImuSensor>(imuSensor))
        return imu;
      auto *filter = dynamic_cast<PhDepthFilterResource *>(device);
      device = filter ? filter->getSource().get() : nullptr;
    }
    return nullptr;
  }

  void run(std::stop_token stop);

  // Said in the log and in getLastSurface(): the status line is the
  // tracking's, rewritten every frame.
  // `provided`: a provider's surface, the last made; null for the map's own.
  void writeSurface(const PhSlamMap &built, bool fromProvider,
                    const std::shared_ptr<const PhMesh3d> &provided) {
    if (!fromProvider && !built.options().surface) {
      PH_LOG_WARN("{}: turn on Surface to save one.", owner->getName());
      return;
    }
    if (fromProvider && !provided) {
      PH_LOG_WARN("{}: the surface is still being made.", owner->getName());
      return;
    }
    std::string path;
    {
      std::lock_guard lock(mutex);
      path = surfaceFile;
    }
    if (path.empty()) {
      // PhDateTime, not std::chrono's time zones: Apple's libc++ has none.
      const PhDateTime now = PhDateTime::now();
      path = std::format(
          "project://scans/{} {:04}-{:02}-{:02} {:02}-{:02}-{:02}.glb",
          owner->getName().empty() ? std::string("Surface") : owner->getName(),
          now.year(), now.month(), now.day(), now.hour(), now.minute(),
          now.second());
    }
    std::error_code ec;
    std::filesystem::create_directories(PhFilePath::resolve(path).parent_path(),
                                        ec);
    std::string error;
    if (!phWriteGlb(fromProvider ? *provided : built.surface(), path, error)) {
      PH_LOG_ERROR("{}: {}", owner->getName(), error);
      return;
    }
    {
      std::lock_guard lock(mutex);
      lastSurface = path;
    }
    PH_LOG_INFO("{}: wrote the surface to {}", owner->getName(), path);
    owner->notifyPropertyChanged("lastSurface");
  }
};

void PhSlamResource::Impl::run(std::stop_token stop) {
  std::unique_ptr<PhSlamSession> session;
  PhSlamMap built;
  PhSlamSettings running;
  uint64_t seen = 0, imuSeen = 0, graph = 0, mapSent = 0;
  // The session has had a frame: with legs, the map was placed in their frame.
  // When their poses began to come (host time; 0: not yet).
  bool placed = false;
  int64_t odometrySince = 0;
  int64_t lastMapNs = 0;
  int64_t lastRoomNs = 0;
  uint64_t roomSent = 0;
  std::optional<float> floorSeen;
  std::shared_ptr<PhImuSensor> imuFrom;

  // A provider's surface, made on a thread of its own from a copy of the map.
  struct Skin {
    std::mutex mutex;
    bool done = false;
    std::shared_ptr<const PhMesh3d> mesh;
    std::string error;
  };
  std::shared_ptr<Skin> skin;
  std::jthread skinning;
  std::shared_ptr<const PhMesh3d> provided;
  uint64_t skinnedVersion = 0;
  int64_t lastSkinNs = 0;
  std::string skinProblem;
  bool fromProvider = false;
  std::string surfaceWay, skinnedWay;

  // Keyframes' pictures to the segmenter's thread, their segmentations back.
  struct Picture {
    int64_t id = 0;
    std::shared_ptr<const PhImage> color;
    PhCameraIntrinsics intrinsics;
  };
  struct Segmented {
    int64_t id = 0;
    PhSegmentation segmentation;
    PhCameraIntrinsics intrinsics;
  };
  std::mutex labelMutex;
  std::condition_variable_any labelWake;
  std::deque<Picture> toLabel;
  std::vector<Segmented> segmented;
  std::shared_ptr<PhModelResource> labelModel;
  std::vector<std::string> keepClasses, classNames;
  std::string labelProblem;
  bool labelled = false;
  PhStandingObjects things;
  // Declared after what it uses: it is stopped and joined first.
  std::jthread labeler([&](std::stop_token done) {
    std::unique_ptr<PhSegmenter> segmenter;
    std::string loaded;
    while (!done.stop_requested()) {
      Picture picture;
      std::shared_ptr<PhModelResource> model;
      std::vector<std::string> keep;
      {
        std::unique_lock lock(labelMutex);
        if (!labelWake.wait(lock, done, [&] { return !toLabel.empty(); }))
          break;
        picture = std::move(toLabel.front());
        toLabel.pop_front();
        model = labelModel;
        keep = keepClasses;
      }
      const std::string path = model ? model->path() : std::string();
      if (path != loaded) {
        loaded = path;
        segmenter.reset();
        if (!path.empty())
          if (auto session = model->openWorkerSession())
            segmenter = std::make_unique<PhSegmenter>(std::move(session));
      }
      if (!segmenter || !segmenter->isValid()) {
        std::lock_guard lock(labelMutex);
        labelProblem =
            segmenter ? segmenter->problem() : "The class model does not load.";
        continue;
      }
      segmenter->setClassNames(model->classNameList());
      PhSegmentation segmentation = segmenter->segment(*picture.color);
      phKeepClasses(segmentation, keep, segmenter->classNames());
      std::lock_guard lock(labelMutex);
      labelProblem.clear();
      classNames = segmenter->classNames();
      segmented.push_back(
          {picture.id, std::move(segmentation), picture.intrinsics});
    }
  });
  const auto toBeLabelled = [&](int64_t id, const PhSlamFrame &frame) {
    std::lock_guard lock(labelMutex);
    if (!labelModel || !frame.color)
      return;
    toLabel.push_back({id, frame.color, frame.intrinsics});
    if (toLabel.size() > kMostWaiting)
      toLabel.pop_front();
    labelWake.notify_one();
  };
  // The things in the map, each keeping its id while it stays where it was.
  const auto namedThings = [&](const PhSensorStamp &stamp) {
    std::vector<std::string> names;
    {
      std::lock_guard lock(labelMutex);
      names = classNames;
    }
    PhObjectFrame frame;
    frame.stamp = stamp;
    frame.objects = things.update(built.things(), names);
    objects->publish(std::move(frame));
  };

  PhOccupancyOptions occupying;
  // The map, the path and the occupancy grid, when the map changed and the
  // last went out long enough ago: each is the whole map.
  const auto sendMap = [&](const PhSensorStamp &stamp) {
    const int64_t now = PhFrameStamp::now();
    if (built.version() == mapSent || now - lastMapNs < kMapEveryNs)
      return;
    mapSent = built.version();
    lastMapNs = now;
    PhPointCloudFrame points;
    points.stamp = stamp;
    points.points = std::make_shared<PhPointCloud>(built.points());
    map->publish(std::move(points));
    PhPointCloudFrame route;
    route.stamp = stamp;
    route.points = pathCloud(built.path());
    path->publish(std::move(route));
    // The floor is looked for under where the camera went.
    PhOccupancyOptions asked = occupying;
    if (const auto route = built.path(); !route.empty()) {
      float sum = 0.0f;
      for (const PhVector3f &at : route)
        sum += at.y();
      asked.cameraY = sum / static_cast<float>(route.size());
    }
    PhOccupancyGridFrame grid = phOccupancyGrid(built.grid(), asked);
    grid.stamp = stamp;
    floorSeen =
        grid.cells.empty() ? std::nullopt : std::optional<float>(grid.floorY);
    occupancy->publish(std::move(grid));
    if (labelled) {
      PhPointCloudFrame named;
      named.stamp = stamp;
      std::vector<std::string> names;
      {
        std::lock_guard lock(labelMutex);
        names = classNames;
      }
      named.points = std::make_shared<PhPointCloud>(built.classPoints(names));
      classPoints->publish(std::move(named));
      namedThings(stamp);
    }
    if (built.options().surface) {
      PhMeshFrame skin;
      skin.stamp = stamp;
      skin.mesh = std::make_shared<const PhMesh3d>(built.surface());
      surface->publish(std::move(skin));
    }
  };
  // A provider's surface: published when one is made, and another started
  // when the map has changed since and the last began long enough ago.
  const auto sendProvidedSurface = [&](const PhSensorStamp &stamp) {
    if (skin) {
      std::lock_guard lock(skin->mutex);
      if (skin->done) {
        skinning = {};
        lastSkinNs = PhFrameStamp::now();
        if (skin->mesh) {
          provided = skin->mesh;
          PhMeshFrame shown;
          shown.stamp = stamp;
          shown.mesh = provided;
          surface->publish(std::move(shown));
        }
        // Said once: the status line is the tracking's.
        if (skin->error != skinProblem && !skin->error.empty())
          PH_LOG_WARN("{}: {}", owner->getName(), skin->error);
        skinProblem = skin->error;
        skin.reset();
      }
    }
    // Another way is another surface.
    if (surfaceWay != skinnedWay) {
      skinnedWay = surfaceWay;
      skinnedVersion = 0;
      lastSkinNs = 0;
      provided.reset();
    }
    const int64_t now = PhFrameStamp::now();
    if (!fromProvider || skin || built.keyframeCount() == 0 ||
        built.version() == skinnedVersion ||
        now - lastSkinNs < kProvidedSurfaceEveryNs)
      return;
    skinnedVersion = built.version();
    lastSkinNs = now;
    auto points = std::make_shared<PhPointCloud>(built.points());
    PhSurfaceSettings asked;
    asked.method = surfaceWay;
    // Cells about the map's voxels across it: finer invents detail the
    // points do not have, and costs eight times a level.
    const PhAABB box = points->getBounds();
    const float across = (box.max - box.min).maxCoeff();
    asked.depth = std::clamp(
        static_cast<int>(
            std::ceil(std::log2(std::max(across, 0.1f) /
                                std::max(built.options().resolution, 0.005f)))),
        6, 10);
    // A room's map is open where nothing was seen (a doorway, the far side
    // of a sofa); Poisson closes it, and a tenth of what it made there goes.
    asked.trim = 0.1f;
    // Each point is turned towards where the camera went.
    asked.viewpoints = built.path();
    skin = std::make_shared<Skin>();
    skinning = std::jthread([skin = skin, points, asked](std::stop_token halt) {
      PhThread::setCurrentThreadName("SLAM Surface");
      PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
      PhMesh3d mesh;
      std::string error;
      const bool ok = phBuildSurface(*points, asked, halt, mesh, error);
      std::lock_guard lock(skin->mutex);
      if (ok)
        skin->mesh = std::make_shared<const PhMesh3d>(std::move(mesh));
      skin->error = std::move(error);
      skin->done = true;
    });
  };

  // The room's planes, on a slower clock of their own: the map's last change
  // may have gone out before they were due.
  const auto sendRoom = [&](const PhSensorStamp &stamp) {
    const int64_t now = PhFrameStamp::now();
    bool planes = false;
    {
      std::lock_guard lock(mutex);
      planes = roomPlanes;
    }
    if (planes && built.version() != roomSent && !built.path().empty() &&
        now - lastRoomNs >= kRoomEveryNs) {
      roomSent = built.version();
      lastRoomNs = now;
      // Facing where the camera went.
      PhVector3f inside = PhVector3f::Zero();
      for (const PhVector3f &at : built.path())
        inside = PhVector3f(inside.toEigen() + at.toEigen());
      inside = PhVector3f(inside.toEigen() /
                          static_cast<float>(built.path().size()));
      PhMeshFrame shape;
      shape.stamp = stamp;
      shape.mesh = std::make_shared<const PhMesh3d>(
          phRoomPlanesMesh(phFindRoomPlanes(built.points(), inside)));
      room->publish(std::move(shape));
    }
  };

  const auto startOver = [&] {
    session.reset();
    built.clear();
    graph = 0;
    keyframes = 0;
    tracking = false;
    located = false;
    map->publish({});
    path->publish({});
    occupancy->publish({});
    surface->publish({});
    skinning = {};
    skin.reset();
    provided.reset();
    skinnedVersion = 0;
    lastSkinNs = 0;
    room->publish({});
    classPoints->publish({});
    objects->publish({});
    roomSent = 0;
    things.clear();
    labelled = false;
    std::lock_guard lock(labelMutex);
    toLabel.clear();
    segmented.clear();
  };

  while (!stop.stop_requested()) {
    std::shared_ptr<PhDepthSensor> depth;
    std::shared_ptr<PhImuSensor> imu;
    std::shared_ptr<PhPoseSensor> odometry;
    PhMatrix4f mount = PhMatrix4f::Identity();
    PhSlamSettings settings;
    PhSlamMapOptions options;
    {
      std::lock_guard lock(mutex);
      PhOccupancyOptions asked = occupancyOptions;
      if (!autoFloor)
        asked.floorY = floorHeight;
      // Other heights are another grid of the same map: it goes out again.
      if (asked.obstacleLow != occupying.obstacleLow ||
          asked.obstacleHigh != occupying.obstacleHigh ||
          asked.floorTolerance != occupying.floorTolerance ||
          asked.floorY != occupying.floorY)
        mapSent = 0;
      occupying = asked;
      if (auto *device = camera.get())
        depth = device->find<PhDepthSensor>(depthSensor);
      imu = findImu();
      if (auto *source = odometrySource.get())
        odometry = source->find<PhPoseSensor>(odometrySensor);
      mount = cameraMount();
      settings = this->settings;
      options = mapOptions;
      // A provider's surface is made from the points: the map's own distance
      // field is not needed.
      surfaceWay = surfaceMethod;
      fromProvider = options.surface && !surfaceWay.empty();
      if (fromProvider)
        options.surface = false;
      std::lock_guard labelLock(labelMutex);
      labelModel = classModel.shared();
      keepClasses = classList(classes);
    }
    // What the segmenter made of keyframes' pictures, into the map.
    {
      std::vector<Segmented> done;
      {
        std::lock_guard lock(labelMutex);
        done.swap(segmented);
      }
      for (const Segmented &result : done) {
        built.labelKeyframe(result.id, result.segmentation, result.intrinsics);
        labelled = true;
      }
    }
    built.setOptions(options);
    if (restartAsked.exchange(false) || settings.method != running.method ||
        settings.mapFile != running.mapFile ||
        settings.localizeOnly != running.localizeOnly ||
        settings.maxDepth != running.maxDepth ||
        settings.options != running.options)
      startOver();
    running = settings;
    if (imu != imuFrom) {
      imuFrom = imu;
      imuSeen = imu ? imu->frameCount() : 0;
    }

    if (!depth) {
      owner->status().report(PhDiagnostic::info("Choose a depth camera."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }
    if (!session) {
      std::string error;
      PhSlamSettings opening = settings;
      opening.mapFile = settings.mapFile.empty()
                            ? std::string()
                            : PhFilePath::resolveString(settings.mapFile);
      session = phCreateSlamSession(opening, error);
      placed = false;
      odometrySince = 0;
      if (!session) {
        owner->status().report(PhDiagnostic::error(error));
        owner->waitWorker(stop, std::chrono::seconds(1));
        continue;
      }
    }

    if (saveAsked.exchange(false)) {
      std::string error;
      if (settings.mapFile.empty())
        owner->status().report(
            PhDiagnostic::warning("Say which map file to save to."));
      else if (!session->save(PhFilePath::resolveString(settings.mapFile),
                              error))
        owner->status().report(PhDiagnostic::error(error));
    }
    if (surfaceAsked.exchange(false))
      writeSurface(built, fromProvider, provided);

    const uint64_t count = depth->frameCount();
    const auto sample = depth->latest();
    if (count == seen || !sample || !sample->depth) {
      // What changed since the last frame still goes out: the map's last
      // keyframes come after the frame that made them.
      if (sample) {
        sendMap(sample->stamp);
        sendProvidedSurface(sample->stamp);
        sendRoom(sample->stamp);
      }
      owner->waitWorker(stop, std::chrono::milliseconds(2));
      continue;
    }
    seen = count;

    PhSlamFrame frame;
    frame.depth = sample->depth;
    frame.color = sample->color;
    frame.intrinsics = sample->intrinsics;
    std::vector<PhImuFrame> readings;
    if (imu) {
      for (const auto &reading : imu->since(imuSeen))
        readings.push_back(*reading);
      imuSeen = imu->frameCount();
    }
    // One clock for the frame and its IMU. A camera reaches the host tens of
    // milliseconds after its IMU does, so on arrival times the IMU's turn is
    // matched to the wrong picture; the device's own clock, which both carry,
    // has them where they were measured.
    // Only the camera's own IMU shares its clock.
    const bool deviceClock =
        !imuSource.get() && sample->stamp.deviceTimeNs != 0 &&
        std::ranges::all_of(readings, [](const PhImuFrame &reading) {
          return reading.stamp.deviceTimeNs != 0;
        });
    frame.timeNs =
        deviceClock ? sample->stamp.deviceTimeNs : sample->stamp.hostTimeNs;
    for (PhImuFrame &reading : readings) {
      if (deviceClock)
        reading.stamp.hostTimeNs = reading.stamp.deviceTimeNs;
      frame.imu.push_back(reading);
    }
    if (imu) {
      // Both poses are on their device; a separate IMU is taken as sitting
      // where the camera does.
      if (!imuSource.get())
        frame.imuToOptical = depth->toDevice().inverse() * imu->toDevice();
    }

    // Where the legs had the camera when the picture was taken: both on
    // arrival times, the odometry's samples interpolated.
    if (odometry)
      if (auto base = phPoseAt(*odometry, sample->stamp.hostTimeNs)) {
        PhMatrix4f at = PhMatrix4f::Identity();
        const PhMatrix3f turn = base->rotation.normalized().toRotationMatrix();
        for (int r = 0; r < 3; ++r) {
          for (int c = 0; c < 3; ++c)
            at(r, c) = turn(r, c);
          at(r, 3) = base->position[r];
        }
        frame.odometry = at * mount;
      }
    // With legs, the map starts in their frame, at their pose: until they
    // have one, a frame would start it at the camera instead (tilted as the
    // camera is), so it waits -- and for a second more, as the attitude of
    // odometry that has just started is not to be trusted yet (it settles
    // from its first samples), and the map keeps the tilt it starts with.
    if (odometry && !placed) {
      if (frame.odometry && !odometrySince)
        odometrySince = sample->stamp.hostTimeNs;
      if (!frame.odometry ||
          sample->stamp.hostTimeNs - odometrySince < kOdometrySettleNs) {
        owner->status().report(PhDiagnostic::info("Waiting for the odometry."));
        continue;
      }
    }
    placed = true;

    PhSlamResult result;
    std::string error;
    if (!session->process(frame, result, error)) {
      owner->status().report(PhDiagnostic::error(error));
      owner->setStreaming(false);
      continue;
    }
    if (result.keyframe) {
      built.addKeyframe(*result.keyframe, frame, result.pose);
      toBeLabelled(*result.keyframe, frame);
    }
    if (result.graphVersion != graph) {
      graph = result.graphVersion;
      const auto believed = session->keyframes();
      // Keyframes of a map that was loaded, which this map has not seen.
      for (const PhSlamKeyframe &keyframe : believed) {
        PhSlamFrame seen;
        if (!built.hasKeyframe(keyframe.id) &&
            session->keyframeFrame(keyframe.id, seen)) {
          built.addKeyframe(keyframe.id, seen, keyframe.pose);
          toBeLabelled(keyframe.id, seen);
        }
      }
      built.updatePoses(believed);
    }
    keyframes = static_cast<int>(built.keyframeCount());
    tracking = result.tracking;
    located = result.located;

    PhPoseFrame where;
    where.stamp = sample->stamp;
    where.position =
        PhVector3f(result.pose(0, 3), result.pose(1, 3), result.pose(2, 3));
    where.rotation =
        PhQuaternionf(PhMatrix3f(result.pose.toEigen().block<3, 3>(0, 0)))
            .normalized();
    pose->publish(where);

    sendMap(sample->stamp);
    sendProvidedSurface(sample->stamp);
    sendRoom(sample->stamp);

    owner->setStreaming(true);
    const std::string said =
        std::format("{} keyframes{}{}{}{}", built.keyframeCount(),
                    floorSeen ? std::format(", floor at {:.2f} m", *floorSeen)
                              : std::string(", no floor seen yet"),
                    result.located ? "" : ", not found in the loaded map yet",
                    result.note.empty() ? "" : ", ", result.note);
    std::string classProblem;
    {
      std::lock_guard lock(labelMutex);
      classProblem = labelProblem;
    }
    if (!classProblem.empty())
      owner->status().report(PhDiagnostic::warning(
          "Tracking without classes: " + classProblem + " " + said));
    else
      owner->status().report(
          result.tracking ? PhDiagnostic::ok("Tracking: " + said)
                          : PhDiagnostic::warning(
                                "Lost: move back to somewhere seen. " + said));
  }
  owner->setStreaming(false);
}

PhSlamResource::PhSlamResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // The map's points are in scene axes, as a tracker's floor is.
  _impl->map->setToDevice(phSensorOpticalToScene());
  _impl->path->setToDevice(phSensorOpticalToScene());
  _impl->occupancy->setToDevice(phSensorOpticalToScene());
  _impl->surface->setToDevice(phSensorOpticalToScene());
  _impl->room->setToDevice(phSensorOpticalToScene());
  _impl->classPoints->setToDevice(phSensorOpticalToScene());
  _impl->objects->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->pose, _impl->map, _impl->path, _impl->occupancy,
              _impl->surface, _impl->room, _impl->classPoints, _impl->objects});
}

PhSlamResource::~PhSlamResource() { stopWorker(); }

void PhSlamResource::onEnable() {
  status().info("Starting.");
  startWorker(
      "SLAM", [this](std::stop_token stop) { _impl->run(stop); },
      PhThread::Priority::Normal);
}

void PhSlamResource::onDisable() { stopWorker(); }

#define PH_SLAM_REF(Name, member, property)                                    \
  PhRef<PhSensorSourceResource> PhSlamResource::get##Name() const {            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member.shared();                                             \
  }                                                                            \
  void PhSlamResource::set##Name(PhRef<PhSensorSourceResource> given) {        \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = given.get() == this ? nullptr : given.shared();          \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_SLAM_REF(Camera, camera, "camera")
PH_SLAM_REF(ImuSource, imuSource, "imuSource")
PH_SLAM_REF(OdometrySource, odometrySource, "odometrySource")
#undef PH_SLAM_REF

#define PH_SLAM_VALUE(Type, Get, Set, member, property, value)                 \
  Type PhSlamResource::Get() const {                                           \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhSlamResource::Set(Type given) {                                       \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_SLAM_VALUE(bool, getUseImu, setUseImu, useImu, "useImu", given)
PH_SLAM_VALUE(PhVector3f, getCameraOnRobot, setCameraOnRobot, cameraOnRobot,
              "cameraOnRobot", given)
PH_SLAM_VALUE(PhVector3f, getCameraOnRobotRotation, setCameraOnRobotRotation,
              cameraOnRobotRotation, "cameraOnRobotRotation", given)
PH_SLAM_VALUE(bool, getLocalizeOnly, setLocalizeOnly, settings.localizeOnly,
              "localizeOnly", given)
PH_SLAM_VALUE(float, getMaxDepth, setMaxDepth, mapOptions.maxDepth, "maxDepth",
              std::max(given, 0.1f))
PH_SLAM_VALUE(float, getResolution, setResolution, mapOptions.resolution,
              "resolution", std::max(given, 0.005f))
PH_SLAM_VALUE(int, getStride, setStride, mapOptions.stride, "stride",
              std::clamp(given, 1, 16))
PH_SLAM_VALUE(bool, getSurface, setSurface, mapOptions.surface, "surface",
              given)
PH_SLAM_VALUE(bool, getRoomPlanes, setRoomPlanes, roomPlanes, "roomPlanes",
              given)
PH_SLAM_VALUE(PhRef<PhModelResource>, getClassModel, setClassModel, classModel,
              "classModel", given.shared())
PH_SLAM_VALUE(float, getObstacleLow, setObstacleLow,
              occupancyOptions.obstacleLow, "obstacleLow",
              std::max(given, 0.0f))
PH_SLAM_VALUE(float, getObstacleHigh, setObstacleHigh,
              occupancyOptions.obstacleHigh, "obstacleHigh",
              std::max(given, 0.01f))
PH_SLAM_VALUE(bool, getAutoFloor, setAutoFloor, autoFloor, "autoFloor", given)
PH_SLAM_VALUE(float, getFloorHeight, setFloorHeight, floorHeight, "floorHeight",
              given)
#undef PH_SLAM_VALUE

// The SLAM's own depth cut follows the map's: what is left out of one is
// noise to the other too.
#define PH_SLAM_TEXT(Get, Set, member, property)                               \
  const std::string &PhSlamResource::Get() const { return _impl->member; }     \
  void PhSlamResource::Set(const std::string &given) {                         \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = given;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_SLAM_TEXT(getDepthSensor, setDepthSensor, depthSensor, "depthSensor")
PH_SLAM_TEXT(getImuSensor, setImuSensor, imuSensor, "imuSensor")
PH_SLAM_TEXT(getOdometrySensor, setOdometrySensor, odometrySensor,
             "odometrySensor")
PH_SLAM_TEXT(getMethod, setMethod, settings.method, "method")
PH_SLAM_TEXT(getMapFile, setMapFile, settings.mapFile, "mapFile")
PH_SLAM_TEXT(getClasses, setClasses, classes, "classes")
PH_SLAM_TEXT(getSurfaceMethod, setSurfaceMethod, surfaceMethod, "surfaceMethod")
#undef PH_SLAM_TEXT

std::map<std::string, std::string> PhSlamResource::getOptions() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.options;
}

void PhSlamResource::setOptions(
    const std::map<std::string, std::string> &options) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.options = options;
  }
  notifyPropertyChanged("options");
}

int PhSlamResource::getMinKeyframes() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->mapOptions.minPoints);
}

void PhSlamResource::setMinKeyframes(int keyframes) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->mapOptions.minPoints = static_cast<uint32_t>(std::max(keyframes, 1));
  }
  notifyPropertyChanged("minKeyframes");
}

std::string PhSlamResource::getDepthSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhDepthFrame::kKind) : std::string();
}

std::string PhSlamResource::getImuSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device =
      _impl->imuSource.get() ? _impl->imuSource.get() : _impl->camera.get();
  return device ? device->getSensorListStr(PhImuFrame::kKind) : std::string();
}

std::string PhSlamResource::getOdometrySensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *source = _impl->odometrySource.get();
  return source ? source->getSensorListStr(PhPoseFrame::kKind) : std::string();
}

std::string PhSlamResource::getMethodListStr() const {
  return joined(phSlamMethodNames());
}

std::string PhSlamResource::getSurfaceMethodListStr() const {
  return joined(phSurfaceMethodNames());
}

int PhSlamResource::getKeyframeCount() const { return _impl->keyframes; }

bool PhSlamResource::isTracking() const { return _impl->tracking; }

bool PhSlamResource::isLocated() const { return _impl->located; }

void PhSlamResource::reset() {
  _impl->restartAsked = true;
  wakeWorker();
}

void PhSlamResource::saveSurface() {
  _impl->surfaceAsked = true;
  wakeWorker();
}

const std::string &PhSlamResource::getSurfaceFile() const {
  return _impl->surfaceFile;
}

void PhSlamResource::setSurfaceFile(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfaceFile = path;
  }
  notifyPropertyChanged("surfaceFile");
}

std::string PhSlamResource::getLastSurface() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lastSurface;
}

void PhSlamResource::saveMap() {
  _impl->saveAsked = true;
  wakeWorker();
}

#define PH_SLAM_PROPERTY(name, Get, Set)                                       \
  property(name, &PhSlamResource::Get, &PhSlamResource::Set)

PH_REGISTRATION {
  PhType<PhSlamResource>("SlamResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "map")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("SLAM"))
      .type_meta(PhMeta::Description,
                 "A moving depth camera mapping where it goes while finding "
                 "where it is in that map: Pose, Map and Path. The way of "
                 "doing it comes from a plugin (RTAB-Map).")
      .method("getDepthSensorListStr", &PhSlamResource::getDepthSensorListStr)
      .meta(PhMeta::ReadOnly, true)
      .method("getImuSensorListStr", &PhSlamResource::getImuSensorListStr)
      .meta(PhMeta::ReadOnly, true)
      .method("getMethodListStr", &PhSlamResource::getMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .method("getOdometrySensorListStr",
              &PhSlamResource::getOdometrySensorListStr)
      .meta(PhMeta::ReadOnly, true)
      .PH_SLAM_PROPERTY("camera", getCamera, setCamera)
      .meta(PhMeta::Description,
            "The depth camera: a camera, or a Depth Filter in front of one.")
      .property(
          "depthSensor",
          [](const PhSlamResource &r) { return r.getDepthSensor(); },
          [](PhSlamResource &r, const std::string &v) { r.setDepthSensor(v); })
      .meta("options_method", "getDepthSensorListStr")
      .meta(PhMeta::Description,
            "Which of the camera's depth sensors, by name. Empty is its "
            "first.")
      .PH_SLAM_PROPERTY("useImu", getUseImu, setUseImu)
      .meta(PhMeta::Description,
            "Use an IMU's motion between frames, and its gravity for up, when "
            "there is one and the way of mapping takes it.")
      .PH_SLAM_PROPERTY("imuSource", getImuSource, setImuSource)
      .meta(PhMeta::Description,
            "Where the IMU is, when it is not the camera's own. Taken as "
            "sitting where the camera does.")
      .property(
          "imuSensor", [](const PhSlamResource &r) { return r.getImuSensor(); },
          [](PhSlamResource &r, const std::string &v) { r.setImuSensor(v); })
      .meta("options_method", "getImuSensorListStr")
      .meta(PhMeta::Description, "Which IMU, by name. Empty is the first.")
      .PH_SLAM_PROPERTY("odometrySource", getOdometrySource, setOdometrySource)
      .meta(PhMeta::Description,
            "Where the robot's legs or wheels say it is: a ROS Device with "
            "its Odometry topic, or anything with a Pose sensor. Used to "
            "guess each step and to carry on where the camera sees nothing, "
            "and the map starts in its frame (level, where it has the "
            "camera). Empty: none, and the map starts at the camera.")
      .property(
          "odometrySensor",
          [](const PhSlamResource &r) { return r.getOdometrySensor(); },
          [](PhSlamResource &r, const std::string &v) {
            r.setOdometrySensor(v);
          })
      .meta("options_method", "getOdometrySensorListStr")
      .meta(PhMeta::Description,
            "Which Pose sensor, by name. Empty is the first.")
      .PH_SLAM_PROPERTY("cameraOnRobot", getCameraOnRobot, setCameraOnRobot)
      .meta(PhMeta::Description,
            "Where the camera sits on the robot's base, in metres: x right, "
            "y up, z forward of the base's origin.")
      .PH_SLAM_PROPERTY("cameraOnRobotRotation", getCameraOnRobotRotation,
                        setCameraOnRobotRotation)
      .meta(PhMeta::Description,
            "How the camera is turned on the base, in degrees as a node's "
            "rotation is (x tilts it down, y turns it right).")
      .property(
          "method", [](const PhSlamResource &r) { return r.getMethod(); },
          [](PhSlamResource &r, const std::string &v) { r.setMethod(v); })
      .meta(PhMeta::ProviderKind, "slam")
      .meta("options_method", "getMethodListStr")
      .meta(PhMeta::Description,
            "The way of mapping, from the plugins there are. Empty is the "
            "first.")
      .property(
          "mapFile", [](const PhSlamResource &r) { return r.getMapFile(); },
          [](PhSlamResource &r, const std::string &v) { r.setMapFile(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "A map saved before (Save Map), to start from; Save Map writes "
            "it. Empty, or a file not there yet, starts a new one.")
      .PH_SLAM_PROPERTY("localizeOnly", getLocalizeOnly, setLocalizeOnly)
      .meta(PhMeta::Description,
            "With a map file: find where the camera is in it and follow, "
            "adding nothing to it.")
      .PH_SLAM_PROPERTY("options", getOptions, setOptions)
      .meta(PhMeta::Description,
            "The way of mapping's own settings, by its names: RTAB-Map's "
            "Odom/ImageDecimation, Rtabmap/DetectionRate, Reg/Strategy... "
            "Changing them starts again.")
      .PH_SLAM_PROPERTY("maxDepth", getMaxDepth, setMaxDepth)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Readings further than this many metres are left out: a depth "
            "camera's error grows with distance.")
      .PH_SLAM_PROPERTY("resolution", getResolution, setResolution)
      .meta(PhMeta::Min, 0.005f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description, "The side of the map's voxels, in metres.")
      .PH_SLAM_PROPERTY("stride", getStride, setStride)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description,
            "Every how many depth pixels, each way, go into the map.")
      .PH_SLAM_PROPERTY("surface", getSurface, setSurface)
      .meta(PhMeta::Description,
            "Also the map's surface as triangles (the Surface sensor), made "
            "as surfaceMethod says. Its own way (the keyframes' depth "
            "averaged into a distance field, its zero crossing meshed) is "
            "several times the work of the points alone.")
      .property(
          "surfaceMethod",
          [](const PhSlamResource &r) { return r.getSurfaceMethod(); },
          [](PhSlamResource &r, const std::string &v) {
            r.setSurfaceMethod(v);
          })
      .meta(PhMeta::ProviderKind, "surface")
      .meta("options_method", "getSurfaceMethodListStr")
      .meta(PhMeta::Description,
            "How the surface is made. Empty: the map's own -- a distance "
            "field meshed, quick, kept up as the map grows, open where "
            "nothing was seen. A plugin's (Open3D Poisson): closed and "
            "smooth, made from the map's points every few seconds.")
      .method("getSurfaceMethodListStr",
              &PhSlamResource::getSurfaceMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .PH_SLAM_PROPERTY("roomPlanes", getRoomPlanes, setRoomPlanes)
      .meta(PhMeta::Description,
            "Also the room's flat parts as a simple model (the Room sensor): "
            "the floor, the walls, the ceiling and tables, found in the map "
            "every few seconds.")
      .PH_SLAM_PROPERTY("classModel", getClassModel, setClassModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A segmentation model (.onnx: Mask R-CNN, LRASPP, DeepLabV3, "
            "SegFormer) for what is in the map: each keyframe's picture is "
            "segmented and its classes voted into the voxels it saw (the "
            "Classes and Objects sensors). Empty: no classes.")
      .property(
          "classes", [](const PhSlamResource &r) { return r.getClasses(); },
          [](PhSlamResource &r, const std::string &v) { r.setClasses(v); })
      .meta(PhMeta::Description,
            "Class names to keep, comma-separated (\"person, chair\"); "
            "empty keeps all.")
      .PH_SLAM_PROPERTY("minKeyframes", getMinKeyframes, setMinKeyframes)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "A voxel is in the map once this many keyframes saw it: 2 drops "
            "what one glance alone made up.")
      .PH_SLAM_PROPERTY("obstacleLow", getObstacleLow, setObstacleLow)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Occupancy: how high over the floor, in metres, something is in "
            "the way. Lower is the floor's own roughness: a rug, a "
            "threshold.")
      .PH_SLAM_PROPERTY("obstacleHigh", getObstacleHigh, setObstacleHigh)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "Occupancy: up to how high over the floor, in metres -- the "
            "robot's height. What is above it passes over.")
      .PH_SLAM_PROPERTY("autoFloor", getAutoFloor, setAutoFloor)
      .meta(PhMeta::Description,
            "Find the floor in the map (its lowest wide layer); off, it is "
            "at Floor Height.")
      .PH_SLAM_PROPERTY("floorHeight", getFloorHeight, setFloorHeight)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "The floor's height in the map, in metres, when it is not found: "
            "without odometry the map starts where the camera did, so this "
            "is minus the camera's height over the floor then.")
      .readonly_property("keyframeCount", &PhSlamResource::getKeyframeCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("tracking", &PhSlamResource::isTracking)
      .meta(PhMeta::Transient, true)
      .readonly_property("located", &PhSlamResource::isLocated)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The pose is in the map's frame: true once mapping, but with a "
            "map file loaded only after the camera has been found in it "
            "again (until then the pose is in a frame of this run's own).")
      .method("reset", &PhSlamResource::reset)
      .meta(PhMeta::AssetAction, "Reset")
      .meta(PhMeta::Description,
            "Start again from nothing, or from the map file.")
      .method("saveMap", &PhSlamResource::saveMap)
      .meta(PhMeta::AssetAction, "Save Map")
      .meta(PhMeta::Description, "Write the map to the map file.")
      .property(
          "surfaceFile",
          [](const PhSlamResource &r) { return r.getSurfaceFile(); },
          [](PhSlamResource &r, const std::string &v) { r.setSurfaceFile(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "glTF binary (*.glb)")
      .meta(PhMeta::Description,
            "Where Save Surface writes the surface (project:// works); it is "
            "overwritten. Empty names a new one in the project's scans "
            "folder each time.")
      .method("saveSurface", &PhSlamResource::saveSurface)
      .meta(PhMeta::AssetAction, "Save Surface")
      .meta(PhMeta::Description,
            "Write the surface as it is now to a .glb (with Surface on): a "
            "model to drop into a scene, or to open in Blender.")
      .readonly_property("lastSurface", &PhSlamResource::getLastSurface)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The surface file last written.");
}
