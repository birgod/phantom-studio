#include "scene/graph/nodes/device/PhFaceSensorNode.hpp"

#include "core/PhTensor.hpp"
#include "cv/PhFaceAnalysis.hpp"
#include "cv/PhFaceTracking.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>
#include <deque>
#include <map>
#include <numbers>
#include <vector>

PhVector3f phHeadAngles(const PhQuaternionf &optical) {
  const PhVector3f forward = optical * PhVector3f(0.0f, 0.0f, -1.0f);
  const PhVector3f up = optical * PhVector3f(0.0f, -1.0f, 0.0f);
  const float degrees = 180.0f / std::numbers::pi_v<float>;
  const float yaw = std::atan2(forward.x(), -forward.z()) * degrees;
  const float pitch =
      std::atan2(-forward.y(), std::hypot(forward.x(), forward.z())) * degrees;
  const float roll = std::atan2(up.x(), -up.y()) * degrees;
  return PhVector3f(yaw, pitch, roll);
}

struct PhFaceSensorNode::Impl {
  PhFaceSensor::FramePtr frame;
  std::shared_ptr<PhTensor> rows;
  std::shared_ptr<PhTensor> landmarks;
  std::string person;
  std::string people;
  // Who each face in view was last time, by id.
  std::map<int, std::string> known;
  struct News {
    int id;
    std::string name;
    const char *pulse;
  };
  // Faces that came, went or were recognised and have not been told yet: a
  // pin holds one at a time.
  std::deque<News> news;
};

namespace {

PhVariant pin(const PhFaceSensor::FramePtr &value) {
  return value ? PhVariant(std::const_pointer_cast<PhFaceFrame>(value))
               : PhVariant();
}

double seconds(const PhSensorStamp &stamp) {
  return static_cast<double>(stamp.hostTimeNs) / 1e9;
}

} // namespace

PhFaceSensorNode::PhFaceSensorNode()
    : PhSensorNode(PhFaceSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Face Sensor");
  addOutput("frame", "faceFrame");
  addOutput("faces", "tensor");
  addOutput("count", "number");
  addOutput("landmarks", "tensor");
  addOutput("person", "string");
  addOutput("people", "string");
  addOutput("pointCloud", "pointCloud");
  addOutput("id", "number");
  addOutput("name", "string");
  addOutput("timestamp", "number");
  addExecOutput("received");
  addExecOutput("appeared");
  addExecOutput("disappeared");
  addExecOutput("recognized");
}

PhFaceSensorNode::~PhFaceSensorNode() = default;

void PhFaceSensorNode::process() {
  auto sensor = current<PhFaceSensor>();
  const bool received = takeNew(sensor);
  if (received) {
    _impl->frame = sensor->latest();
    const auto &faces = _impl->frame->faces;
    constexpr int64_t kColumns = 13;
    std::vector<float> values;
    values.reserve(faces.size() * kColumns);
    std::map<int, std::string> present;
    _impl->people.clear();
    for (const PhFace &face : faces) {
      present[face.id] = face.person;
      const auto was = _impl->known.find(face.id);
      if (was == _impl->known.end())
        _impl->news.push_back({face.id, face.person, "appeared"});
      if (!face.person.empty() &&
          (was == _impl->known.end() || was->second != face.person))
        _impl->news.push_back({face.id, face.person, "recognized"});
      if (!face.person.empty())
        _impl->people += (_impl->people.empty() ? "" : ", ") + face.person;
      const PhVector3f angles =
          face.hasHead ? phHeadAngles(face.headRotation) : PhVector3f::Zero();
      const PhVector3f head = face.hasHead
                                  ? phHeadPositionInScene(face.headPosition)
                                  : PhVector3f::Zero();
      values.insert(values.end(),
                    {static_cast<float>(face.id), face.x, face.y, face.width,
                     face.height, face.score, face.person.empty() ? 0.0f : 1.0f,
                     angles.x(), angles.y(), angles.z(), head.x(), head.y(),
                     head.z()});
    }
    for (const auto &[id, name] : _impl->known)
      if (!present.contains(id))
        _impl->news.push_back({id, name, "disappeared"});
    _impl->known = std::move(present);
    _impl->rows = faces.empty()
                      ? nullptr
                      : PhTensor::fromFloats(
                            {static_cast<int64_t>(faces.size()), kColumns},
                            values.data());
    const PhFace *main = phMainFace(faces);
    _impl->person = main ? main->person : std::string();
    _impl->landmarks = nullptr;
    if (main && !main->landmarks.empty()) {
      std::vector<float> points;
      for (const PhVector2f &point : main->landmarks)
        points.insert(points.end(), {point.x(), point.y()});
      _impl->landmarks = PhTensor::fromFloats(
          {static_cast<int64_t>(main->landmarks.size()), 2}, points.data());
    }
  }

  const auto &frame = _impl->frame;
  findOutput("frame")->setValue(pin(frame));
  findOutput("faces")->setValue(_impl->rows ? PhVariant(_impl->rows)
                                            : PhVariant());
  findOutput("count")->setValue(frame ? static_cast<double>(frame->faces.size())
                                      : 0.0);
  findOutput("landmarks")
      ->setValue(_impl->landmarks ? PhVariant(_impl->landmarks) : PhVariant());
  findOutput("person")->setValue(_impl->person);
  findOutput("people")->setValue(_impl->people);
  findOutput("pointCloud")
      ->setValue(frame ? PhVariant(phSensorPoints(*frame, {})) : PhVariant());
  findOutput("timestamp")->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
  if (!_impl->news.empty()) {
    const Impl::News news = _impl->news.front();
    _impl->news.pop_front();
    findOutput("id")->setValue(static_cast<double>(news.id));
    findOutput("name")->setValue(news.name);
    trigger(news.pulse);
  }
}

PH_REGISTRATION {
  PhType<PhFaceSensorNode>("FaceSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta("label", std::string("Face Sensor"));
}
