#include "scene/graph/nodes/cv/PhFundamentalMatrixNode.hpp"

#include "calibration/PhTwoView.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <format>

struct PhFundamentalMatrixNode::Impl {
  float tolerance = 1.5f;
  int attempts = 2000;
};

PhFundamentalMatrixNode::PhFundamentalMatrixNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Fundamental Matrix");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("matches", "tensor");
  addOutput("fundamental", "tensor");
  addOutput("inliers", "tensor");
  addOutput("count", "number");
  addOutput("rms", "number");
  addOutput("flat", "bool");
  addOutput("error", "string");
}

PhFundamentalMatrixNode::~PhFundamentalMatrixNode() = default;

float PhFundamentalMatrixNode::getTolerance() const { return _impl->tolerance; }

void PhFundamentalMatrixNode::setTolerance(float pixels) {
  pixels = std::max(pixels, 0.05f);
  if (_impl->tolerance == pixels)
    return;
  _impl->tolerance = pixels;
  notifyPropertyChanged("tolerance");
}

int PhFundamentalMatrixNode::getAttempts() const { return _impl->attempts; }

void PhFundamentalMatrixNode::setAttempts(int attempts) {
  attempts = std::clamp(attempts, 1, 100000);
  if (_impl->attempts == attempts)
    return;
  _impl->attempts = attempts;
  notifyPropertyChanged("attempts");
}

void PhFundamentalMatrixNode::process() {
  auto *input = findInput("matches");
  const auto matches = input ? input->value().getAs<PhTensor>() : nullptr;
  const auto clear = [&](const std::string &error) {
    findOutput("fundamental")->setValue(PhVariant());
    findOutput("inliers")->setValue(PhVariant());
    findOutput("count")->setValue(0.0);
    findOutput("rms")->setValue(0.0);
    findOutput("flat")->setValue(false);
    findOutput("error")->setValue(error);
  };
  if (!matches || !matches->floatData() || matches->rank() != 2 ||
      matches->dim(1) != 4) {
    clear(matches ? "matches has to be a tensor of rows x, y, x, y" : "");
    return;
  }
  const float *values = matches->floatData();
  const int64_t rows = matches->dim(0);
  std::vector<PhVector2f> first, second;
  for (int64_t i = 0; i < rows; ++i) {
    first.emplace_back(values[4 * i], values[4 * i + 1]);
    second.emplace_back(values[4 * i + 2], values[4 * i + 3]);
  }
  const PhFundamentalFit fit =
      phFitFundamental(first, second, _impl->tolerance, _impl->attempts);
  if (!fit.found) {
    clear(fit.error.empty() ? "no fundamental matrix fits them" : fit.error);
    return;
  }
  float F[9];
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      F[3 * r + c] = fit.F(r, c);
  std::vector<float> kept;
  for (size_t i = 0; i < fit.inliers.size(); ++i)
    if (fit.inliers[i])
      kept.insert(kept.end(), values + 4 * static_cast<int64_t>(i),
                  values + 4 * static_cast<int64_t>(i) + 4);
  const auto count = static_cast<int64_t>(kept.size() / 4);
  findOutput("fundamental")
      ->setValue(PhVariant(PhTensor::fromFloats({3, 3}, F)));
  findOutput("inliers")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, 4}, kept.data()))
            : PhVariant());
  findOutput("count")->setValue(static_cast<double>(count));
  findOutput("rms")->setValue(fit.rms);
  findOutput("flat")->setValue(fit.flat);
  findOutput("error")->setValue(
      fit.flat ? std::string("the places lie on one plane: F says nothing of "
                             "depth there")
               : std::string());
}

PH_REGISTRATION {
  PhType<PhFundamentalMatrixNode>("FundamentalMatrixNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Fundamental Matrix"))
      .property("tolerance", &PhFundamentalMatrixNode::getTolerance,
                &PhFundamentalMatrixNode::setTolerance)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.05f)
      .meta(PhMeta::Description,
            "Pixels a pair may be from agreeing (Sampson distance) and still "
            "count.")
      .property("attempts", &PhFundamentalMatrixNode::getAttempts,
                &PhFundamentalMatrixNode::setAttempts)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "The most samples RANSAC tries. It stops sooner once what it has "
            "found is all but certainly the best (99.9%).");
}
