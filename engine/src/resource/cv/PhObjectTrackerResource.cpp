#include "PhObjectTrackerResource.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhObjectTracking.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSensor.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhVideoFramePool.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <span>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr int64_t kOldestScanNs = 1'000'000'000;
constexpr int64_t kClockQuietNs = 250'000'000;
// With every scanner quiet there is nothing to step from, and what is being
// followed still has to go.
constexpr int64_t kStepWithNothingNs = 100'000'000;
constexpr int kMapSize = 512;
constexpr double kBetweenMaps = 1.0 / 15.0;
constexpr double kLearningSeconds = 1.0;
constexpr float kNearbyMetres = 10.0f; // around a scanner, for the map

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

// A colour of its own for anything numbered, the same every time.
void colourOf(int number, uint8_t rgb[3]) {
  const float hue =
      std::fmod(static_cast<float>(number) * 0.61803f, 1.0f) * 6.0f;
  const float x = 1.0f - std::abs(std::fmod(hue, 2.0f) - 1.0f);
  const int sector = static_cast<int>(hue);
  const float r = sector == 0 || sector == 5   ? 1.0f
                  : sector == 1 || sector == 4 ? x
                                               : 0.0f;
  const float g = sector == 1 || sector == 2   ? 1.0f
                  : sector == 0 || sector == 3 ? x
                                               : 0.0f;
  const float b = sector == 3 || sector == 4   ? 1.0f
                  : sector == 2 || sector == 5 ? x
                                               : 0.0f;
  rgb[0] = static_cast<uint8_t>(90.0f + 165.0f * r);
  rgb[1] = static_cast<uint8_t>(90.0f + 165.0f * g);
  rgb[2] = static_cast<uint8_t>(90.0f + 165.0f * b);
}

// The plane from above: x to the right, z upwards.
class MapPainter {
public:
  MapPainter(PhImage &image, PhVector2f low, PhVector2f high)
      : _image(image), _low(low) {
    const float across = std::max(high.x() - low.x(), high.y() - low.y());
    _scale = static_cast<float>(image.width() - 1) / std::max(across, 0.01f);
    // Whatever does not fill it, in the middle.
    _low = PhVector2f(0.5f * (low.x() + high.x()) - 0.5f * across,
                      0.5f * (low.y() + high.y()) - 0.5f * across);
    _across = across;
    image.fill(18, 20, 24, 255);
  }

  void grid() {
    const float step = _across > 40.0f ? 10.0f : _across > 15.0f ? 5.0f : 1.0f;
    for (float x = std::ceil(_low.x() / step) * step; x <= _low.x() + _across;
         x += step)
      line(PhVector2f(x, _low.y()), PhVector2f(x, _low.y() + _across), 44, 48,
           56);
    for (float z = std::ceil(_low.y() / step) * step; z <= _low.y() + _across;
         z += step)
      line(PhVector2f(_low.x(), z), PhVector2f(_low.x() + _across, z), 44, 48,
           56);
  }

  void put(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || y < 0 || x >= _image.width() || y >= _image.height())
      return;
    uint8_t *out =
        _image.data() + (static_cast<size_t>(y) * _image.width() + x) * 4;
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = 255;
  }

  void dot(const PhVector2f &point, int radius, uint8_t r, uint8_t g,
           uint8_t b) {
    const int cx = pixelX(point.x());
    const int cy = pixelY(point.y());
    for (int y = -radius; y <= radius; ++y)
      for (int x = -radius; x <= radius; ++x)
        if (x * x + y * y <= radius * radius)
          put(cx + x, cy + y, r, g, b);
  }

  void line(const PhVector2f &a, const PhVector2f &b, uint8_t r, uint8_t g,
            uint8_t blue) {
    const int x0 = pixelX(a.x());
    const int y0 = pixelY(a.y());
    const int x1 = pixelX(b.x());
    const int y1 = pixelY(b.y());
    const int steps = std::max({std::abs(x1 - x0), std::abs(y1 - y0), 1});
    for (int i = 0; i <= steps; ++i)
      put(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, r, g, blue);
  }

private:
  int pixelX(float x) const {
    return static_cast<int>(std::lround((x - _low.x()) * _scale));
  }
  int pixelY(float z) const {
    return _image.height() - 1 -
           static_cast<int>(std::lround((z - _low.y()) * _scale));
  }

  PhImage &_image;
  PhVector2f _low;
  float _across = 1.0f;
  float _scale = 1.0f;
};

} // namespace

struct PhObjectTrackerResource::Impl {
  PhObjectTrackerResource *owner = nullptr;
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
  std::shared_ptr<PhPointCloudSensor> returns =
      std::make_shared<PhPointCloudSensor>("Returns");
  std::shared_ptr<PhCameraSensor> map = std::make_shared<PhCameraSensor>("Map");

  mutable std::mutex mutex;
  std::vector<PhResourceClaim<PhDeviceResource>> sources;
  std::string sensor;
  std::vector<PhVector3f> placements;
  std::vector<bool> flipped;
  PhVector2f areaMin = PhVector2f(0.0f, 0.0f);
  PhVector2f areaMax = PhVector2f(0.0f, 0.0f);
  float groupDistance = 0.2f;
  int fewestPoints = 3;
  float largestObject = 0.0f;
  PhObjectTrackerOptions options;
  float backgroundMargin = 0.05f;
  std::vector<float> background;
  std::string status = "Not in use.";
  bool active = false;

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

  // Each source's part of the flat list.
  static std::vector<std::span<const float>>
  backgroundsIn(const std::vector<float> &flat) {
    std::vector<std::span<const float>> parts;
    size_t at = 0;
    while (at < flat.size()) {
      const size_t beams = static_cast<size_t>(flat[at]);
      if (at + 1 + beams > flat.size())
        break;
      parts.emplace_back(flat.data() + at + 1, beams);
      at += 1 + beams;
    }
    return parts;
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("ObjectTracker");
    PhObjectTracker tracker;
    PhVideoFramePool pool;
    std::vector<uint64_t> seenClock;
    std::vector<std::vector<std::vector<float>>> scansLearned;
    Clock::time_point learnStart;
    int64_t lastStep = 0;
    uint64_t sequence = 0;
    auto lastMap = Clock::now() - std::chrono::seconds(1);
    auto lastReport = Clock::now();
    int steps = 0;

    std::vector<PhVector2f> points, dropped, sourcePoints;
    std::vector<int> sourceOfPoint;

    while (!stop.stop_requested()) {
      std::vector<std::shared_ptr<PhLaserScanSensor>> sensors;
      std::vector<PhVector3f> placed;
      std::vector<bool> flips;
      std::vector<float> backgrounds;
      PhVector2f low, high;
      float distance, biggest, margin;
      int fewest;
      {
        std::lock_guard lock(mutex);
        for (const auto &source : sources)
          sensors.push_back(source ? source->find<PhLaserScanSensor>(sensor)
                                   : nullptr);
        placed = placements;
        flips = flipped;
        backgrounds = background;
        low = areaMin;
        high = areaMax;
        distance = groupDistance;
        fewest = fewestPoints;
        biggest = largestObject;
        margin = backgroundMargin;
        tracker.options = options;
      }
      seenClock.resize(sensors.size(), 0);
      placed.resize(sensors.size(), PhVector3f(0.0f, 0.0f, 0.0f));

      const int64_t now = PhFrameStamp::now();
      std::vector<PhLaserScanSensor::FramePtr> scans(sensors.size());
      int clock = -1;
      int alive = 0;
      for (size_t i = 0; i < sensors.size(); ++i) {
        if (!sensors[i])
          continue;
        auto frame = sensors[i]->latest();
        if (!frame || now - frame->stamp.hostTimeNs >= kOldestScanNs)
          continue;
        scans[i] = std::move(frame);
        ++alive;
        if (clock < 0 && now - scans[i]->stamp.hostTimeNs < kClockQuietNs)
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

      // The empty room, while it is being learned.
      if (learnAsked.exchange(false)) {
        scansLearned.assign(sensors.size(), {});
        learnStart = Clock::now();
        learning = true;
        owner->notifyPropertyChanged("isLearning");
      }
      if (learning) {
        scansLearned.resize(sensors.size());
        for (size_t i = 0; i < sensors.size(); ++i)
          if (scans[i] && (scansLearned[i].empty() ||
                           scansLearned[i].back() != scans[i]->ranges))
            scansLearned[i].push_back(scans[i]->ranges);
        if (secondsSince(learnStart) >= kLearningSeconds) {
          std::vector<float> flat;
          for (const auto &learned : scansLearned) {
            const std::vector<float> nearest = phLearnScanBackground(learned);
            flat.push_back(static_cast<float>(nearest.size()));
            flat.insert(flat.end(), nearest.begin(), nearest.end());
          }
          {
            std::lock_guard lock(mutex);
            background = flat;
          }
          backgrounds = std::move(flat);
          learning = false;
          owner->notifyPropertyChanged("background");
          owner->notifyPropertyChanged("isLearning");
        }
      }

      points.clear();
      dropped.clear();
      sourceOfPoint.clear();
      const auto backgroundParts = backgroundsIn(backgrounds);
      const bool limited = low.x() != high.x() && low.y() != high.y();
      for (size_t i = 0; i < scans.size(); ++i) {
        if (!scans[i])
          continue;
        PhScanPlacement placement;
        if (i < placed.size()) {
          placement.x = placed[i].x();
          placement.z = placed[i].y();
          placement.yaw = placed[i].z();
        }
        placement.flipped = i < flips.size() && flips[i];
        sourcePoints.clear();
        phPlaceScan(*scans[i], placement,
                    i < backgroundParts.size() ? backgroundParts[i]
                                               : std::span<const float>{},
                    margin, sourcePoints, &dropped);
        for (const PhVector2f &point : sourcePoints) {
          if (limited && (point.x() < std::min(low.x(), high.x()) ||
                          point.x() > std::max(low.x(), high.x()) ||
                          point.y() < std::min(low.y(), high.y()) ||
                          point.y() > std::max(low.y(), high.y()))) {
            dropped.push_back(point);
            continue;
          }
          points.push_back(point);
          sourceOfPoint.push_back(static_cast<int>(i));
        }
      }

      std::vector<PhPointGroup> groups =
          phGroupPoints(points, distance, fewest);
      if (biggest > 0.0f)
        std::erase_if(groups, [biggest](const PhPointGroup &group) {
          return std::max(group.max.x() - group.min.x(),
                          group.max.y() - group.min.y()) > biggest;
        });
      const std::vector<PhTrackedObject> &tracked = tracker.update(groups, dt);

      PhObjectFrame frame;
      frame.stamp.sequence = sequence;
      frame.stamp.hostTimeNs = now;
      frame.objects = tracked;
      objects->publish(frame);

      // What is left of the scans, in a scanner's frame as this kind has it: x
      // forward (z on the plane), y left (-x on it).
      std::vector<PhPointCloud::Point> cloudPoints;
      cloudPoints.reserve(points.size());
      for (size_t p = 0; p < points.size(); ++p) {
        PhPointCloud::Point point;
        point.position = PhVector3f(points[p].y(), -points[p].x(), 0.0f);
        point.intensity = 1.0f;
        cloudPoints.push_back(point);
      }
      auto cloud = std::make_shared<PhPointCloud>();
      cloud->setPoints(cloudPoints);
      PhPointCloudFrame returned;
      returned.stamp.sequence = sequence;
      returned.stamp.hostTimeNs = now;
      returned.points = std::move(cloud);
      returns->publish(std::move(returned));
      ++sequence;

      if (secondsSince(lastMap) >= kBetweenMaps) {
        lastMap = Clock::now();
        publishMap(pool, frame, points, dropped, sourceOfPoint, placed, low,
                   high, limited, sequence);
      }
      owner->setStreaming(alive > 0);

      ++steps;
      const double elapsed = secondsSince(lastReport);
      if (elapsed >= 1.0) {
        say(alive == 0 && !sensors.empty()
                ? std::string("No scanner is sending.")
            : sensors.empty()
                ? std::string("Choose the scanners.")
                : std::format("{} of {} scanners, {} objects, {:.1f} steps a "
                              "second, {} points.",
                              alive, sensors.size(), frame.objects.size(),
                              steps / elapsed, points.size()));
        lastReport = Clock::now();
        steps = 0;
      }
    }
    owner->setStreaming(false);
  }

  void publishMap(PhVideoFramePool &pool, const PhObjectFrame &frame,
                  const std::vector<PhVector2f> &points,
                  const std::vector<PhVector2f> &dropped,
                  const std::vector<int> &sourceOfPoint,
                  const std::vector<PhVector3f> &placed, PhVector2f low,
                  PhVector2f high, bool limited, uint64_t sequence) {
    auto image = pool.acquireImage(kMapSize, kMapSize, PhPixelFormat::RGBA8);
    if (!image)
      return;
    if (!limited) {
      // Around the scanners.
      bool first = true;
      const auto take = [&](float x, float z) {
        low = first ? PhVector2f(x, z)
                    : PhVector2f(std::min(low.x(), x), std::min(low.y(), z));
        high = first ? PhVector2f(x, z)
                     : PhVector2f(std::max(high.x(), x), std::max(high.y(), z));
        first = false;
      };
      for (const PhVector3f &place : placed) {
        take(place.x() - kNearbyMetres, place.y() - kNearbyMetres);
        take(place.x() + kNearbyMetres, place.y() + kNearbyMetres);
      }
      if (first) {
        take(-kNearbyMetres, -kNearbyMetres);
        take(kNearbyMetres, kNearbyMetres);
      }
    }
    MapPainter painter(*image, low, high);
    painter.grid();
    for (const PhVector2f &point : dropped)
      painter.dot(point, 0, 70, 74, 84);
    for (size_t p = 0; p < points.size(); ++p) {
      uint8_t rgb[3];
      colourOf(sourceOfPoint[p] + 100, rgb);
      painter.dot(points[p], 1, rgb[0], rgb[1], rgb[2]);
    }
    for (const PhVector3f &place : placed)
      painter.dot(PhVector2f(place.x(), place.y()), 4, 230, 230, 230);
    for (const PhTrackedObject &object : frame.objects) {
      uint8_t rgb[3];
      colourOf(object.id, rgb);
      const PhVector2f at(object.position.x(), object.position.z());
      painter.dot(at, object.seen ? 7 : 4, rgb[0], rgb[1], rgb[2]);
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
};

PhObjectTrackerResource::PhObjectTrackerResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->objects->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->objects, _impl->returns, _impl->map});
}

PhObjectTrackerResource::~PhObjectTrackerResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

std::vector<std::shared_ptr<PhDeviceResource>>
PhObjectTrackerResource::getSources() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::shared_ptr<PhDeviceResource>> sources;
  sources.reserve(_impl->sources.size());
  for (const auto &source : _impl->sources)
    sources.push_back(source.shared());
  return sources;
}

void PhObjectTrackerResource::setSources(
    const std::vector<std::shared_ptr<PhDeviceResource>> &sources) {
  {
    std::lock_guard lock(_impl->mutex);
    std::vector<PhResourceClaim<PhDeviceResource>> refs;
    refs.reserve(sources.size());
    for (const auto &source : sources) {
      refs.emplace_back(source.get() == this ? nullptr : source);
      refs.back().setActive(_impl->active);
    }
    _impl->sources = std::move(refs);
  }
  notifyPropertyChanged("sources");
}

std::string PhObjectTrackerResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  for (const auto &source : _impl->sources)
    if (source)
      return source->getSensorListStr(PhLaserScanSensor::kKind);
  return {};
}

const std::string &PhObjectTrackerResource::getSensor() const {
  return _impl->sensor;
}

void PhObjectTrackerResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

#define PH_TRACKER_VALUE(Type, Name, SetType, member, property, value)         \
  Type PhObjectTrackerResource::get##Name() const {                            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhObjectTrackerResource::set##Name(SetType given) {                     \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }

PH_TRACKER_VALUE(std::vector<PhVector3f>, Placements,
                 const std::vector<PhVector3f> &, placements, "placements",
                 given)
PH_TRACKER_VALUE(std::vector<bool>, Flipped, const std::vector<bool> &, flipped,
                 "flipped", given)
PH_TRACKER_VALUE(PhVector2f, AreaMin, const PhVector2f &, areaMin, "areaMin",
                 given)
PH_TRACKER_VALUE(PhVector2f, AreaMax, const PhVector2f &, areaMax, "areaMax",
                 given)
PH_TRACKER_VALUE(float, GroupDistance, float, groupDistance, "groupDistance",
                 std::max(given, 0.001f))
PH_TRACKER_VALUE(int, FewestPoints, int, fewestPoints, "fewestPoints",
                 std::max(given, 1))
PH_TRACKER_VALUE(float, LargestObject, float, largestObject, "largestObject",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, TrackDistance, float, options.trackDistance,
                 "trackDistance", std::max(given, 0.001f))
PH_TRACKER_VALUE(float, AppearTime, float, options.appearTime, "appearTime",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, LostTime, float, options.lostTime, "lostTime",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, StopSpeed, float, options.stopSpeed, "stopSpeed",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, SettleTime, float, options.settleTime, "settleTime",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, StopTime, float, options.stopTime, "stopTime",
                 std::max(given, 0.0f))
PH_TRACKER_VALUE(float, MeasurementNoise, float, options.measurementNoise,
                 "measurementNoise", std::max(given, 0.0001f))
PH_TRACKER_VALUE(float, Manoeuvre, float, options.manoeuvre, "manoeuvre",
                 std::max(given, 0.001f))
PH_TRACKER_VALUE(float, BackgroundMargin, float, backgroundMargin,
                 "backgroundMargin", std::max(given, 0.0f))
PH_TRACKER_VALUE(std::vector<float>, Background, const std::vector<float> &,
                 background, "background", given)
#undef PH_TRACKER_VALUE

void PhObjectTrackerResource::learnBackground() {
  _impl->learnAsked = true;
  _impl->say("Learning what is always there. Nobody should be in view.");
}

void PhObjectTrackerResource::clearBackground() {
  setBackground({});
  _impl->say("Forgot the background.");
}

bool PhObjectTrackerResource::isLearning() const {
  return _impl->learning || _impl->learnAsked;
}

std::string PhObjectTrackerResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhObjectTrackerResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->active = true;
    for (auto &source : _impl->sources)
      source.setActive(true);
  }
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhObjectTrackerResource::onDisable() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  setStreaming(false);
  std::lock_guard lock(_impl->mutex);
  _impl->active = false;
  for (auto &source : _impl->sources)
    source.setActive(false);
}

#define PH_TRACKER_PROPERTY(name, Name)                                        \
  property(name, &PhObjectTrackerResource::get##Name,                          \
           &PhObjectTrackerResource::set##Name)

PH_REGISTRATION {
  PhType<PhObjectTrackerResource>("ObjectTrackerResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "radar")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Object Tracker"))
      .method("getSensorListStr", &PhObjectTrackerResource::getSensorListStr)
      .PH_TRACKER_PROPERTY("sources", Sources)
      .meta(PhMeta::RefElement, "DeviceResource")
      .meta(PhMeta::Description, "The scanners on this plane.")
      .property(
          "sensor",
          [](const PhObjectTrackerResource &r) { return r.getSensor(); },
          [](PhObjectTrackerResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of each scanner's laser scans, by name. Empty is its first.")
      .PH_TRACKER_PROPERTY("placements", Placements)
      .meta(
          PhMeta::Description,
          "Where each scanner is, in the same order: x and z in metres, then "
          "yaw in degrees. 0 yaw looks along +z, and yaw turns it towards +x.")
      .PH_TRACKER_PROPERTY("flipped", Flipped)
      .meta(PhMeta::Description,
            "Whether each is mounted upside down, in the same order.")
      .PH_TRACKER_PROPERTY("areaMin", AreaMin)
      .meta(PhMeta::Description,
            "What to look at: x and z of one corner. Both corners the same is "
            "everywhere.")
      .PH_TRACKER_PROPERTY("areaMax", AreaMax)
      .meta(PhMeta::Description, "x and z of the other corner.")
      .PH_TRACKER_PROPERTY("groupDistance", GroupDistance)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres between returns of one thing. More than the gap between a "
            "person's legs keeps them one, and less than between two people "
            "keeps those two.")
      .PH_TRACKER_PROPERTY("fewestPoints", FewestPoints)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Returns that have to be close together to count. Far from a "
            "scanner, things have few.")
      .PH_TRACKER_PROPERTY("largestObject", LargestObject)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Metres across beyond which it is not an object but a wall. 0 is "
            "any size.")
      .PH_TRACKER_PROPERTY("trackDistance", TrackDistance)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres from where something was expected that a group can still "
            "be it.")
      .PH_TRACKER_PROPERTY("appearTime", AppearTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Seconds something new has to go on being there before it counts.")
      .PH_TRACKER_PROPERTY("lostTime", LostTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Seconds it goes on being followed with nothing seen of it. Longer "
            "rides out someone passing in front, and leaves it standing "
            "longer once it has gone.")
      .PH_TRACKER_PROPERTY("stopSpeed", StopSpeed)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres a second below which it is not moving.")
      .PH_TRACKER_PROPERTY("settleTime", SettleTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "Seconds still before it is Settling.")
      .PH_TRACKER_PROPERTY("stopTime", StopTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "Seconds still before it is Stopped.")
      .PH_TRACKER_PROPERTY("measurementNoise", MeasurementNoise)
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres a position is out by. More is steadier and slower to "
            "follow.")
      .PH_TRACKER_PROPERTY("manoeuvre", Manoeuvre)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "How suddenly things change speed, in metres a second a second. "
            "Less is steadier and slower to follow.")
      .PH_TRACKER_PROPERTY("backgroundMargin", BackgroundMargin)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres in front of what is always there that still counts as it.")
      .PH_TRACKER_PROPERTY("background", Background)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhObjectTrackerResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("isLearning", &PhObjectTrackerResource::isLearning)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("learnBackground", &PhObjectTrackerResource::learnBackground)
      .meta(PhMeta::AssetAction, "Learn Background")
      .meta(
          PhMeta::Description,
          "Watch for a second with nobody there: what is always there is left "
          "out after that.")
      .method("clearBackground", &PhObjectTrackerResource::clearBackground)
      .meta(PhMeta::AssetAction, "Clear Background");
}
#undef PH_TRACKER_PROPERTY
