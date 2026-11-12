#include "PhObjectSensorNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhTensor.hpp"
#include <algorithm>
#include <deque>
#include <iterator>
#include <set>
#include <vector>

struct PhObjectSensorNode::Impl {
  PhObjectSensor::FramePtr frame;
  std::shared_ptr<PhTensor> rows;
  std::shared_ptr<PhPointCloud> points;
  std::set<int> known;
  std::set<int> dwelling;
  // What came, went or began to dwell and has not been told yet: a pin holds
  // one at a time.
  enum class News { Appeared, Disappeared, Dwelled };
  struct Told {
    int id = 0;
    News what = News::Appeared;
    int zone = 0;
  };
  std::deque<Told> news;
};

namespace {

// PhVariant cannot hold a const shared_ptr (it erases the type through void).
PhVariant pin(const PhObjectSensor::FramePtr &value) {
  return value ? PhVariant(std::const_pointer_cast<PhObjectFrame>(value))
               : PhVariant();
}

double seconds(const PhSensorStamp &stamp) {
  return static_cast<double>(stamp.hostTimeNs) / 1e9;
}

} // namespace

PhObjectSensorNode::PhObjectSensorNode()
    : PhSensorNode(PhObjectSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Object Sensor");
  addOutput("frame", "objectFrame");
  addOutput("objects", "tensor");
  addOutput("count", "number");
  addOutput("pointCloud", "pointCloud");
  addOutput("id", "number");
  addOutput("zone", "number");
  addOutput("timestamp", "number");
  addExecOutput("received");
  addExecOutput("appeared");
  addExecOutput("disappeared");
  addExecOutput("dwelled");
}

PhObjectSensorNode::~PhObjectSensorNode() = default;

void PhObjectSensorNode::process() {
  auto sensor = current<PhObjectSensor>();
  const bool received = takeNew(sensor);
  if (received) {
    _impl->frame = sensor->latest();
    const auto &objects = _impl->frame->objects;
    constexpr int64_t kColumns = 14;
    std::vector<float> values;
    values.reserve(objects.size() * kColumns);
    std::set<int> present;
    std::set<int> dwelling;
    using News = Impl::News;
    for (const PhTrackedObject &object : objects) {
      present.insert(object.id);
      if (!_impl->known.contains(object.id))
        _impl->news.push_back({object.id, News::Appeared, object.zone});
      if (object.dwelling) {
        dwelling.insert(object.id);
        if (!_impl->dwelling.contains(object.id))
          _impl->news.push_back({object.id, News::Dwelled, object.zone});
      }
      values.insert(values.end(),
                    {static_cast<float>(object.id), object.position.x(),
                     object.position.z(), object.velocity.x(),
                     object.velocity.z(), object.width, object.depth,
                     static_cast<float>(object.motion), object.height,
                     static_cast<float>(object.zone), object.spot.x(),
                     object.spot.y(), object.dwell,
                     object.dwelling ? 1.0f : 0.0f});
    }
    std::vector<int> gone;
    std::ranges::set_difference(_impl->known, present,
                                std::back_inserter(gone));
    for (const int id : gone)
      _impl->news.push_back({id, News::Disappeared, 0});
    _impl->known = std::move(present);
    _impl->dwelling = std::move(dwelling);
    _impl->rows = objects.empty()
                      ? nullptr
                      : PhTensor::fromFloats(
                            {static_cast<int64_t>(objects.size()), kColumns},
                            values.data());
    _impl->points = phSensorPoints(*_impl->frame, {});
  }

  const auto &frame = _impl->frame;
  findOutput("frame")->setValue(pin(frame));
  findOutput("objects")->setValue(_impl->rows ? PhVariant(_impl->rows)
                                              : PhVariant());
  findOutput("count")->setValue(
      frame ? static_cast<double>(frame->objects.size()) : 0.0);
  findOutput("pointCloud")
      ->setValue(_impl->points ? PhVariant(_impl->points) : PhVariant());
  findOutput("timestamp")->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
  if (!_impl->news.empty()) {
    const Impl::Told told = _impl->news.front();
    _impl->news.pop_front();
    findOutput("id")->setValue(static_cast<double>(told.id));
    findOutput("zone")->setValue(static_cast<double>(told.zone));
    trigger(told.what == Impl::News::Appeared      ? "appeared"
            : told.what == Impl::News::Disappeared ? "disappeared"
                                                   : "dwelled");
  }
}

PH_REGISTRATION {
  PhType<PhObjectSensorNode>("ObjectSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta("label", std::string("Object Sensor"));
}
