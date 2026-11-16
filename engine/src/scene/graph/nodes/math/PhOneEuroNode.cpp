#include "scene/graph/nodes/math/PhOneEuroNode.hpp"

#include "math/PhOneEuroFilter.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <chrono>
#include <optional>

struct PhOneEuroNode::Impl {
  float minCutoff = 1.0f;
  float beta = 0.05f;
  PhOneEuroFilter filters[4];
  std::optional<std::chrono::steady_clock::time_point> last;
};

PhOneEuroNode::PhOneEuroNode() : _impl(std::make_unique<Impl>()) {
  setName("One Euro");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value");
  addOutput("out");
}

PhOneEuroNode::~PhOneEuroNode() = default;

float PhOneEuroNode::getMinCutoff() const { return _impl->minCutoff; }

void PhOneEuroNode::setMinCutoff(float hertz) {
  hertz = std::max(hertz, 0.001f);
  if (_impl->minCutoff == hertz)
    return;
  _impl->minCutoff = hertz;
  notifyPropertyChanged("minCutoff");
}

float PhOneEuroNode::getBeta() const { return _impl->beta; }

void PhOneEuroNode::setBeta(float beta) {
  beta = std::max(beta, 0.0f);
  if (_impl->beta == beta)
    return;
  _impl->beta = beta;
  notifyPropertyChanged("beta");
}

void PhOneEuroNode::onStart() {
  for (PhOneEuroFilter &filter : _impl->filters)
    filter.primed = false;
  _impl->last.reset();
}

void PhOneEuroNode::process() {
  const auto now = std::chrono::steady_clock::now();
  const float dt =
      _impl->last ? std::chrono::duration<float>(now - *_impl->last).count()
                  : 0.0f;
  _impl->last = now;

  const PhVariant in = findInput("value")->value();
  const auto apply = [&](int channel, float x) {
    return _impl->filters[channel](x, dt, _impl->minCutoff, _impl->beta);
  };
  PhVariant out;
  if (const auto v2 = in.getAs<PhVector2f>()) {
    out = PhVariant(
        std::make_shared<PhVector2f>(apply(0, v2->x()), apply(1, v2->y())));
  } else if (const auto v3 = in.getAs<PhVector3f>()) {
    out = PhVariant(std::make_shared<PhVector3f>(
        apply(0, v3->x()), apply(1, v3->y()), apply(2, v3->z())));
  } else if (in.isValid()) {
    out = static_cast<double>(apply(0, static_cast<float>(in.toReal())));
  }
  findOutput("out")->setValue(out);
}

PH_REGISTRATION {
  PhType<PhOneEuroNode>("OneEuroNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .type_meta("label", std::string("One Euro"))
      .property("minCutoff", &PhOneEuroNode::getMinCutoff,
                &PhOneEuroNode::setMinCutoff)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Hertz. Lower is steadier when still and slower to catch up.")
      .property("beta", &PhOneEuroNode::getBeta, &PhOneEuroNode::setBeta)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "How much a quick move opens it up. Higher lags less.");
}
