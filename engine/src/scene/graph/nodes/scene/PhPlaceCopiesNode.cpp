#include "scene/graph/nodes/scene/PhPlaceCopiesNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace {

using Kind = PhNumericValue::Kind;

constexpr std::array kInputs = {"positions", "x",     "y",      "z",
                                "rotations", "turn",  "scales", "colors",
                                "shown",     "shapes"};

struct Reader {
  std::string error;

  // The numbers of a pin, `width` to a copy: vectors, or a list of all their
  // numbers in a row. None for a pin that says nothing.
  std::vector<double> read(const PhGraphNode &node, const char *pin,
                           size_t &width, std::initializer_list<size_t> widths,
                           const char *wanted) {
    const PhVariant &value = node.findInput(pin)->value();
    if (!value.isValid() || value.isNull())
      return {};
    const auto numbers = PhNumericValue::from(value);
    if (!numbers) {
      say(std::format("{} is no numbers.", pin));
      return {};
    }
    // A tensor says itself how many go together, and so does a vector.
    size_t together = 0;
    if (numbers->kind == Kind::Tensor && numbers->shape.size() > 1)
      together =
          static_cast<size_t>(std::max<int64_t>(numbers->shape.back(), 0));
    else if (numbers->kind == Kind::Vector || numbers->kind == Kind::Color ||
             numbers->kind == Kind::Rotation)
      together = numbers->count();
    const bool fits = together > 0
                          ? std::ranges::find(widths, together) != widths.end()
                          : numbers->count() % *widths.begin() == 0;
    if (!fits) {
      say(std::format("{} takes {}.", pin, wanted));
      return {};
    }
    width = together > 0 ? together : *widths.begin();
    return numbers->numbers;
  }
  // One for each copy.
  std::vector<double> each(const PhGraphNode &node, const char *pin) {
    const PhVariant &value = node.findInput(pin)->value();
    if (!value.isValid() || value.isNull())
      return {};
    if (value.isBool())
      return {value.toBool() ? 1.0 : 0.0};
    auto numbers = PhNumericValue::from(value);
    if (!numbers) {
      say(std::format("{} is no numbers.", pin));
      return {};
    }
    return std::move(numbers->numbers);
  }

private:
  void say(std::string problem) {
    if (error.empty())
      error = std::move(problem);
  }
};

PhVector3f vectorAt(const std::vector<double> &numbers, size_t at) {
  return {static_cast<float>(numbers[at]), static_cast<float>(numbers[at + 1]),
          static_cast<float>(numbers[at + 2])};
}

PhMeshCopyData dataOf(const PhGraphNode &node, std::string &error) {
  constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;
  Reader reader;
  PhMeshCopyData data;
  size_t width = 0;

  const auto positions =
      reader.read(node, "positions", width, {3}, "x, y and z for each copy");
  const std::array axes = {reader.each(node, "x"), reader.each(node, "y"),
                           reader.each(node, "z")};
  size_t count = positions.size() / 3;
  for (const auto &axis : axes)
    count = std::max(count, axis.size());
  data.positions.resize(count, PhVector3f(0.0f, 0.0f, 0.0f));
  for (size_t i = 0; i < count; ++i) {
    PhVector3f &position = data.positions[i];
    if (!positions.empty())
      position = vectorAt(positions, i % (positions.size() / 3) * 3);
    for (int axis = 0; axis < 3; ++axis)
      if (!axes[axis].empty())
        position[axis] += static_cast<float>(axes[axis][i % axes[axis].size()]);
  }

  const auto rotations =
      reader.read(node, "rotations", width, {3, 4},
                  "degrees about x, y and z for each copy, or a tensor of "
                  "quaternions");
  const auto turn = reader.each(node, "turn");
  const size_t turned = rotations.empty() ? 0 : rotations.size() / width;
  data.rotations.resize(std::max(turned, turn.size()));
  for (size_t i = 0; i < data.rotations.size(); ++i) {
    PhQuaternionf &rotation = data.rotations[i];
    if (turned > 0) {
      const size_t at = i % turned * width;
      // x, y, z and w, as a tensor has them.
      if (width == 4)
        rotation = PhQuaternionf(static_cast<float>(rotations[at + 3]),
                                 static_cast<float>(rotations[at]),
                                 static_cast<float>(rotations[at + 1]),
                                 static_cast<float>(rotations[at + 2]));
      else
        rotation = PhQuaternionf::fromEulerYXZ(
            PhVector3f(vectorAt(rotations, at) * kRadian));
    }
    if (!turn.empty())
      rotation =
          rotation *
          PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f),
                        static_cast<float>(turn[i % turn.size()]) * kRadian);
  }

  const auto scales =
      reader.read(node, "scales", width, {1, 3},
                  "one number for each copy, or a tensor of x, y and z");
  for (size_t at = 0; !scales.empty() && at + width <= scales.size();
       at += width) {
    const float all = static_cast<float>(scales[at]);
    data.scales.push_back(width == 3 ? vectorAt(scales, at)
                                     : PhVector3f(all, all, all));
  }

  const auto colors = reader.read(
      node, "colors", width, {1, 3, 4},
      "a brightness for each copy, or a tensor of red, green, blue and alpha");
  if (!colors.empty())
    for (size_t at = 0; at + width <= colors.size(); at += width) {
      const auto part = [&](size_t i) {
        return static_cast<float>(colors[at + (width == 1 ? 0 : i)]);
      };
      data.colors.emplace_back(part(0), part(1), part(2),
                               width == 4 ? part(3) : 1.0f);
    }

  for (const double shown : reader.each(node, "shown"))
    data.shown.push_back(shown != 0.0 ? 1 : 0);
  for (const double shape : reader.each(node, "shapes"))
    data.shapes.push_back(
        std::isfinite(shape)
            ? static_cast<int32_t>(std::clamp(std::floor(shape), -1e9, 1e9))
            : 0);
  error = std::move(reader.error);
  return data;
}

PhMeshCopiesComponent3d *copiesOf(PhObject *object) {
  if (auto *copies = dynamic_cast<PhMeshCopiesComponent3d *>(object))
    return copies;
  auto *node = dynamic_cast<PhNode3d *>(object);
  return node ? node->getComponent<PhMeshCopiesComponent3d>() : nullptr;
}

// What the component said when it was last asked, on its own thread.
struct Answer {
  std::atomic<bool> asking{false};
  std::atomic<bool> found{true};
};

} // namespace

struct PhPlaceCopiesNode::Impl {
  std::string targetId;
  std::array<uint64_t, kInputs.size()> seen{};
  std::shared_ptr<const PhMeshCopyData> data;
  std::string error;
  std::shared_ptr<Answer> answer = std::make_shared<Answer>();

  void give(std::shared_ptr<const PhMeshCopyData> given, bool always) {
    if (targetId.empty())
      return;
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    auto runtime = scenes ? scenes->findRuntimeForObject(targetId) : nullptr;
    if (!runtime) {
      // In a scene nobody runs but whoever runs this graph.
      const auto object = PhObjectRegistry::find(targetId);
      auto *copies = copiesOf(object.get());
      if (copies)
        copies->setData(std::move(given));
      answer->found = copies != nullptr;
      return;
    }
    // One at a time: a scene that steps slower than the graph is not to be
    // handed what it is late for. ⚠️ Every frame though nothing changed, as it
    // may have been stopped and started since.
    if (answer->asking.exchange(true) && !always)
      return;
    runtime->postTask([id = targetId, given = std::move(given),
                       answer = answer](PhScene &scene) {
      auto *copies = copiesOf(scene.findObjectById(id));
      if (copies)
        copies->setData(given);
      answer->found = copies != nullptr;
      answer->asking = false;
    });
  }
};

PhPlaceCopiesNode::PhPlaceCopiesNode() : _impl(std::make_unique<Impl>()) {
  setName("Place Copies");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  for (const char *pin : kInputs)
    addInput(pin, "channels");
  addOutput("count", "number");
  addOutput("error", "string");
}

PhPlaceCopiesNode::~PhPlaceCopiesNode() = default;

const std::string &PhPlaceCopiesNode::targetId() const {
  return _impl->targetId;
}
void PhPlaceCopiesNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  // The one before goes back to how it is without.
  _impl->give(nullptr, true);
  _impl->targetId = id;
  _impl->answer = std::make_shared<Answer>();
  notifyPropertyChanged("targetId");
}

void PhPlaceCopiesNode::process() {
  Impl &d = *_impl;
  std::array<uint64_t, kInputs.size()> now{};
  for (size_t i = 0; i < kInputs.size(); ++i)
    now[i] = findInput(kInputs[i])->revision();
  if (!d.data || now != d.seen) {
    d.seen = now;
    d.data = std::make_shared<const PhMeshCopyData>(dataOf(*this, d.error));
    findOutput("count")->setValue(static_cast<int64_t>(d.data->count()));
  }
  d.give(d.data, false);
  findOutput("error")->setValue(
      !d.error.empty()     ? d.error
      : d.targetId.empty() ? std::string("Choose the Mesh Copies to place.")
      : !d.answer->found   ? std::string("The target has no Mesh Copies.")
                           : std::string());
}

void PhPlaceCopiesNode::onStart() {
  PhGraphNode::onStart();
  _impl->data.reset();
}

void PhPlaceCopiesNode::onStop() {
  _impl->give(nullptr, true);
  PhGraphNode::onStop();
}

PH_REGISTRATION {
  PhType<PhPlaceCopiesNode>("PlaceCopiesNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Label, "Place Copies")
      .typeMeta(
          PhMeta::Description,
          "Moves, turns, sizes, colours and hides the copies of a Mesh Copies "
          "component, each by its own number: a channel, or a row of a tensor. "
          "shapes says which of the component's Shapes it is, from 0. "
          "x, y and z add to positions, turn to rotations (degrees about the "
          "copy's own Y). Fewer numbers than copies go round again.")
      .property("targetId", &PhPlaceCopiesNode::targetId,
                &PhPlaceCopiesNode::setTargetId)
      .meta(PhMeta::Ref, "object");
}
