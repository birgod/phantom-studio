#include "PhPointCloudTrackerResource.hpp"
#include "PhDepthCamera.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhObjectMap.hpp"
#include "PhObjectTracking.hpp"
#include "PhReflection.hpp"
#include "PhSensor.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhTrackingZoneResource.hpp"
#include "PhVideoFramePool.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <numbers>
#include <span>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr int64_t kOldestFrameNs = 1'000'000'000;
constexpr int64_t kClockQuietNs = 250'000'000;
constexpr int64_t kStepWithNothingNs = 100'000'000;
constexpr int kMapSize = 512;
constexpr double kBetweenMaps = 1.0 / 15.0;
constexpr double kLearningSeconds = 1.0;
// Enough of a picture for RANSAC to find its floor in, and few enough that it
// does so at once.
constexpr size_t kFloorPoints = 20000;
constexpr float kFloorTolerance = 0.02f;
// Below the floor, still the floor (and on the map): a camera's depth wobbles.
constexpr float kBelowFloor = 0.5f;

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

// A source's sensor that shows points: the one named, or the first point
// cloud, or the first depth, or the first of any other kind that has points.
// Not things already made into points of something else: a body's joints,
// tracked objects.
std::shared_ptr<PhSensor> pointsOf(const PhDeviceResource &device,
                                   const std::string &name) {
  std::shared_ptr<PhSensor> best;
  int bestRank = 99;
  for (const auto &sensor : device.getSensors()) {
    if (!sensor || !sensor->hasPoints() ||
        sensor->kind() == PhObjectFrame::kKind ||
        sensor->kind() == PhSkeletonFrame::kKind)
      continue;
    if (!name.empty()) {
      if (sensor->name() == name)
        return sensor;
      continue;
    }
    const int rank = sensor->kind() == PhPointCloudFrame::kKind ? 0
                     : sensor->kind() == PhDepthFrame::kKind    ? 1
                                                                : 2;
    if (rank < bestRank) {
      best = sensor;
      bestRank = rank;
    }
  }
  return best;
}

PhFloorPlacement placementOf(const std::vector<PhVector3f> &positions,
                             const std::vector<PhVector3f> &rotations,
                             size_t i) {
  PhFloorPlacement placement;
  if (i < positions.size()) {
    placement.x = positions[i].x();
    placement.height = positions[i].y();
    placement.z = positions[i].z();
  }
  if (i < rotations.size()) {
    placement.yaw = rotations[i].x();
    placement.tilt = rotations[i].y();
    placement.roll = rotations[i].z();
  }
  return placement;
}

struct Transform {
  float m[3][4];
  explicit Transform(const PhMatrix4f &matrix) {
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 4; ++c)
        m[r][c] = matrix(r, c);
  }
  PhVector3f operator()(const PhVector3f &p) const {
    return PhVector3f(
        m[0][0] * p.x() + m[0][1] * p.y() + m[0][2] * p.z() + m[0][3],
        m[1][0] * p.x() + m[1][1] * p.y() + m[1][2] * p.z() + m[1][3],
        m[2][0] * p.x() + m[2][1] * p.y() + m[2][2] * p.z() + m[2][3]);
  }
};

// Each point of a cloud, in whatever layout it has.
template <typename F> void eachPoint(const PhPointCloud &cloud, F &&f) {
  const uint32_t count = cloud.getPointCount();
  if (cloud.isPacked()) {
    const auto *points = reinterpret_cast<const PhPointCloud::PackedPoint *>(
        cloud.getPointData().data());
    for (uint32_t i = 0; i < count; ++i)
      f(points[i].position);
    return;
  }
  PhVector3f p;
  for (uint32_t i = 0; i < count; ++i)
    if (cloud.readPosition(i, p))
      f(p);
}

} // namespace

struct PhPointCloudTrackerResource::Impl {
  PhPointCloudTrackerResource *owner = nullptr;
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
  std::shared_ptr<PhPointCloudSensor> points =
      std::make_shared<PhPointCloudSensor>("Points");
  std::shared_ptr<PhCameraSensor> map = std::make_shared<PhCameraSensor>("Map");

  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhDeviceResource>> sources;
  std::string sensor;
  int stride = 2;
  std::vector<PhVector3f> positions;
  std::vector<PhVector3f> rotations;
  float lowest = 0.03f;
  float highest = 2.5f;
  PhVector2f areaMin = PhVector2f(0.0f, 0.0f);
  PhVector2f areaMax = PhVector2f(0.0f, 0.0f);
  std::vector<std::shared_ptr<PhTrackingZoneResource>> zones;
  PhTrackingMapView mapView = PhTrackingMapView::Top;
  float cellSize = 0.03f;
  int fewestPoints = 3;
  float groupDistance = 0.08f;
  float smallestObject = 0.04f;
  float largestObject = 0.0f;
  PhObjectTrackerOptions options;
  float backgroundMargin = 0.03f;
  std::vector<float> background;
  std::string status = "Not in use.";

  std::atomic<bool> floorAsked{false};
  std::atomic<bool> learnAsked{false};
  std::atomic<bool> learning{false};
  std::jthread worker;

  void say(const std::string &text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = text;
    }
    owner->notifyPropertyChanged("status");
  }

  // Height, tilt and roll from each source's floor, written into the
  // placements.
  void fitFloors(const std::vector<std::shared_ptr<PhSensor>> &sensors,
                 const std::vector<std::shared_ptr<PhPointCloud>> &clouds) {
    std::vector<PhVector3f> placed, turned;
    {
      std::lock_guard lock(mutex);
      placed = positions;
      turned = rotations;
    }
    placed.resize(sensors.size(), PhVector3f(0.0f, 1.0f, 0.0f));
    turned.resize(sensors.size(), PhVector3f(0.0f, 0.0f, 0.0f));
    std::string report;
    int found = 0;
    for (size_t i = 0; i < sensors.size(); ++i) {
      if (!sensors[i] || !clouds[i] || clouds[i]->getPointCount() == 0)
        continue;
      const Transform toDevice(sensors[i]->toDevice());
      const uint32_t count = clouds[i]->getPointCount();
      const uint32_t every =
          std::max<uint32_t>(1, count / static_cast<uint32_t>(kFloorPoints));
      std::vector<PhVector3f> sample;
      sample.reserve(kFloorPoints + 1);
      uint32_t at = 0;
      eachPoint(*clouds[i], [&](const PhVector3f &p) {
        if (at++ % every == 0)
          sample.push_back(toDevice(p));
      });
      const PhFloorFit fit =
          phFindFloor(sample, placementOf(placed, turned, i), kFloorTolerance);
      if (!report.empty())
        report += ' ';
      if (!fit.found) {
        report += std::format("Source {} sees no floor.", i + 1);
        continue;
      }
      placed[i] =
          PhVector3f(placed[i].x(), fit.placement.height, placed[i].z());
      turned[i] =
          PhVector3f(turned[i].x(), fit.placement.tilt, fit.placement.roll);
      ++found;
      report += std::format(
          "Source {}: {:.2f} m over the floor, tilted {:.1f} and rolled {:.1f} "
          "degrees ({:.0f}% of what it sees is the floor).",
          i + 1, fit.placement.height, fit.placement.tilt, fit.placement.roll,
          100.0 * static_cast<double>(fit.inliers) /
              static_cast<double>(std::max<size_t>(sample.size(), 1)));
    }
    if (found > 0) {
      {
        std::lock_guard lock(mutex);
        positions = placed;
        rotations = turned;
      }
      owner->notifyPropertyChanged("positions");
      owner->notifyPropertyChanged("rotations");
    }
    say(report.empty() ? std::string("Nothing was seen to find a floor in.")
                       : report);
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("CloudTracker");
    PhObjectTracker tracker;
    PhZoneDwell dwell;
    PhVideoFramePool pool;
    PhFloorBackground knownBackground;
    std::vector<float> loadedBackground;
    bool backgroundLoaded = false;
    std::vector<PhFloorGrid> learned;
    Clock::time_point learnStart;
    std::vector<uint64_t> seenClock;
    int64_t lastStep = 0;
    uint64_t sequence = 0;
    auto lastMap = Clock::now() - std::chrono::seconds(1);
    auto lastReport = Clock::now();
    // A Find Floor's answer stays up for a while before the running count.
    auto quietUntil = Clock::now();
    int steps = 0;
    std::vector<int64_t> keyOfKept;

    while (!stop.stop_requested()) {
      std::vector<std::shared_ptr<PhSensor>> sensors;
      std::vector<PhVector3f> placed, turned;
      PhVector2f low, high;
      std::vector<PhTrackingZone> zoneList;
      PhTrackingMapView mapShows;
      float bottom, top, cell, distance, smallest, biggest, margin;
      int fewest, every;
      {
        std::lock_guard lock(mutex);
        for (const auto &source : sources)
          sensors.push_back(source ? pointsOf(*source, sensor) : nullptr);
        placed = positions;
        turned = rotations;
        low = areaMin;
        high = areaMax;
        for (const auto &zone : zones)
          if (zone)
            zoneList.push_back(zone->getZone());
        mapShows = mapView;
        bottom = lowest;
        top = highest;
        cell = cellSize;
        distance = groupDistance;
        fewest = fewestPoints;
        smallest = smallestObject;
        biggest = largestObject;
        margin = backgroundMargin;
        every = stride;
        tracker.options = options;
        if (!backgroundLoaded || loadedBackground != background) {
          loadedBackground = background;
          knownBackground.load(loadedBackground);
          backgroundLoaded = true;
        }
      }
      seenClock.resize(sensors.size(), 0);

      const int64_t now = PhFrameStamp::now();
      int clock = -1;
      int alive = 0;
      std::vector<char> fresh(sensors.size(), 0);
      for (size_t i = 0; i < sensors.size(); ++i) {
        if (!sensors[i])
          continue;
        const int64_t taken = sensors[i]->latestTimeNs();
        if (taken == 0 || now - taken >= kOldestFrameNs)
          continue;
        fresh[i] = 1;
        ++alive;
        if (clock < 0 && now - taken < kClockQuietNs)
          clock = static_cast<int>(i);
      }
      bool due = false;
      if (clock >= 0) {
        const uint64_t count = sensors[clock]->frameCount();
        due = count != seenClock[clock];
        seenClock[clock] = count;
      } else {
        due = now - lastStep >= kStepWithNothingNs;
      }
      if (!due) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      const float dt =
          lastStep ? static_cast<float>(now - lastStep) / 1e9f : 0.0f;
      lastStep = now;

      PhSensorViewParams view;
      view.stride = every;
      std::vector<std::shared_ptr<PhPointCloud>> clouds(sensors.size());
      for (size_t i = 0; i < sensors.size(); ++i)
        if (fresh[i])
          clouds[i] = sensors[i]->latestPoints(view);

      if (floorAsked.exchange(false)) {
        fitFloors(sensors, clouds);
        quietUntil = Clock::now() + std::chrono::seconds(8);
        // The placements have just changed: what was followed was where it
        // used to be put. This step goes on with the new ones.
        tracker.reset();
        std::lock_guard lock(mutex);
        placed = positions;
        turned = rotations;
      }

      if (learnAsked.exchange(false)) {
        learned.clear();
        learnStart = Clock::now();
        learning = true;
        owner->notifyPropertyChanged("isLearning");
      }

      // Each source's points over the floor, into cells.
      const bool limited = low.x() != high.x() && low.y() != high.y();
      const PhVector2f areaLow(std::min(low.x(), high.x()),
                               std::min(low.y(), high.y()));
      const PhVector2f areaHigh(std::max(low.x(), high.x()),
                                std::max(low.y(), high.y()));
      PhFloorGrid grid(cell);
      PhFloorGrid learningGrid(cell);
      kept.clear();
      keyOfKept.clear();
      around.clear();
      bool any = false;
      PhVector2f seenLow(0.0f, 0.0f), seenHigh(0.0f, 0.0f);
      size_t total = 0;
      for (size_t i = 0; i < sensors.size(); ++i) {
        if (!clouds[i])
          continue;
        const Transform toFloor(
            phFloorFromDevice(placementOf(placed, turned, i)) *
            sensors[i]->toDevice());
        uint32_t index = 0;
        eachPoint(*clouds[i], [&](const PhVector3f &raw) {
          const PhVector3f p = toFloor(raw);
          if (!std::isfinite(p.x()) || !std::isfinite(p.y()) ||
              !std::isfinite(p.z()) || p.y() < -kBelowFloor || p.y() > top)
            return;
          ++total;
          const PhVector2f flat(p.x(), p.z());
          seenLow = any ? PhVector2f(std::min(seenLow.x(), flat.x()),
                                     std::min(seenLow.y(), flat.y()))
                        : flat;
          seenHigh = any ? PhVector2f(std::max(seenHigh.x(), flat.x()),
                                      std::max(seenHigh.y(), flat.y()))
                         : flat;
          any = true;
          const bool shown = (index++ & 7) == 0;
          if (p.y() < bottom ||
              (limited &&
               (flat.x() < areaLow.x() || flat.x() > areaHigh.x() ||
                flat.y() < areaLow.y() || flat.y() > areaHigh.y()))) {
            if (shown)
              around.push_back(flat);
            return;
          }
          if (learning)
            learningGrid.add(p);
          if (!phZonesKeep(zoneList, p) || knownBackground.covers(p, margin)) {
            if (shown)
              around.push_back(flat);
            return;
          }
          grid.add(p);
          kept.push_back(p);
          keyOfKept.push_back(
              PhFloorGrid::key(grid.cellOf(p.x()), grid.cellOf(p.z())));
        });
      }

      if (learning) {
        learned.push_back(std::move(learningGrid));
        if (secondsSince(learnStart) >= kLearningSeconds) {
          PhFloorBackground learnedBackground;
          learnedBackground.learn(learned);
          learned.clear();
          std::vector<float> saved = learnedBackground.save();
          {
            std::lock_guard lock(mutex);
            background = saved;
            loadedBackground = std::move(saved);
          }
          knownBackground = std::move(learnedBackground);
          learning = false;
          owner->notifyPropertyChanged("background");
          owner->notifyPropertyChanged("isLearning");
        }
      }

      std::unordered_map<int64_t, int> groupOfCell;
      std::vector<PhPointGroup> groups =
          phGroupCells(grid, distance, fewest, &groupOfCell);
      // Out of what is left, too small to be a thing or too big to be anything
      // but the room.
      std::vector<PhPointGroup> wanted;
      std::vector<int> wantedOf(groups.size(), -1);
      for (size_t g = 0; g < groups.size(); ++g) {
        const float across = std::max(groups[g].max.x() - groups[g].min.x(),
                                      groups[g].max.y() - groups[g].min.y());
        if (across < smallest || (biggest > 0.0f && across > biggest))
          continue;
        wantedOf[g] = static_cast<int>(wanted.size());
        wanted.push_back(groups[g]);
      }
      const std::vector<PhTrackedObject> &tracked = tracker.update(wanted, dt);
      const std::vector<int> &ids = tracker.groupIds();

      PhObjectFrame frame;
      frame.stamp.sequence = sequence;
      frame.stamp.hostTimeNs = now;
      frame.objects = tracked;
      dwell.update(frame.objects, zoneList, dt);
      objects->publish(frame);

      // What stood over the floor, each in the colour of what it was taken
      // for: grey for nothing yet.
      std::vector<int> idOfKept(kept.size(), 0);
      PhByteArray data;
      data.resize(kept.size() * sizeof(PhPointCloud::PackedPoint));
      auto *packed = reinterpret_cast<PhPointCloud::PackedPoint *>(data.data());
      for (size_t p = 0; p < kept.size(); ++p) {
        const auto cellGroup = groupOfCell.find(keyOfKept[p]);
        const int g = cellGroup == groupOfCell.end() ? -1 : cellGroup->second;
        const int w = g >= 0 ? wantedOf[static_cast<size_t>(g)] : -1;
        const int id =
            w >= 0 && static_cast<size_t>(w) < ids.size() ? ids[w] : 0;
        idOfKept[p] = id;
        PhPointCloud::PackedPoint point;
        point.position = kept[p];
        uint8_t rgb[3] = {120, 120, 120};
        if (id > 0)
          phObjectColour(id, rgb);
        point.color[0] = rgb[0];
        point.color[1] = rgb[1];
        point.color[2] = rgb[2];
        point.intensity = id > 0 ? 1.0f : 0.25f;
        packed[p] = point;
      }
      auto cloud = std::make_shared<PhPointCloud>();
      cloud->setPackedPoints(std::move(data),
                             static_cast<uint32_t>(kept.size()));
      PhPointCloudFrame shown;
      shown.stamp.sequence = sequence;
      shown.stamp.hostTimeNs = now;
      shown.points = std::move(cloud);
      points->publish(std::move(shown));
      ++sequence;

      if (secondsSince(lastMap) >= kBetweenMaps) {
        lastMap = Clock::now();
        if (limited) {
          seenLow = areaLow;
          seenHigh = areaHigh;
        } else if (!any) {
          seenLow = PhVector2f(-2.0f, -2.0f);
          seenHigh = PhVector2f(2.0f, 2.0f);
        }
        for (size_t i = 0; i < sensors.size(); ++i) {
          const PhFloorPlacement at = placementOf(placed, turned, i);
          seenLow = PhVector2f(std::min(seenLow.x(), at.x),
                               std::min(seenLow.y(), at.z));
          seenHigh = PhVector2f(std::max(seenHigh.x(), at.x),
                                std::max(seenHigh.y(), at.z));
        }
        const PhTrackingZone *ring = nullptr;
        if (mapShows == PhTrackingMapView::Around)
          for (const PhTrackingZone &zone : zoneList)
            if (zone.shape == PhZoneShape::Cylinder) {
              ring = &zone;
              break;
            }
        if (ring)
          publishAround(pool, frame, idOfKept, *ring, sequence);
        else
          publishMap(pool, frame, idOfKept, placed, turned, sensors.size(),
                     zoneList, seenLow - PhVector2f(0.25f, 0.25f),
                     seenHigh + PhVector2f(0.25f, 0.25f), sequence);
      }
      owner->setStreaming(alive > 0);

      ++steps;
      const double elapsed = secondsSince(lastReport);
      if (elapsed >= 1.0) {
        if (Clock::now() >= quietUntil)
          say(sensors.empty() ? std::string("Choose the sensors.")
              : alive == 0
                  ? std::string("No sensor is sending.")
                  : std::format("{} of {} sensors, {} objects, {:.1f} steps "
                                "a second, {} of {} points over the floor.",
                                alive, sensors.size(), frame.objects.size(),
                                steps / elapsed, kept.size(), total));
        lastReport = Clock::now();
        steps = 0;
      }
    }
    owner->setStreaming(false);
  }

  void publishMap(PhVideoFramePool &pool, const PhObjectFrame &frame,
                  const std::vector<int> &idOfKept,
                  const std::vector<PhVector3f> &placed,
                  const std::vector<PhVector3f> &turned, size_t count,
                  std::span<const PhTrackingZone> zoneList, PhVector2f low,
                  PhVector2f high, uint64_t sequence) {
    auto image = pool.acquireImage(kMapSize, kMapSize, PhPixelFormat::RGBA8);
    if (!image)
      return;
    PhObjectMap painter(*image, low, high);
    painter.grid();
    // Where to look in green, where not to in red.
    for (const PhTrackingZone &zone : zoneList) {
      const auto outline = phZoneOutline(zone);
      const bool in = zone.use == PhZoneUse::Include;
      for (size_t i = 1; i < outline.size(); ++i)
        painter.line(outline[i - 1], outline[i], in ? 70 : 190, in ? 170 : 70,
                     in ? 90 : 70);
    }
    for (const PhVector2f &point : around)
      painter.dot(point, 0, 60, 64, 74);
    for (size_t p = 0; p < kept.size(); ++p) {
      uint8_t rgb[3] = {130, 130, 130};
      if (idOfKept[p] > 0)
        phObjectColour(idOfKept[p], rgb);
      painter.dot(PhVector2f(kept[p].x(), kept[p].z()), 0, rgb[0], rgb[1],
                  rgb[2]);
    }
    for (size_t i = 0; i < count; ++i) {
      const PhFloorPlacement at = placementOf(placed, turned, i);
      const float yaw = at.yaw * std::numbers::pi_v<float> / 180.0f;
      const PhVector2f from(at.x, at.z);
      painter.line(
          from,
          PhVector2f(at.x + 0.3f * std::sin(yaw), at.z + 0.3f * std::cos(yaw)),
          230, 230, 230);
      painter.dot(from, 4, 230, 230, 230);
    }
    for (const PhTrackedObject &object : frame.objects) {
      uint8_t rgb[3];
      phObjectColour(object.id, rgb);
      const PhVector2f at(object.position.x(), object.position.z());
      const PhVector2f half(0.5f * object.width, 0.5f * object.depth);
      const PhVector2f a = at - half, b = at + half;
      painter.line(a, PhVector2f(b.x(), a.y()), rgb[0], rgb[1], rgb[2]);
      painter.line(PhVector2f(b.x(), a.y()), b, rgb[0], rgb[1], rgb[2]);
      painter.line(b, PhVector2f(a.x(), b.y()), rgb[0], rgb[1], rgb[2]);
      painter.line(PhVector2f(a.x(), b.y()), a, rgb[0], rgb[1], rgb[2]);
      painter.dot(at, object.seen ? 4 : 2, rgb[0], rgb[1], rgb[2]);
      painter.line(at,
                   PhVector2f(at.x() + object.velocity.x(),
                              at.y() + object.velocity.z()),
                   rgb[0], rgb[1], rgb[2]);
    }
    PhCameraFrame picture;
    picture.stamp.sequence = sequence;
    picture.stamp.hostTimeNs = frame.stamp.hostTimeNs;
    picture.image = std::move(image);
    map->publish(std::move(picture));
  }

  // A ring zone laid flat: round it across (metres along its outside), up it
  // upwards. What is in it, and each object in it as a line from the floor to
  // its top.
  void publishAround(PhVideoFramePool &pool, const PhObjectFrame &frame,
                     const std::vector<int> &idOfKept,
                     const PhTrackingZone &ring, uint64_t sequence) {
    auto image = pool.acquireImage(kMapSize, kMapSize, PhPixelFormat::RGBA8);
    if (!image)
      return;
    float span = std::fmod(ring.toAngle - ring.fromAngle, 360.0f);
    if (span <= 0.0f)
      span += 360.0f;
    const float round =
        std::max(ring.radius * span * std::numbers::pi_v<float> / 180.0f,
                 0.1f);
    const float bottom = ring.position.y();
    const float top = bottom + std::max(ring.height, 0.1f);
    PhObjectMap painter(*image, PhVector2f(-0.1f, bottom - 0.1f),
                        PhVector2f(round + 0.1f, top + 0.1f));
    painter.grid();
    const auto at = [&](const PhVector3f &p) {
      return PhVector2f(phZoneSpot(ring, p).x() * round, p.y());
    };
    painter.line(PhVector2f(0.0f, bottom), PhVector2f(round, bottom), 70, 170,
                 90);
    painter.line(PhVector2f(0.0f, top), PhVector2f(round, top), 70, 170, 90);
    for (size_t p = 0; p < kept.size(); ++p) {
      if (!phZoneHolds(ring, kept[p]))
        continue;
      uint8_t rgb[3] = {130, 130, 130};
      if (idOfKept[p] > 0)
        phObjectColour(idOfKept[p], rgb);
      painter.dot(at(kept[p]), 0, rgb[0], rgb[1], rgb[2]);
    }
    for (const PhTrackedObject &object : frame.objects) {
      if (object.zone != ring.number)
        continue;
      uint8_t rgb[3];
      phObjectColour(object.id, rgb);
      const float x = object.spot.x() * round;
      painter.line(PhVector2f(x, bottom),
                   PhVector2f(x, bottom + std::max(object.height, 0.05f)),
                   rgb[0], rgb[1], rgb[2]);
      painter.dot(PhVector2f(x, bottom), object.dwelling ? 6 : 3, rgb[0],
                  rgb[1], rgb[2]);
    }
    PhCameraFrame picture;
    picture.stamp.sequence = sequence;
    picture.stamp.hostTimeNs = frame.stamp.hostTimeNs;
    picture.image = std::move(image);
    map->publish(std::move(picture));
  }

  // The last step's points over the floor and those left out, kept for the
  // map. The worker's alone.
  std::vector<PhVector3f> kept;
  std::vector<PhVector2f> around;
};

PhPointCloudTrackerResource::PhPointCloudTrackerResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // Both in the floor's frame, which is the scene's: y up.
  _impl->objects->setToDevice(phSensorOpticalToScene());
  _impl->points->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->objects, _impl->points, _impl->map});
}

PhPointCloudTrackerResource::~PhPointCloudTrackerResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

std::vector<std::shared_ptr<PhDeviceResource>>
PhPointCloudTrackerResource::getSources() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sources;
}

void PhPointCloudTrackerResource::setSources(
    const std::vector<std::shared_ptr<PhDeviceResource>> &sources) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sources.clear();
    for (const auto &source : sources)
      _impl->sources.push_back(source.get() == this ? nullptr : source);
  }
  notifyPropertyChanged("sources");
}

std::string PhPointCloudTrackerResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  for (const auto &source : _impl->sources) {
    if (!source)
      continue;
    std::string list;
    for (const auto &sensor : source->getSensors()) {
      if (!sensor->hasPoints() || sensor->kind() == PhObjectFrame::kKind ||
          sensor->kind() == PhSkeletonFrame::kKind)
        continue;
      if (!list.empty())
        list += '\n';
      list += sensor->name();
    }
    return list;
  }
  return {};
}

const std::string &PhPointCloudTrackerResource::getSensor() const {
  return _impl->sensor;
}

void PhPointCloudTrackerResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

#define PH_CLOUD_TRACKER_VALUE(Type, Name, SetType, member, property, value)   \
  Type PhPointCloudTrackerResource::get##Name() const {                        \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhPointCloudTrackerResource::set##Name(SetType given) {                 \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }

PH_CLOUD_TRACKER_VALUE(int, Stride, int, stride, "stride",
                       std::clamp(given, 1, 16))
PH_CLOUD_TRACKER_VALUE(std::vector<PhVector3f>, Positions,
                       const std::vector<PhVector3f> &, positions, "positions",
                       given)
PH_CLOUD_TRACKER_VALUE(std::vector<PhVector3f>, Rotations,
                       const std::vector<PhVector3f> &, rotations, "rotations",
                       given)
PH_CLOUD_TRACKER_VALUE(float, Lowest, float, lowest, "lowest",
                       std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, Highest, float, highest, "highest",
                       std::max(given, 0.01f))
PH_CLOUD_TRACKER_VALUE(PhVector2f, AreaMin, const PhVector2f &, areaMin,
                       "areaMin", given)
PH_CLOUD_TRACKER_VALUE(PhVector2f, AreaMax, const PhVector2f &, areaMax,
                       "areaMax", given)
PH_CLOUD_TRACKER_VALUE(std::vector<std::shared_ptr<PhTrackingZoneResource>>,
                       Zones,
                       const std::vector<std::shared_ptr<PhTrackingZoneResource>> &,
                       zones, "zones", given)
PH_CLOUD_TRACKER_VALUE(PhTrackingMapView, MapView, PhTrackingMapView, mapView,
                       "mapView", given)
PH_CLOUD_TRACKER_VALUE(float, CellSize, float, cellSize, "cellSize",
                       std::max(given, 0.005f))
PH_CLOUD_TRACKER_VALUE(int, FewestPoints, int, fewestPoints, "fewestPoints",
                       std::max(given, 1))
PH_CLOUD_TRACKER_VALUE(float, GroupDistance, float, groupDistance,
                       "groupDistance", std::max(given, 0.001f))
PH_CLOUD_TRACKER_VALUE(float, SmallestObject, float, smallestObject,
                       "smallestObject", std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, LargestObject, float, largestObject,
                       "largestObject", std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, TrackDistance, float, options.trackDistance,
                       "trackDistance", std::max(given, 0.001f))
PH_CLOUD_TRACKER_VALUE(float, AppearTime, float, options.appearTime,
                       "appearTime", std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, LostTime, float, options.lostTime, "lostTime",
                       std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, StopSpeed, float, options.stopSpeed, "stopSpeed",
                       std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, SettleTime, float, options.settleTime,
                       "settleTime", std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, StopTime, float, options.stopTime, "stopTime",
                       std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(float, MeasurementNoise, float, options.measurementNoise,
                       "measurementNoise", std::max(given, 0.0001f))
PH_CLOUD_TRACKER_VALUE(float, Manoeuvre, float, options.manoeuvre, "manoeuvre",
                       std::max(given, 0.001f))
PH_CLOUD_TRACKER_VALUE(float, BackgroundMargin, float, backgroundMargin,
                       "backgroundMargin", std::max(given, 0.0f))
PH_CLOUD_TRACKER_VALUE(std::vector<float>, Background,
                       const std::vector<float> &, background, "background",
                       given)
#undef PH_CLOUD_TRACKER_VALUE

void PhPointCloudTrackerResource::findFloor() {
  _impl->floorAsked = true;
  _impl->say(isEnabled()
                 ? std::string("Looking for the floor.")
                 : std::string("It looks for the floor once it is in use."));
}

void PhPointCloudTrackerResource::learnBackground() {
  _impl->learnAsked = true;
  _impl->say("Learning what is always there. Nothing should be in view.");
}

void PhPointCloudTrackerResource::clearBackground() {
  setBackground({});
  _impl->say("Forgot the background.");
}

bool PhPointCloudTrackerResource::isLearning() const {
  return _impl->learning || _impl->learnAsked;
}

std::string PhPointCloudTrackerResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhPointCloudTrackerResource::onEnable() {
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhPointCloudTrackerResource::onDisable() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  setStreaming(false);
}

#define PH_CLOUD_TRACKER_PROPERTY(name, Name)                                  \
  property(name, &PhPointCloudTrackerResource::get##Name,                      \
           &PhPointCloudTrackerResource::set##Name)

PH_REGISTRATION {
  PhEnum<PhTrackingMapView>("TrackingMapView")
      .module("Resource")
      .value("Top", PhTrackingMapView::Top)
      .value("Around", PhTrackingMapView::Around);

  PhType<PhPointCloudTrackerResource>("PointCloudTrackerResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "radar")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Point Cloud Tracker"))
      .method("getSensorListStr",
              &PhPointCloudTrackerResource::getSensorListStr)
      .PH_CLOUD_TRACKER_PROPERTY("sources", Sources)
      .meta(PhMeta::RefElement, "DeviceResource")
      .meta(PhMeta::Description,
            "The depth cameras and 3D LiDARs looking at this floor.")
      .property(
          "sensor",
          [](const PhPointCloudTrackerResource &r) { return r.getSensor(); },
          [](PhPointCloudTrackerResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of each source's sensors, by name. Empty is its point "
            "cloud, or else its depth.")
      .PH_CLOUD_TRACKER_PROPERTY("stride", Stride)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(
          PhMeta::Description,
          "Every how many pixels of a depth picture, each way. 2 is a quarter "
          "of the points.")
      .PH_CLOUD_TRACKER_PROPERTY("positions", Positions)
      .meta(PhMeta::Description,
            "Where each source is, in the same order: x, height over the "
            "floor and z, in metres. Find Floor sets the height.")
      .PH_CLOUD_TRACKER_PROPERTY("rotations", Rotations)
      .meta(PhMeta::Description,
            "How each is turned, in degrees: yaw (0 looks along +z, and yaw "
            "turns it towards +x), tilt down and roll (its right side up). "
            "Find Floor sets the tilt and roll.")
      .PH_CLOUD_TRACKER_PROPERTY("lowest", Lowest)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres over the floor below which a point is the floor.")
      .PH_CLOUD_TRACKER_PROPERTY("highest", Highest)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Metres over the floor above which a point is the ceiling.")
      .PH_CLOUD_TRACKER_PROPERTY("areaMin", AreaMin)
      .meta(PhMeta::Description,
            "What to look at: x and z of one corner. Both corners the same is "
            "everywhere.")
      .PH_CLOUD_TRACKER_PROPERTY("areaMax", AreaMax)
      .meta(PhMeta::Description, "x and z of the other corner.")
      .PH_CLOUD_TRACKER_PROPERTY("zones", Zones)
      .meta(PhMeta::RefElement, "TrackingZoneResource")
      .meta(PhMeta::Description,
            "Boxes and rings within the area: where to look and where not to, "
            "and the places an object is said to be in (its zone, how long it "
            "has been there). The first that holds an object is its zone.")
      .PH_CLOUD_TRACKER_PROPERTY("mapView", MapView)
      .meta(PhMeta::Description,
            "The Map from above, or the first ring zone laid flat: round it "
            "across and up it upwards.")
      .PH_CLOUD_TRACKER_PROPERTY("cellSize", CellSize)
      .meta(PhMeta::Min, 0.005f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres across a cell of the floor, seen from above. Smaller tells "
            "smaller things apart and takes longer.")
      .PH_CLOUD_TRACKER_PROPERTY("fewestPoints", FewestPoints)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Points a cell needs to have something in it: fewer is a stray "
            "pixel. Far from a sensor, things have few.")
      .PH_CLOUD_TRACKER_PROPERTY("groupDistance", GroupDistance)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres between cells of one thing. Less than the gap between two "
            "things keeps them two.")
      .PH_CLOUD_TRACKER_PROPERTY("smallestObject", SmallestObject)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description, "Metres across below which it is nothing.")
      .PH_CLOUD_TRACKER_PROPERTY("largestObject", LargestObject)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Metres across beyond which it is not a thing but the room. 0 is "
            "any size.")
      .PH_CLOUD_TRACKER_PROPERTY("trackDistance", TrackDistance)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres from where something was expected that a group can still "
            "be it.")
      .PH_CLOUD_TRACKER_PROPERTY("appearTime", AppearTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Seconds something new has to go on being there before it counts.")
      .PH_CLOUD_TRACKER_PROPERTY("lostTime", LostTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Seconds it goes on being followed with nothing seen of it.")
      .PH_CLOUD_TRACKER_PROPERTY("stopSpeed", StopSpeed)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres a second below which it is not moving.")
      .PH_CLOUD_TRACKER_PROPERTY("settleTime", SettleTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "Seconds still before it is Settling.")
      .PH_CLOUD_TRACKER_PROPERTY("stopTime", StopTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "Seconds still before it is Stopped.")
      .PH_CLOUD_TRACKER_PROPERTY("measurementNoise", MeasurementNoise)
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres a position is out by. More is steadier and slower to "
            "follow.")
      .PH_CLOUD_TRACKER_PROPERTY("manoeuvre", Manoeuvre)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "How suddenly things change speed, in metres a second a second. "
            "Less is steadier and slower to follow.")
      .PH_CLOUD_TRACKER_PROPERTY("backgroundMargin", BackgroundMargin)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres above what is always there that still counts as it.")
      .PH_CLOUD_TRACKER_PROPERTY("background", Background)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhPointCloudTrackerResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("isLearning", &PhPointCloudTrackerResource::isLearning)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("findFloor", &PhPointCloudTrackerResource::findFloor)
      .meta(PhMeta::AssetAction, "Find Floor")
      .meta(PhMeta::Description,
            "Take the largest flat thing each source sees for the floor, and "
            "set its height, tilt and roll from it.")
      .method("learnBackground", &PhPointCloudTrackerResource::learnBackground)
      .meta(PhMeta::AssetAction, "Learn Background")
      .meta(PhMeta::Description,
            "Watch for a second with nothing there: what is always there is "
            "left out after that.")
      .method("clearBackground", &PhPointCloudTrackerResource::clearBackground)
      .meta(PhMeta::AssetAction, "Clear Background");
}
#undef PH_CLOUD_TRACKER_PROPERTY
