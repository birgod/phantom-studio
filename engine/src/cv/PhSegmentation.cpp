#include "cv/PhSegmentation.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhMatting.hpp"
#include "cv/PhObjectDetection.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "ml/PhMlBackend.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

namespace {

// Segments a segmentation can number in its uint16_t pixels.
constexpr size_t kMostSegments = std::numeric_limits<uint16_t>::max();

int64_t integerAt(const PhTensor &t, int64_t i) {
  switch (t.dtype()) {
  case PhTensorDType::Int64:
    return reinterpret_cast<const int64_t *>(t.data())[i];
  case PhTensorDType::Int32:
    return reinterpret_cast<const int32_t *>(t.data())[i];
  case PhTensorDType::Float32:
    return static_cast<int64_t>(t.floatData()[i]);
  default:
    return -1;
  }
}

bool isInteger(PhTensorDType dtype) {
  return dtype == PhTensorDType::Int64 || dtype == PhTensorDType::Int32;
}

std::shared_ptr<const PhImage> asRgb(const PhImage &picture) {
  switch (picture.format()) {
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return std::shared_ptr<const PhImage>(std::shared_ptr<const PhImage>(),
                                          &picture);
  default:
    return PhImageOps::convert(picture, PhPixelFormat::RGB8);
  }
}

} // namespace

int PhSegmentation::segmentAt(int x, int y) const {
  if (x < 0 || y < 0 || x >= width || y >= height)
    return -1;
  return static_cast<int>(at[static_cast<size_t>(y) * width + x]) - 1;
}

PhSegmentation phSegmentsOfMasks(const PhTensor &boxes, const PhTensor &labels,
                                 const PhTensor &scores, const PhTensor &masks,
                                 int width, int height, float minScore,
                                 bool cocoCategories) {
  PhSegmentation out;
  out.width = width;
  out.height = height;
  out.at.assign(static_cast<size_t>(width) * height, 0);
  const int64_t count = scores.elementCount();
  if (masks.rank() != 4 || masks.dtype() != PhTensorDType::Float32 ||
      !scores.floatData() || masks.dim(0) != count ||
      labels.elementCount() != count || boxes.elementCount() != count * 4)
    return out;
  const int64_t mh = masks.dim(2), mw = masks.dim(3);
  std::vector<int64_t> order(count);
  std::iota(order.begin(), order.end(), 0);
  std::ranges::stable_sort(order, std::greater{},
                           [&](int64_t i) { return scores.floatData()[i]; });
  for (const int64_t i : order) {
    const float score = scores.floatData()[i];
    if (score < minScore || out.segments.size() >= kMostSegments)
      break;
    int label = static_cast<int>(integerAt(labels, i));
    if (cocoCategories)
      label = phCocoIndexOfCategory(label);
    if (label < 0)
      continue;
    const float *mask = masks.floatData() + i * mh * mw;
    const auto index = static_cast<uint16_t>(out.segments.size() + 1);
    // The mask is 0 outside its box: only the box is looked at.
    const float *box = boxes.floatData() + i * 4;
    const int x0 =
        std::clamp(static_cast<int>(std::floor(box[0])) - 1, 0, width - 1);
    const int y0 =
        std::clamp(static_cast<int>(std::floor(box[1])) - 1, 0, height - 1);
    const int x1 =
        std::clamp(static_cast<int>(std::ceil(box[2])) + 1, 0, width - 1);
    const int y1 =
        std::clamp(static_cast<int>(std::ceil(box[3])) + 1, 0, height - 1);
    PhSegment segment;
    segment.label = label;
    segment.score = score;
    int lowX = width, lowY = height, highX = -1, highY = -1;
    for (int y = y0; y <= y1; ++y) {
      const int64_t my = std::min<int64_t>(y * mh / height, mh - 1);
      for (int x = x0; x <= x1; ++x) {
        const int64_t mx = std::min<int64_t>(x * mw / width, mw - 1);
        uint16_t &at = out.at[static_cast<size_t>(y) * width + x];
        if (at || mask[my * mw + mx] <= 0.5f)
          continue;
        at = index;
        ++segment.pixels;
        lowX = std::min(lowX, x);
        lowY = std::min(lowY, y);
        highX = std::max(highX, x);
        highY = std::max(highY, y);
      }
    }
    if (!segment.pixels)
      continue;
    segment.x = static_cast<float>(lowX);
    segment.y = static_cast<float>(lowY);
    segment.width = static_cast<float>(highX - lowX + 1);
    segment.height = static_cast<float>(highY - lowY + 1);
    out.segments.push_back(segment);
  }
  return out;
}

PhSegmentation phSegmentsOfClasses(const PhTensor &scores, int width,
                                   int height, int background, float minScore,
                                   uint32_t minPixels) {
  PhSegmentation out;
  out.width = width;
  out.height = height;
  const size_t area = static_cast<size_t>(width) * height;
  out.at.assign(area, 0);
  if (scores.rank() != 4 || !scores.floatData() || scores.dim(1) < 2 ||
      width <= 0 || height <= 0)
    return out;
  const int64_t classes = scores.dim(1), h = scores.dim(2), w = scores.dim(3);
  const size_t plane = static_cast<size_t>(w) * h;
  const float *data = scores.floatData();

  // Each pixel's best class and how sure (softmax), the scores sampled
  // bilinearly where the model's grid is not the picture's.
  std::vector<int16_t> best(area, -1);
  std::vector<float> sure(area, 0.0f);
  std::vector<float> values(classes);
  const bool same = w == width && h == height;
  const float sx = static_cast<float>(w) / width;
  const float sy = static_cast<float>(h) / height;
  for (int y = 0; y < height; ++y) {
    const float fy = std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, h - 1.0f);
    const int64_t y0 = static_cast<int64_t>(fy);
    const int64_t y1 = std::min(y0 + 1, h - 1);
    const float ty = fy - y0;
    for (int x = 0; x < width; ++x) {
      if (same) {
        for (int64_t c = 0; c < classes; ++c)
          values[c] = data[c * plane + static_cast<size_t>(y) * w + x];
      } else {
        const float fx = std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, w - 1.0f);
        const int64_t x0 = static_cast<int64_t>(fx);
        const int64_t x1 = std::min(x0 + 1, w - 1);
        const float tx = fx - x0;
        for (int64_t c = 0; c < classes; ++c) {
          const float *p = data + c * plane;
          const float top = p[y0 * w + x0] * (1 - tx) + p[y0 * w + x1] * tx;
          const float bottom = p[y1 * w + x0] * (1 - tx) + p[y1 * w + x1] * tx;
          values[c] = top * (1 - ty) + bottom * ty;
        }
      }
      const auto top = std::ranges::max_element(values);
      float sum = 0.0f;
      for (const float v : values)
        sum += std::exp(v - *top);
      const size_t at = static_cast<size_t>(y) * width + x;
      best[at] = static_cast<int16_t>(top - values.begin());
      sure[at] = 1.0f / sum;
    }
  }

  // Connected pieces of one class (4-neighbours).
  struct Piece {
    int label = 0;
    uint32_t pixels = 0;
    double sure = 0.0;
    int lowX = 0, lowY = 0, highX = 0, highY = 0;
  };
  std::vector<int32_t> pieceOf(area, -1);
  std::vector<Piece> pieces;
  std::vector<size_t> front;
  for (size_t start = 0; start < area; ++start) {
    if (pieceOf[start] >= 0 || best[start] == background || best[start] < 0)
      continue;
    const auto id = static_cast<int32_t>(pieces.size());
    Piece piece;
    piece.label = best[start];
    piece.lowX = piece.highX = static_cast<int>(start % width);
    piece.lowY = piece.highY = static_cast<int>(start / width);
    pieceOf[start] = id;
    front.assign(1, start);
    while (!front.empty()) {
      const size_t at = front.back();
      front.pop_back();
      const int x = static_cast<int>(at % width);
      const int y = static_cast<int>(at / width);
      ++piece.pixels;
      piece.sure += sure[at];
      piece.lowX = std::min(piece.lowX, x);
      piece.lowY = std::min(piece.lowY, y);
      piece.highX = std::max(piece.highX, x);
      piece.highY = std::max(piece.highY, y);
      const auto visit = [&](size_t next) {
        if (pieceOf[next] < 0 && best[next] == piece.label) {
          pieceOf[next] = id;
          front.push_back(next);
        }
      };
      if (x > 0)
        visit(at - 1);
      if (x + 1 < width)
        visit(at + 1);
      if (y > 0)
        visit(at - width);
      if (y + 1 < height)
        visit(at + width);
    }
    pieces.push_back(piece);
  }

  std::vector<int32_t> kept;
  for (size_t i = 0; i < pieces.size(); ++i)
    if (pieces[i].pixels >= minPixels &&
        pieces[i].sure / pieces[i].pixels >= minScore)
      kept.push_back(static_cast<int32_t>(i));
  std::ranges::stable_sort(kept, std::greater{}, [&](int32_t i) {
    return pieces[i].sure / pieces[i].pixels;
  });
  if (kept.size() > kMostSegments)
    kept.resize(kMostSegments);
  std::vector<uint16_t> number(pieces.size(), 0);
  for (size_t i = 0; i < kept.size(); ++i) {
    const Piece &p = pieces[kept[i]];
    number[kept[i]] = static_cast<uint16_t>(i + 1);
    out.segments.push_back(
        {p.label, static_cast<float>(p.sure / p.pixels),
         static_cast<float>(p.lowX), static_cast<float>(p.lowY),
         static_cast<float>(p.highX - p.lowX + 1),
         static_cast<float>(p.highY - p.lowY + 1), p.pixels});
  }
  for (size_t at = 0; at < area; ++at)
    if (pieceOf[at] >= 0)
      out.at[at] = number[pieceOf[at]];
  return out;
}

std::shared_ptr<PhImage>
phPaintSegments(const PhImage &picture, const PhSegmentation &segmentation,
                const std::vector<std::string> &names) {
  auto shown = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
  if (!shown || segmentation.width <= 0 || segmentation.height <= 0)
    return shown;
  const int w = shown->width(), h = shown->height();
  // The segmentation's pixel under each of the picture's (they may differ in
  // size).
  const auto segmentUnder = [&](int x, int y) {
    return segmentation.segmentAt(x * segmentation.width / w,
                                  y * segmentation.height / h);
  };
  std::vector<std::array<uint8_t, 3>> colours;
  for (const PhSegment &segment : segmentation.segments) {
    const PhColor c = phObjectLabelColour(phClassName(names, segment.label));
    colours.push_back({PhColor::floatToByte(c.r), PhColor::floatToByte(c.g),
                       PhColor::floatToByte(c.b)});
  }
  uint8_t *pixels = shown->data();
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int segment = segmentUnder(x, y);
      if (segment < 0)
        continue;
      const auto &colour = colours[segment];
      // Its edge solid, its inside tinted.
      const bool edge = segmentUnder(std::max(x - 1, 0), y) != segment ||
                        segmentUnder(std::min(x + 1, w - 1), y) != segment ||
                        segmentUnder(x, std::max(y - 1, 0)) != segment ||
                        segmentUnder(x, std::min(y + 1, h - 1)) != segment;
      uint8_t *p = pixels + (static_cast<size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c)
        p[c] = edge ? colour[c] : static_cast<uint8_t>((p[c] + colour[c]) / 2);
    }
  return shown;
}

std::shared_ptr<PhImage> phSegmentLabels(const PhSegmentation &segmentation) {
  if (segmentation.width <= 0 || segmentation.height <= 0)
    return nullptr;
  auto labels = std::make_shared<PhImage>(
      segmentation.width, segmentation.height, PhPixelFormat::R8);
  uint8_t *out = labels->data();
  for (size_t i = 0; i < segmentation.at.size(); ++i) {
    const int segment = segmentation.at[i];
    out[i] = segment ? static_cast<uint8_t>(std::min(
                           segmentation.segments[segment - 1].label + 1, 255))
                     : 0;
  }
  return labels;
}

struct PhSegmenter::Impl {
  std::unique_ptr<PhMlSession> session;
  PhSegmenterKind kind = PhSegmenterKind::Unknown;
  std::string problem;
  std::string inputName;
  // An instance model's.
  std::string boxesName, labelsName, scoresName, masksName;
  // A semantic model's.
  std::string scoresOutput;
  int classes = 0;
  int fixedWidth = 0, fixedHeight = 0;
  int longerSide = 640;
  std::vector<std::string> names, ownNames;

  bool readInstances(const std::vector<PhTensorSpec> &inputs,
                     const std::vector<PhTensorSpec> &outputs);
  bool readSemantic(const std::vector<PhTensorSpec> &inputs,
                    const std::vector<PhTensorSpec> &outputs);
};

// One picture [3, H, W] in; boxes, labels, scores and masks out. Told by shape
// and type, so a renamed export reads the same.
bool PhSegmenter::Impl::readInstances(
    const std::vector<PhTensorSpec> &inputs,
    const std::vector<PhTensorSpec> &outputs) {
  if (inputs.size() != 1 || outputs.size() != 4)
    return false;
  const auto &in = inputs.front();
  if (in.shape.size() != 3 || in.shape[0] != 3 ||
      in.dtype != PhTensorDType::Float32)
    return false;
  const PhTensorSpec *boxes = nullptr, *labels = nullptr, *scores = nullptr,
                     *masks = nullptr;
  for (const auto &spec : outputs)
    if (spec.shape.size() == 4)
      masks = &spec;
    else if (spec.shape.size() == 2 && spec.shape[1] == 4)
      boxes = &spec;
    else if (spec.shape.size() == 1 && isInteger(spec.dtype))
      labels = &spec;
    else if (spec.shape.size() == 1)
      scores = &spec;
  if (!boxes || !labels || !scores || !masks)
    return false;
  kind = PhSegmenterKind::Instances;
  inputName = in.name;
  boxesName = boxes->name;
  labelsName = labels->name;
  scoresName = scores->name;
  masksName = masks->name;
  return true;
}

// One picture [1, 3, H, W] in, one [1, C, h, w] of scores out.
bool PhSegmenter::Impl::readSemantic(const std::vector<PhTensorSpec> &inputs,
                                     const std::vector<PhTensorSpec> &outputs) {
  if (inputs.size() != 1 || outputs.empty())
    return false;
  const auto &in = inputs.front();
  if (in.shape.size() != 4 || in.shape[1] != 3 ||
      in.dtype != PhTensorDType::Float32)
    return false;
  const auto &out = outputs.front();
  if (out.shape.size() != 4 || out.dtype != PhTensorDType::Float32 ||
      (out.shape[1] > 0 && out.shape[1] < 2))
    return false;
  kind = PhSegmenterKind::Semantic;
  inputName = in.name;
  scoresOutput = out.name;
  classes = out.shape[1] > 0 ? static_cast<int>(out.shape[1]) : 0;
  fixedHeight = in.shape[2] > 0 ? static_cast<int>(in.shape[2]) : 0;
  fixedWidth = in.shape[3] > 0 ? static_cast<int>(in.shape[3]) : 0;
  return true;
}

PhSegmenter::PhSegmenter(std::unique_ptr<PhMlSession> session)
    : _impl(std::make_unique<Impl>()) {
  _impl->session = std::move(session);
  if (!_impl->session || !_impl->session->isValid()) {
    _impl->problem = "The model could not be loaded.";
    return;
  }
  _impl->ownNames = phClassNamesOfMetadata(_impl->session->metadata());
  _impl->names = _impl->ownNames;
  const auto inputs = _impl->session->inputSpecs();
  const auto outputs = _impl->session->outputSpecs();
  if (_impl->readInstances(inputs, outputs) ||
      _impl->readSemantic(inputs, outputs))
    return;
  _impl->problem =
      "Not a segmentation model it reads: an instance model (torchvision's "
      "Mask R-CNN export) takes one picture [3, H, W] and gives boxes, "
      "labels, scores and masks; a semantic one takes [1, 3, H, W] and gives "
      "[1, classes, h, w].";
}

PhSegmenter::~PhSegmenter() = default;

bool PhSegmenter::isValid() const {
  return _impl->kind != PhSegmenterKind::Unknown;
}
PhSegmenterKind PhSegmenter::kind() const { return _impl->kind; }
const std::string &PhSegmenter::problem() const { return _impl->problem; }
int PhSegmenter::classCount() const { return _impl->classes; }
void PhSegmenter::setClassNames(std::vector<std::string> names) {
  _impl->names = names.empty() ? _impl->ownNames : std::move(names);
}
const std::vector<std::string> &PhSegmenter::classNames() const {
  return _impl->names;
}
void PhSegmenter::setInputSize(int longerSide) {
  _impl->longerSide = longerSide > 0 ? longerSide : 640;
}

PhSegmentation PhSegmenter::segment(const PhImage &picture, float minScore,
                                    uint32_t minPixels) {
  if (!isValid())
    return {};
  const auto rgb = asRgb(picture);
  if (!rgb)
    return {};
  const int width = rgb->width(), height = rgb->height();

  if (_impl->kind == PhSegmenterKind::Instances) {
    auto input =
        phMattingInput(*rgb, width, height, false, PhMattingValues::Unit);
    if (!input)
      return {};
    // [1, 3, H, W] -> [3, H, W]: the same floats.
    auto chw = PhTensor::fromFloats({3, height, width}, input->floatData());
    const PhTensorMap out = _impl->session->run({{_impl->inputName, chw}});
    const auto get = [&](const std::string &name) -> const PhTensor * {
      const auto it = out.find(name);
      return it != out.end() && it->second ? it->second.get() : nullptr;
    };
    const PhTensor *boxes = get(_impl->boxesName);
    const PhTensor *labels = get(_impl->labelsName);
    const PhTensor *scores = get(_impl->scoresName);
    const PhTensor *masks = get(_impl->masksName);
    if (!boxes || !labels || !scores || !masks)
      return {};
    return phSegmentsOfMasks(*boxes, *labels, *scores, *masks, width, height,
                             minScore, /*cocoCategories=*/_impl->names.empty());
  }

  int w = _impl->fixedWidth, h = _impl->fixedHeight;
  if (!w || !h) {
    const float scale = std::min(1.0f, static_cast<float>(_impl->longerSide) /
                                           std::max(width, height));
    w = w ? w : std::max(1, static_cast<int>(std::lround(width * scale)));
    h = h ? h : std::max(1, static_cast<int>(std::lround(height * scale)));
  }
  auto input = phMattingInput(*rgb, w, h, false, PhMattingValues::ImageNet);
  if (!input)
    return {};
  const PhTensorMap out = _impl->session->run({{_impl->inputName, input}});
  const auto it = out.find(_impl->scoresOutput);
  if (it == out.end() || !it->second)
    return {};
  const int background = phClassIndex(_impl->names, "background");
  return phSegmentsOfClasses(*it->second, width, height, background, minScore,
                             minPixels);
}

void phKeepClasses(PhSegmentation &segmentation,
                   const std::vector<std::string> &classes,
                   const std::vector<std::string> &names) {
  if (classes.empty())
    return;
  std::vector<uint16_t> number(segmentation.segments.size() + 1, 0);
  std::vector<PhSegment> kept;
  for (size_t i = 0; i < segmentation.segments.size(); ++i) {
    const PhSegment &segment = segmentation.segments[i];
    if (phClassIndex(classes, phClassName(names, segment.label)) < 0)
      continue;
    kept.push_back(segment);
    number[i + 1] = static_cast<uint16_t>(kept.size());
  }
  for (uint16_t &at : segmentation.at)
    at = number[at];
  segmentation.segments = std::move(kept);
}
