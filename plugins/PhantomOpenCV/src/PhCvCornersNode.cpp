#include "PhCvCornersNode.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhImagePainter.hpp>
#include <core/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"

#include <algorithm>

#include <opencv2/features.hpp>
#include <opencv2/imgproc.hpp>

struct PhCvCornersNode::Impl {
  PhCvCornerMethod method = PhCvCornerMethod::Harris;
  int maxCorners = 500;
  float quality = 0.01f;
  float minDistance = 8.0f;
  int blockSize = 3;
  float harrisK = 0.04f;
  bool subPixel = true;
};

PhCvCornersNode::PhCvCornersNode() : _impl(std::make_unique<Impl>()) {
  setName("Detect Corners");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addInput("mask", "image");
  addOutput("corners", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
}

PhCvCornersNode::~PhCvCornersNode() = default;

#define PH_CORNER_FIELD(Type, Getter, Setter, member, name, limit)             \
  Type PhCvCornersNode::Getter() const { return _impl->member; }               \
  void PhCvCornersNode::Setter(Type value) {                                   \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }

PH_CORNER_FIELD(PhCvCornerMethod, getMethod, setMethod, method, "method", value)
PH_CORNER_FIELD(int, getMaxCorners, setMaxCorners, maxCorners, "maxCorners",
                std::clamp(value, 1, 100000))
PH_CORNER_FIELD(float, getQuality, setQuality, quality, "quality",
                std::clamp(value, 1e-4f, 1.0f))
PH_CORNER_FIELD(float, getMinDistance, setMinDistance, minDistance,
                "minDistance", std::max(value, 0.0f))
PH_CORNER_FIELD(int, getBlockSize, setBlockSize, blockSize, "blockSize",
                std::clamp(value, 2, 31))
PH_CORNER_FIELD(float, getHarrisK, setHarrisK, harrisK, "harrisK",
                std::clamp(value, 0.0f, 0.25f))
PH_CORNER_FIELD(bool, getSubPixel, setSubPixel, subPixel, "subPixel", value)

#undef PH_CORNER_FIELD

void PhCvCornersNode::process() {
  auto *input = findInput("image");
  const auto picture = input ? input->value().getAs<PhImage>() : nullptr;
  const auto gray =
      picture ? PhImageOps::convert(*picture, PhPixelFormat::R8) : nullptr;
  if (!gray) {
    findOutput("corners")->setValue(PhVariant());
    findOutput("count")->setValue(0.0);
    findOutput("image")->setValue(PhVariant());
    return;
  }
  const cv::Mat mat = PhCv::toMat(*gray);
  // Where to look: the mask's bright part (a matte's person, a region drawn
  // white), brought to the picture's size.
  cv::Mat where;
  if (const auto mask = findInput("mask")->value().getAs<PhImage>()) {
    std::shared_ptr<const PhImage> grey =
        mask->format() == PhPixelFormat::R8
            ? std::shared_ptr<const PhImage>(mask)
            : PhImageOps::convert(*mask, PhPixelFormat::R8);
    if (grey && (grey->width() != mat.cols || grey->height() != mat.rows))
      grey = PhImageOps::resize(*grey, mat.cols, mat.rows,
                                PhImageOps::ResizeFilter::Nearest);
    if (grey)
      cv::threshold(PhCv::toMat(*grey), where, 127, 255, cv::THRESH_BINARY);
  }
  std::vector<cv::Point2f> corners;
  const bool harris = _impl->method == PhCvCornerMethod::Harris;
  if (where.empty())
    cv::goodFeaturesToTrack(mat, corners, _impl->maxCorners, _impl->quality,
                            _impl->minDistance, cv::noArray(), _impl->blockSize,
                            harris, _impl->harrisK);
  else
    cv::goodFeaturesToTrack(mat, corners, _impl->maxCorners, _impl->quality,
                            _impl->minDistance, where, _impl->blockSize, harris,
                            _impl->harrisK);
  if (_impl->subPixel && !corners.empty())
    cv::cornerSubPix(
        mat, corners, cv::Size(4, 4), cv::Size(-1, -1),
        cv::TermCriteria(cv::TermCriteria::EPS + cv::TermCriteria::COUNT, 30,
                         0.01));

  // How strong each is, next to the strongest: the measure it was chosen by.
  cv::Mat response;
  if (harris)
    cv::cornerHarris(mat, response, _impl->blockSize, 3, _impl->harrisK);
  else
    cv::cornerMinEigenVal(mat, response, _impl->blockSize, 3);
  double strongest = 0.0;
  cv::minMaxLoc(response, nullptr, &strongest);
  std::vector<float> rows;
  for (const cv::Point2f &corner : corners) {
    const int x =
        std::clamp(static_cast<int>(std::lround(corner.x)), 0, mat.cols - 1);
    const int y =
        std::clamp(static_cast<int>(std::lround(corner.y)), 0, mat.rows - 1);
    rows.insert(rows.end(),
                {corner.x, corner.y,
                 strongest > 0.0
                     ? static_cast<float>(response.at<float>(y, x) / strongest)
                     : 0.0f});
  }
  const auto count = static_cast<int64_t>(corners.size());
  auto shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
  if (shown) {
    const PhImagePainter paint{shown->data(), shown->width(), shown->height()};
    for (const cv::Point2f &corner : corners) {
      const int x = static_cast<int>(corner.x);
      const int y = static_cast<int>(corner.y);
      paint.line(corner.x - 4.0f, corner.y, corner.x + 4.0f, corner.y, 1,
                 {255, 80, 40});
      paint.line(corner.x, corner.y - 4.0f, corner.x, corner.y + 4.0f, 1,
                 {255, 80, 40});
      paint.put(x, y, {255, 255, 0});
    }
  }
  findOutput("corners")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, 3}, rows.data()))
            : PhVariant());
  findOutput("count")->setValue(static_cast<double>(count));
  findOutput("image")->setValue(
      shown ? PhVariant(std::shared_ptr<PhImage>(shown)) : PhVariant());
}

PH_REGISTRATION {
  PhEnum<PhCvCornerMethod>("CvCornerMethod")
      .module("OpenCV")
      .value("Harris", PhCvCornerMethod::Harris)
      .value("ShiTomasi", PhCvCornerMethod::ShiTomasi);

  PhType<PhCvCornersNode>("CvCornersNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Detect Corners"))
      .property("method", &PhCvCornersNode::getMethod,
                &PhCvCornersNode::setMethod)
      .property("maxCorners", &PhCvCornersNode::getMaxCorners,
                &PhCvCornersNode::setMaxCorners)
      .meta(PhMeta::Min, 1)
      .property("quality", &PhCvCornersNode::getQuality,
                &PhCvCornersNode::setQuality)
      .meta(PhMeta::Step, 0.005f)
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Description,
            "How strong a corner has to be, next to the strongest.")
      .property("minDistance", &PhCvCornersNode::getMinDistance,
                &PhCvCornersNode::setMinDistance)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Pixels between corners: of two nearer, the weaker goes.")
      .property("blockSize", &PhCvCornersNode::getBlockSize,
                &PhCvCornersNode::setBlockSize)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 31)
      .meta(PhMeta::Description,
            "Pixels a side of what each corner's measure is taken over.")
      .property("harrisK", &PhCvCornersNode::getHarrisK,
                &PhCvCornersNode::setHarrisK)
      .meta(PhMeta::Step, 0.005f)
      .meta(PhMeta::EditorVisibleWhen, "method")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhCvCornerMethod::Harris))
      .meta(PhMeta::Description,
            "Harris's k: larger lets fewer edges pass for corners.")
      .property("subPixel", &PhCvCornersNode::getSubPixel,
                &PhCvCornersNode::setSubPixel)
      .meta(PhMeta::Description,
            "Refines each corner below a pixel, from the picture around it.");
}
