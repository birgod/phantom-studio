#include "PhCvBlobsNode.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhImagePainter.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhVector.hpp>
#include <ml/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include "PhCvImage.hpp"

#include <algorithm>
#include <numbers>

#include <opencv2/geometry.hpp>
#include <opencv2/imgproc.hpp>

namespace {

constexpr int64_t kColumns = 8;
constexpr int64_t kCornerColumns = 2;

// The mask's bright part at the picture's size: where to look.
cv::Mat maskOf(const std::shared_ptr<PhImage> &mask, int cols, int rows) {
  if (!mask)
    return {};
  std::shared_ptr<const PhImage> grey =
      mask->format() == PhPixelFormat::R8
          ? std::shared_ptr<const PhImage>(mask)
          : PhImageOps::convert(*mask, PhPixelFormat::R8);
  if (grey && (grey->width() != cols || grey->height() != rows))
    grey = PhImageOps::resize(*grey, cols, rows,
                              PhImageOps::ResizeFilter::Nearest);
  if (!grey)
    return {};
  cv::Mat where;
  cv::threshold(PhCv::toMat(*grey), where, 127, 255, cv::THRESH_BINARY);
  return where;
}

} // namespace

struct PhCvBlobsNode::Impl {
  float threshold = 128.0f;
  bool automatic = false;
  bool invert = false;
  float blur = 0.0f;
  float minArea = 30.0f;
  float maxArea = 0.0f;
  float minRoundness = 0.0f;
  int maxBlobs = 64;
  float outlineTolerance = 1.0f;
};

PhCvBlobsNode::PhCvBlobsNode() : _impl(std::make_unique<Impl>()) {
  setName("Find Blobs");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addInput("mask", "image");
  addOutput("blobs", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("binary", "image");
  addOutput("center", "vec2");
  addOutput("radius", "number");
  addOutput("outlines", "tensor");
  addOutput("outlineBlobs", "tensor");
}

PhCvBlobsNode::~PhCvBlobsNode() = default;

#define PH_BLOB_FIELD(Type, Getter, Setter, member, name, limit)               \
  Type PhCvBlobsNode::Getter() const { return _impl->member; }                 \
  void PhCvBlobsNode::Setter(Type value) {                                     \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_BLOB_FIELD(float, threshold, setThreshold, threshold, "threshold",
              std::clamp(value, 0.0f, 255.0f))
PH_BLOB_FIELD(bool, automatic, setAutomatic, automatic, "automatic", value)
PH_BLOB_FIELD(bool, invert, setInvert, invert, "invert", value)
PH_BLOB_FIELD(float, blur, setBlur, blur, "blur",
              std::clamp(value, 0.0f, 50.0f))
PH_BLOB_FIELD(float, minArea, setMinArea, minArea, "minArea",
              std::max(value, 0.0f))
PH_BLOB_FIELD(float, maxArea, setMaxArea, maxArea, "maxArea",
              std::max(value, 0.0f))
PH_BLOB_FIELD(float, minRoundness, setMinRoundness, minRoundness,
              "minRoundness", std::clamp(value, 0.0f, 1.0f))
PH_BLOB_FIELD(int, maxBlobs, setMaxBlobs, maxBlobs, "maxBlobs",
              std::clamp(value, 1, 10000))
PH_BLOB_FIELD(float, outlineTolerance, setOutlineTolerance, outlineTolerance,
              "outlineTolerance", std::max(value, 0.0f))
#undef PH_BLOB_FIELD

void PhCvBlobsNode::process() {
  const auto picture = findInput("image")->value().getAs<PhImage>();
  const auto gray =
      picture ? PhImageOps::convert(*picture, PhPixelFormat::R8) : nullptr;
  if (!gray) {
    findOutput("blobs")->setValue(PhVariant());
    findOutput("count")->setValue(0.0);
    findOutput("image")->setValue(PhVariant());
    findOutput("binary")->setValue(PhVariant());
    findOutput("center")->setValue(PhVariant());
    findOutput("radius")->setValue(0.0);
    findOutput("outlines")->setValue(PhVariant());
    findOutput("outlineBlobs")->setValue(PhVariant());
    return;
  }
  cv::Mat mat = PhCv::toMat(*gray).clone();
  if (_impl->blur > 0.0f)
    cv::GaussianBlur(mat, mat, cv::Size(0, 0), _impl->blur);
  cv::Mat binary;
  const int kind = (_impl->invert ? cv::THRESH_BINARY_INV : cv::THRESH_BINARY) |
                   (_impl->automatic ? cv::THRESH_OTSU : 0);
  cv::threshold(mat, binary, _impl->threshold, 255, kind);
  if (const cv::Mat where = maskOf(findInput("mask")->value().getAs<PhImage>(),
                                   binary.cols, binary.rows);
      !where.empty())
    cv::bitwise_and(binary, where, binary);

  // Outer outlines only: a hole in a hand is not another hand.
  std::vector<std::vector<cv::Point>> outlines;
  cv::findContours(binary.clone(), outlines, cv::RETR_EXTERNAL,
                   cv::CHAIN_APPROX_SIMPLE);
  struct Blob {
    size_t outline;
    double area;
    cv::Rect box;
    cv::Point2f centre;
    float radius;
  };
  std::vector<Blob> blobs;
  for (size_t i = 0; i < outlines.size(); ++i) {
    const cv::Moments moments = cv::moments(outlines[i]);
    // The area inside the outline; a speck of a pixel or two has none.
    const double area = std::max(moments.m00, 1.0);
    if (area < _impl->minArea ||
        (_impl->maxArea > 0.0f && area > _impl->maxArea))
      continue;
    Blob blob{i, area, cv::boundingRect(outlines[i]), {}, 0.0f};
    blob.centre =
        moments.m00 > 0.0
            ? cv::Point2f(static_cast<float>(moments.m10 / moments.m00),
                          static_cast<float>(moments.m01 / moments.m00))
            : cv::Point2f(blob.box.x + 0.5f * blob.box.width,
                          blob.box.y + 0.5f * blob.box.height);
    cv::Point2f round;
    cv::minEnclosingCircle(outlines[i], round, blob.radius);
    // How much of the circle round it it fills: a disc all of it, a bar or
    // an arc (a glint along a rim) little.
    const double circle = std::numbers::pi * blob.radius * blob.radius;
    if (circle > 0.0 && area / circle < _impl->minRoundness)
      continue;
    blobs.push_back(blob);
  }
  std::ranges::sort(
      blobs, [](const Blob &a, const Blob &b) { return a.area > b.area; });
  if (blobs.size() > static_cast<size_t>(_impl->maxBlobs))
    blobs.resize(static_cast<size_t>(_impl->maxBlobs));

  std::vector<float> rows;
  rows.reserve(blobs.size() * kColumns);
  for (const Blob &blob : blobs)
    rows.insert(rows.end(),
                {static_cast<float>(blob.box.x), static_cast<float>(blob.box.y),
                 static_cast<float>(blob.box.width),
                 static_cast<float>(blob.box.height), blob.centre.x,
                 blob.centre.y, static_cast<float>(blob.area), blob.radius});

  std::vector<float> corners, cornerBlobs;
  for (size_t i = 0; i < blobs.size(); ++i) {
    std::vector<cv::Point> outline = outlines[blobs[i].outline];
    if (_impl->outlineTolerance > 0.0f)
      cv::approxPolyDP(outline, outline, _impl->outlineTolerance, true);
    for (const cv::Point &corner : outline)
      corners.insert(corners.end(), {static_cast<float>(corner.x),
                                     static_cast<float>(corner.y)});
    cornerBlobs.insert(cornerBlobs.end(), outline.size(),
                       static_cast<float>(i));
  }

  auto shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
  if (shown) {
    const PhImagePainter paint{shown->data(), shown->width(), shown->height()};
    for (const Blob &blob : blobs) {
      const auto &outline = outlines[blob.outline];
      for (size_t p = 0; p < outline.size(); ++p) {
        const cv::Point a = outline[p];
        const cv::Point b = outline[(p + 1) % outline.size()];
        paint.line(static_cast<float>(a.x), static_cast<float>(a.y),
                   static_cast<float>(b.x), static_cast<float>(b.y), 1,
                   {80, 220, 120});
      }
      paint.line(blob.centre.x - 4.0f, blob.centre.y, blob.centre.x + 4.0f,
                 blob.centre.y, 1, {255, 80, 40});
      paint.line(blob.centre.x, blob.centre.y - 4.0f, blob.centre.x,
                 blob.centre.y + 4.0f, 1, {255, 80, 40});
    }
  }
  const auto count = static_cast<int64_t>(blobs.size());
  findOutput("blobs")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, kColumns}, rows.data()))
            : PhVariant());
  findOutput("count")->setValue(static_cast<double>(count));
  findOutput("image")->setValue(
      shown ? PhVariant(std::shared_ptr<PhImage>(shown)) : PhVariant());
  findOutput("binary")->setValue(PhVariant(PhCv::toImage(binary)));
  // The largest on its own, for the many that want just the one.
  findOutput("center")->setValue(
      count ? PhVariant(std::make_shared<PhVector2f>(blobs.front().centre.x,
                                                     blobs.front().centre.y))
            : PhVariant());
  findOutput("radius")->setValue(
      count ? static_cast<double>(blobs.front().radius) : 0.0);
  const auto cornerCount =
      static_cast<int64_t>(corners.size()) / kCornerColumns;
  findOutput("outlines")
      ->setValue(cornerCount
                     ? PhVariant(PhTensor::fromFloats(
                           {cornerCount, kCornerColumns}, corners.data()))
                     : PhVariant());
  findOutput("outlineBlobs")
      ->setValue(cornerCount ? PhVariant(PhTensor::fromFloats(
                                   {cornerCount}, cornerBlobs.data()))
                             : PhVariant());
}

PH_REGISTRATION {
  PhType<PhCvBlobsNode>("CvBlobsNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Find Blobs")
      .property("threshold", &PhCvBlobsNode::threshold,
                &PhCvBlobsNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 255.0)
      .meta(PhMeta::EditorVisibleWhen, "automatic")
      .meta(PhMeta::EditorVisibleEquals, false)
      .meta(PhMeta::Description,
            "How bright a pixel has to be to be in a blob, 0 to 255.")
      .property("automatic", &PhCvBlobsNode::automatic,
                &PhCvBlobsNode::setAutomatic)
      .meta(PhMeta::Description,
            "Choose the threshold from each picture (Otsu's): for a scene "
            "whose light changes.")
      .property("invert", &PhCvBlobsNode::invert, &PhCvBlobsNode::setInvert)
      .meta(PhMeta::Description, "Dark patches on a light ground.")
      .property("blur", &PhCvBlobsNode::blur, &PhCvBlobsNode::setBlur)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 50.0)
      .meta(PhMeta::Description,
            "Pixels of blur first, so that noise does not break a blob up. 0: "
            "none.")
      .property("minArea", &PhCvBlobsNode::minArea, &PhCvBlobsNode::setMinArea)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Pixels: anything smaller is noise.")
      .property("maxArea", &PhCvBlobsNode::maxArea, &PhCvBlobsNode::setMaxArea)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Pixels: anything larger is not a thing (the light itself). 0: no "
            "bound.")
      .property("minRoundness", &PhCvBlobsNode::minRoundness,
                &PhCvBlobsNode::setMinRoundness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the circle round it a blob must fill, 0..1: a ball "
            "about 0.8, an arc or a bar far less. 0 keeps every shape.")
      .property("maxBlobs", &PhCvBlobsNode::maxBlobs,
                &PhCvBlobsNode::setMaxBlobs)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "The most to give, the largest first.")
      .property("outlineTolerance", &PhCvBlobsNode::outlineTolerance,
                &PhCvBlobsNode::setOutlineTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far off the outlines may be, in pixels, for having fewer "
            "corners. 0: as they were found.");
}
