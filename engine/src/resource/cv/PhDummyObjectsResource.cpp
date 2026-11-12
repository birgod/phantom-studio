#include "PhDummyObjectsResource.hpp"
#include "PhFrameStamp.hpp"
#include "PhObjectTracking.hpp"
#include "PhReflection.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhTrackingZoneResource.hpp"
#include "PhTrackedObjects.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <numbers>
#include <random>
#include <thread>

namespace {

// Slower than this is not moving, as the trackers have it by default.
constexpr float kStopSpeed = 0.15f;
constexpr int kFirstWandererId = 100;

struct Wanderer {
  int id = 0;
  PhVector2f position = PhVector2f(0.0f, 0.0f);
  float heading = 0.0f; // radians, 0 along +z
  float age = 0.0f;
};

} // namespace

struct PhDummyObjectsResource::Impl {
  PhDummyObjectsResource *owner = nullptr;
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");

  mutable std::mutex mutex;
  int wanderers = 3;
  float speed = 0.8f;
  float lifetime = 0.0f;
  float size = 0.4f;
  PhVector2f areaMin = PhVector2f(-2.0f, -2.0f);
  PhVector2f areaMax = PhVector2f(2.0f, 2.0f);
  std::vector<PhVector2f> fixed;
  std::vector<std::shared_ptr<PhTrackingZoneResource>> zones;
  float rate = 30.0f;
  int seed = 1;
  std::jthread worker;

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("DummyObjects");
    std::mt19937 random;
    int seeded = -1;
    std::vector<Wanderer> walking;
    std::vector<PhVector2f> lastFixed;
    std::vector<float> fixedAge;
    int nextId = kFirstWandererId;
    PhZoneDwell dwell;
    uint64_t sequence = 0;
    auto last = std::chrono::steady_clock::now();
    while (!stop.stop_requested()) {
      int count, randomSeed;
      float pace, life, across, hz;
      PhVector2f low, high;
      std::vector<PhVector2f> held;
      std::vector<PhTrackingZone> zoneList;
      {
        std::lock_guard lock(mutex);
        count = wanderers;
        pace = speed;
        life = lifetime;
        across = size;
        low = PhVector2f(std::min(areaMin.x(), areaMax.x()),
                         std::min(areaMin.y(), areaMax.y()));
        high = PhVector2f(std::max(areaMin.x(), areaMax.x()),
                          std::max(areaMin.y(), areaMax.y()));
        held = fixed;
        for (const auto &zone : zones)
          if (zone)
            zoneList.push_back(zone->getZone());
        hz = rate;
        randomSeed = seed;
      }
      if (randomSeed != seeded) {
        random.seed(static_cast<uint32_t>(randomSeed));
        seeded = randomSeed;
        walking.clear();
        nextId = kFirstWandererId;
      }
      const auto now = std::chrono::steady_clock::now();
      // The first frame shows them where they start.
      const float dt =
          sequence == 0 ? 0.0f
                        : std::chrono::duration<float>(now - last).count();
      last = now;

      std::uniform_real_distribution<float> unit(0.0f, 1.0f);
      std::normal_distribution<float> veer(0.0f, 1.0f);
      const auto anywhere = [&] {
        return PhVector2f(low.x() + unit(random) * (high.x() - low.x()),
                          low.y() + unit(random) * (high.y() - low.y()));
      };
      // As many as asked: new ones somewhere in the area.
      while (static_cast<int>(walking.size()) < count)
        walking.push_back({nextId++, anywhere(),
                           unit(random) * 2.0f * std::numbers::pi_v<float>,
                           0.0f});
      if (static_cast<int>(walking.size()) > count)
        walking.resize(static_cast<size_t>(std::max(count, 0)));

      PhObjectFrame frame;
      frame.stamp.sequence = ++sequence;
      frame.stamp.hostTimeNs = PhFrameStamp::now();
      for (Wanderer &w : walking) {
        w.age += dt;
        if (life > 0.0f && w.age > life) {
          // Gone, and someone new somewhere else.
          w = {nextId++, anywhere(),
               unit(random) * 2.0f * std::numbers::pi_v<float>, 0.0f};
        }
        w.heading += veer(random) * 1.5f * std::sqrt(std::max(dt, 0.0f));
        PhVector2f step(std::sin(w.heading), std::cos(w.heading));
        PhVector2f next = w.position + step * (pace * dt);
        // Off the edges as a ball would.
        if (next.x() < low.x() || next.x() > high.x()) {
          w.heading = -w.heading;
          next = PhVector2f(std::clamp(next.x(), low.x(), high.x()),
                            next.y());
        }
        if (next.y() < low.y() || next.y() > high.y()) {
          w.heading = std::numbers::pi_v<float> - w.heading;
          next = PhVector2f(next.x(),
                            std::clamp(next.y(), low.y(), high.y()));
        }
        const PhVector2f velocity =
            dt > 0.0f ? (next - w.position) / dt : PhVector2f(0.0f, 0.0f);
        w.position = next;
        PhTrackedObject object;
        object.id = w.id;
        object.position = PhVector3f(w.position.x(), 0.0f, w.position.y());
        object.velocity = PhVector3f(velocity.x(), 0.0f, velocity.y());
        object.width = across;
        object.depth = across;
        object.motion = pace > kStopSpeed ? PhObjectMotion::Moving
                                          : PhObjectMotion::Stopped;
        object.age = w.age;
        frame.objects.push_back(object);
      }
      // The fixed ones keep the id of their place in the list.
      fixedAge.resize(held.size(), 0.0f);
      for (size_t i = 0; i < held.size(); ++i) {
        const bool known = i < lastFixed.size();
        const PhVector2f velocity = known && dt > 0.0f
                                        ? (held[i] - lastFixed[i]) / dt
                                        : PhVector2f(0.0f, 0.0f);
        fixedAge[i] = known ? fixedAge[i] + dt : 0.0f;
        PhTrackedObject object;
        object.id = static_cast<int>(i) + 1;
        object.position = PhVector3f(held[i].x(), 0.0f, held[i].y());
        object.velocity = PhVector3f(velocity.x(), 0.0f, velocity.y());
        object.width = across;
        object.depth = across;
        object.motion = velocity.norm() > kStopSpeed ? PhObjectMotion::Moving
                                                     : PhObjectMotion::Stopped;
        object.age = fixedAge[i];
        frame.objects.push_back(object);
      }
      lastFixed = held;
      std::ranges::sort(frame.objects, {}, &PhTrackedObject::id);
      dwell.update(frame.objects, zoneList, dt);
      objects->publish(std::move(frame));
      owner->setStreaming(true);

      const auto due =
          now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<float>(1.0f / std::max(hz, 1.0f)));
      while (!stop.stop_requested() && std::chrono::steady_clock::now() < due)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    owner->setStreaming(false);
  }
};

PhDummyObjectsResource::PhDummyObjectsResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->objects});
}

PhDummyObjectsResource::~PhDummyObjectsResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

#define PH_DUMMY_VALUE(Type, Name, SetType, member, property, value)           \
  Type PhDummyObjectsResource::get##Name() const {                             \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhDummyObjectsResource::set##Name(SetType given) {                      \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_DUMMY_VALUE(int, Wanderers, int, wanderers, "wanderers",
               std::clamp(given, 0, 1000))
PH_DUMMY_VALUE(float, Speed, float, speed, "speed", std::max(given, 0.0f))
PH_DUMMY_VALUE(float, Lifetime, float, lifetime, "lifetime",
               std::max(given, 0.0f))
PH_DUMMY_VALUE(float, Size, float, size, "size", std::max(given, 0.0f))
PH_DUMMY_VALUE(PhVector2f, AreaMin, const PhVector2f &, areaMin, "areaMin",
               given)
PH_DUMMY_VALUE(PhVector2f, AreaMax, const PhVector2f &, areaMax, "areaMax",
               given)
PH_DUMMY_VALUE(std::vector<PhVector2f>, Fixed, const std::vector<PhVector2f> &,
               fixed, "fixed", given)
PH_DUMMY_VALUE(std::vector<std::shared_ptr<PhTrackingZoneResource>>, Zones,
               const std::vector<std::shared_ptr<PhTrackingZoneResource>> &,
               zones, "zones", given)
PH_DUMMY_VALUE(float, Rate, float, rate, "rate",
               std::clamp(given, 1.0f, 240.0f))
PH_DUMMY_VALUE(int, Seed, int, seed, "seed", given)
#undef PH_DUMMY_VALUE

void PhDummyObjectsResource::onEnable() {
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhDummyObjectsResource::onDisable() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  setStreaming(false);
}

#define PH_DUMMY_PROPERTY(name, Name)                                          \
  property(name, &PhDummyObjectsResource::get##Name,                           \
           &PhDummyObjectsResource::set##Name)

PH_REGISTRATION {
  PhType<PhDummyObjectsResource>("DummyObjectsResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "radar")
      .type_meta("label", std::string("Dummy Objects"))
      .PH_DUMMY_PROPERTY("wanderers", Wanderers)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "How many walk about the area.")
      .PH_DUMMY_PROPERTY("speed", Speed)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "How fast they walk, metres a second.")
      .PH_DUMMY_PROPERTY("lifetime", Lifetime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds each stays before it goes and another comes. 0: they "
            "stay.")
      .PH_DUMMY_PROPERTY("size", Size)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description, "How wide and deep each is, in metres.")
      .PH_DUMMY_PROPERTY("areaMin", AreaMin)
      .meta(PhMeta::Description, "Where they walk: x and z of one corner.")
      .PH_DUMMY_PROPERTY("areaMax", AreaMax)
      .meta(PhMeta::Description, "x and z of the other corner.")
      .PH_DUMMY_PROPERTY("fixed", Fixed)
      .meta(PhMeta::Description,
            "More that are where they are told (x, z each), id 1, 2 ... in "
            "this order: what a graph moves from a mouse or a touch.")
      .PH_DUMMY_PROPERTY("zones", Zones)
      .meta(PhMeta::RefElement, "TrackingZoneResource")
      .meta(PhMeta::Description,
            "Tracking zones, as a tracker's: which each is in, and for how "
            "long.")
      .PH_DUMMY_PROPERTY("rate", Rate)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 240.0f)
      .meta(PhMeta::Description, "Frames a second.")
      .PH_DUMMY_PROPERTY("seed", Seed)
      .meta(PhMeta::Description, "The same walks every time from the same.");
}
