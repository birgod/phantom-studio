#include "scene/graph/nodes/cv/PhEpipolarLinesNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>

#include <Eigen/Dense>

struct PhEpipolarLinesNode::Impl {
  PhEpipolarSide side = PhEpipolarSide::Second;
  int mostLines = 40;
};

PhEpipolarLinesNode::PhEpipolarLinesNode() : _impl(std::make_unique<Impl>()) {
  setName("Epipolar Lines");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addInput("fundamental", "tensor");
  addInput("matches", "tensor");
  addOutput("image", "image");
  addOutput("distance", "number");
}

PhEpipolarLinesNode::~PhEpipolarLinesNode() = default;

PhEpipolarSide PhEpipolarLinesNode::getSide() const { return _impl->side; }

void PhEpipolarLinesNode::setSide(PhEpipolarSide side) {
  if (_impl->side == side)
    return;
  _impl->side = side;
  notifyPropertyChanged("side");
}

int PhEpipolarLinesNode::getMostLines() const { return _impl->mostLines; }

void PhEpipolarLinesNode::setMostLines(int lines) {
  lines = std::clamp(lines, 1, 1000);
  if (_impl->mostLines == lines)
    return;
  _impl->mostLines = lines;
  notifyPropertyChanged("mostLines");
}

void PhEpipolarLinesNode::process() {
  auto *imageIn = findInput("image");
  auto *fIn = findInput("fundamental");
  auto *matchesIn = findInput("matches");
  const auto picture = imageIn ? imageIn->value().getAs<PhImage>() : nullptr;
  const auto F = fIn ? fIn->value().getAs<PhTensor>() : nullptr;
  const auto matches =
      matchesIn ? matchesIn->value().getAs<PhTensor>() : nullptr;
  if (!picture || !F || !F->floatData() || F->elementCount() != 9) {
    findOutput("image")->setValue(picture ? PhVariant(picture) : PhVariant());
    findOutput("distance")->setValue(0.0);
    return;
  }
  auto out = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
  if (!out)
    return;
  Eigen::Matrix3f fundamental;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      fundamental(r, c) = F->floatData()[3 * r + c];
  const bool onFirst = _impl->side == PhEpipolarSide::First;
  // On the second: l = F p. On the first: l = F^T q.
  const Eigen::Matrix3f toLine =
      onFirst ? Eigen::Matrix3f(fundamental.transpose()) : fundamental;
  const PhImagePainter paint{out->data(), out->width(), out->height()};
  const float w = static_cast<float>(out->width());
  const float h = static_cast<float>(out->height());
  double sum = 0.0;
  int64_t drawn = 0;
  const bool hasMatches = matches && matches->floatData() &&
                          matches->rank() == 2 && matches->dim(1) == 4;
  const int64_t rows = hasMatches ? matches->dim(0) : 0;
  const int64_t step = std::max<int64_t>(rows / _impl->mostLines, 1);
  for (int64_t i = 0; i < rows; i += step) {
    const float *row = matches->floatData() + 4 * i;
    const Eigen::Vector3f other(onFirst ? row[2] : row[0],
                                onFirst ? row[3] : row[1], 1.0f);
    const float hereX = onFirst ? row[0] : row[2];
    const float hereY = onFirst ? row[1] : row[3];
    const Eigen::Vector3f line = toLine * other;
    const float norm = std::hypot(line.x(), line.y());
    if (norm <= 1e-12f)
      continue;
    sum += std::abs(line.x() * hereX + line.y() * hereY + line.z()) / norm;
    ++drawn;
    const PhImagePainter::Colour colour = {
        static_cast<uint8_t>(90 + (i * 97) % 166),
        static_cast<uint8_t>(90 + (i * 53) % 166),
        static_cast<uint8_t>(90 + (i * 29) % 166)};
    // Across the picture: along x where the line is more across than down.
    if (std::abs(line.y()) > std::abs(line.x()))
      paint.line(0.0f, -line.z() / line.y(), w,
                 -(line.z() + line.x() * w) / line.y(), 1, colour);
    else
      paint.line(-line.z() / line.x(), 0.0f,
                 -(line.z() + line.y() * h) / line.x(), h, 1, colour);
    paint.rectangle(static_cast<int>(hereX) - 2, static_cast<int>(hereY) - 2,
                    static_cast<int>(hereX) + 3, static_cast<int>(hereY) + 3,
                    colour);
  }
  findOutput("image")->setValue(PhVariant(std::shared_ptr<PhImage>(out)));
  findOutput("distance")
      ->setValue(drawn ? sum / static_cast<double>(drawn) : 0.0);
}

PH_REGISTRATION {
  PhEnum<PhEpipolarSide>("EpipolarSide")
      .module("SceneGraph")
      .value("First", PhEpipolarSide::First)
      .value("Second", PhEpipolarSide::Second);

  PhType<PhEpipolarLinesNode>("EpipolarLinesNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Epipolar Lines"))
      .property("side", &PhEpipolarLinesNode::getSide,
                &PhEpipolarLinesNode::setSide)
      .meta(PhMeta::Description,
            "Which of the two pictures `image` is, and the lines are drawn "
            "on.")
      .property("mostLines", &PhEpipolarLinesNode::getMostLines,
                &PhEpipolarLinesNode::setMostLines)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "The most lines drawn, spread over the pairs.");
}
