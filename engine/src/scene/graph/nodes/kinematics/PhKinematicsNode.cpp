#include "scene/graph/nodes/kinematics/PhKinematicsNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <mutex>

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kAskAgain = std::chrono::seconds(1);

std::vector<std::string> namesOf(const std::string &text) {
  std::vector<std::string> names;
  std::string name;
  for (const char c : text) {
    if (c == ',' || std::isspace(static_cast<unsigned char>(c))) {
      if (!name.empty())
        names.push_back(std::move(name));
      name.clear();
    } else {
      name += c;
    }
  }
  if (!name.empty())
    names.push_back(std::move(name));
  return names;
}

// The model as the robot's scene builds it, filled in on that scene's thread.
struct Fetch {
  std::mutex mutex;
  std::shared_ptr<const PhKinematicModel> model;
  std::string error;
  std::atomic<bool> asking{false};

  void build(const std::string &id, PhObject *object) {
    auto *node = dynamic_cast<PhNode3d *>(object);
    std::lock_guard lock(mutex);
    if (node) {
      model = std::make_shared<PhKinematicModel>(phKinematicModelOf(*node));
      error.clear();
    } else {
      model.reset();
      error = object ? "The robot must be a 3D node." : "No robot " + id + ".";
    }
    asking.store(false);
  }
};

} // namespace

struct PhKinematicsNode::Impl {
  std::string robot;
  std::string tip;
  std::string joints;

  std::shared_ptr<Fetch> fetch = std::make_shared<Fetch>();
  Clock::time_point asked;
  bool everAsked = false;

  std::shared_ptr<const PhKinematicModel> model;
  std::string problem;
  uint64_t revision = 0;
  // For each name in the joint list, its element in a coordinate vector.
  std::vector<int> selection;
  int tipLink = -1;

  void refetch() {
    fetch = std::make_shared<Fetch>();
    everAsked = false;
    model.reset();
    ++revision;
  }

  void select() {
    selection.clear();
    tipLink = -1;
    ++revision;
    if (!model)
      return;
    const std::vector<int> indices = model->coordinateIndices();
    const std::vector<std::string> names = namesOf(joints);
    if (names.empty()) {
      for (int c = 0; c < model->coordinateCount(); ++c)
        selection.push_back(c);
    } else {
      for (const std::string &name : names) {
        const int joint = model->findJoint(name);
        selection.push_back(joint >= 0 ? indices[joint] : -1);
      }
    }
    tipLink = model->findLink(tip);
  }

  void ask() {
    everAsked = true;
    asked = Clock::now();
    std::shared_ptr<Fetch> pending = fetch;
    pending->asking.store(true);
    const std::string id = robot;
    auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
    if (runtime)
      runtime->postTask([id, pending](PhScene &scene) {
        pending->build(id, scene.findObjectById(id));
      });
    else
      // Owned by no running scene, so no thread is its own: here, now.
      pending->build(id, PhObjectRegistry::resolve(id));
  }
};

PhKinematicsNode::PhKinematicsNode() : _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
}

PhKinematicsNode::~PhKinematicsNode() = default;

const std::string &PhKinematicsNode::robot() const { return _impl->robot; }

void PhKinematicsNode::setRobot(const std::string &id) {
  if (_impl->robot == id)
    return;
  _impl->robot = id;
  _impl->refetch();
  notifyPropertyChanged("robot");
}

const std::string &PhKinematicsNode::tip() const { return _impl->tip; }

void PhKinematicsNode::setTip(const std::string &id) {
  if (_impl->tip == id)
    return;
  _impl->tip = id;
  _impl->select();
  notifyPropertyChanged("tip");
}

const std::string &PhKinematicsNode::joints() const { return _impl->joints; }

void PhKinematicsNode::setJoints(const std::string &names) {
  if (_impl->joints == names)
    return;
  _impl->joints = names;
  _impl->select();
  notifyPropertyChanged("joints");
}

std::shared_ptr<const PhKinematicModel> PhKinematicsNode::model() {
  Impl &impl = *_impl;
  if (impl.robot.empty()) {
    impl.problem = "Choose the robot: the 3D node at the root of its joints.";
    return nullptr;
  }
  // Asked again every second, held or not: until the scene is open, and while
  // it runs, since the robot may be edited (a link moved, a joint's limits).
  // Its pose is not its model -- the zero is where it is saved -- so a robot
  // moving keeps the model it has.
  Fetch &fetch = *impl.fetch;
  if (!fetch.asking.load() &&
      (!impl.everAsked || Clock::now() - impl.asked >= kAskAgain))
    impl.ask(); // a robot no scene runs is built at once
  std::lock_guard lock(fetch.mutex);
  if (fetch.model) {
    if (!impl.model || !(*fetch.model == *impl.model)) {
      impl.model = fetch.model;
      impl.problem.clear();
      impl.select();
    }
    return impl.model;
  }
  if (!fetch.error.empty() && impl.model) {
    // Gone since (deleted, no longer a 3D node).
    impl.model.reset();
    impl.select();
  }
  if (impl.model)
    return impl.model; // the first answer not in yet
  impl.problem =
      fetch.error.empty() ? "Waiting for the robot's scene." : fetch.error;
  return nullptr;
}

const std::string &PhKinematicsNode::problem() const { return _impl->problem; }

uint64_t PhKinematicsNode::modelRevision() const { return _impl->revision; }

int PhKinematicsNode::tipLink() const { return _impl->tipLink; }

void PhKinematicsNode::readCoordinates(const PhTensor &tensor,
                                       std::vector<double> &coordinates) const {
  const float *floats = tensor.floatData();
  const double *doubles = tensor.doubleData();
  const int64_t count = tensor.elementCount();
  for (size_t i = 0; i < _impl->selection.size(); ++i) {
    const int c = _impl->selection[i];
    const auto at = static_cast<int64_t>(i);
    if (c < 0 || c >= static_cast<int>(coordinates.size()) || at >= count)
      continue;
    const double value = floats ? floats[at] : doubles ? doubles[at] : NAN;
    if (std::isfinite(value))
      coordinates[c] = value;
  }
}

std::shared_ptr<PhTensor> PhKinematicsNode::coordinatesTensor(
    const std::vector<double> &coordinates) const {
  const auto count = static_cast<int64_t>(_impl->selection.size());
  auto tensor = PhTensor::zeros({count});
  for (int64_t i = 0; i < count; ++i) {
    const int c = _impl->selection[static_cast<size_t>(i)];
    tensor->floatData()[i] = c >= 0 && c < static_cast<int>(coordinates.size())
                                 ? static_cast<float>(coordinates[c])
                                 : NAN;
  }
  return tensor;
}

void PhKinematicsNode::onStart() {
  PhGraphNode::onStart();
  // Taken afresh each run: the robot may have been edited since.
  _impl->refetch();
}

PH_REGISTRATION {
  PhType<PhKinematicsNode>("KinematicsNode")
      .module("SceneGraph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Kinematics")
      .property(
          "robot", [](const PhKinematicsNode &n) { return n.robot(); },
          [](PhKinematicsNode &n, const std::string &v) { n.setRobot(v); })
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The 3D node at the root of the robot's joints. Positions and "
            "rotations are in its frame.")
      .property(
          "tip", [](const PhKinematicsNode &n) { return n.tip(); },
          [](PhKinematicsNode &n, const std::string &v) { n.setTip(v); })
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The node under the robot whose frame is placed: the gripper, or a "
            "child marking the tool's tip.")
      .property(
          "joints", [](const PhKinematicsNode &n) { return n.joints(); },
          [](PhKinematicsNode &n, const std::string &v) { n.setJoints(v); })
      .meta(
          PhMeta::Description,
          "The joints the coordinates tensor speaks of, in order, comma "
          "separated; empty is every joint that moves. Give an Actuator Array "
          "the same list.");
}
