#include "PhObjectDetection.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhLog.hpp"
#include "PhMatting.hpp"
#include "PhMlBackend.hpp"
#include "PhReflection.hpp"
#include "PhTensor.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>

namespace {

constexpr std::array<std::string_view, 80> kCoco = {
    "person",        "bicycle",      "car",
    "motorcycle",    "airplane",     "bus",
    "train",         "truck",        "boat",
    "traffic light", "fire hydrant", "stop sign",
    "parking meter", "bench",        "bird",
    "cat",           "dog",          "horse",
    "sheep",         "cow",          "elephant",
    "bear",          "zebra",        "giraffe",
    "backpack",      "umbrella",     "handbag",
    "tie",           "suitcase",     "frisbee",
    "skis",          "snowboard",    "sports ball",
    "kite",          "baseball bat", "baseball glove",
    "skateboard",    "surfboard",    "tennis racket",
    "bottle",        "wine glass",   "cup",
    "fork",          "knife",        "spoon",
    "bowl",          "banana",       "apple",
    "sandwich",      "orange",       "broccoli",
    "carrot",        "hot dog",      "pizza",
    "donut",         "cake",         "chair",
    "couch",         "potted plant", "bed",
    "dining table",  "toilet",       "tv",
    "laptop",        "mouse",        "remote",
    "keyboard",      "cell phone",   "microwave",
    "oven",          "toaster",      "sink",
    "refrigerator",  "book",         "clock",
    "vase",          "scissors",     "teddy bear",
    "hair drier",    "toothbrush"};

constexpr int kStrides[] = {8, 16, 32};

// Anchors of the three grids of a square that size.
int64_t anchorCount(int width, int height) {
  int64_t count = 0;
  for (const int stride : kStrides)
    count += static_cast<int64_t>(width / stride) * (height / stride);
  return count;
}

// One integer of an integer tensor, whichever width the export chose.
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

// COCO's category id of each of the 80 classes, in their order.
constexpr std::array<int, 80> kCocoCategories = {
    1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 13, 14, 15, 16, 17,
    18, 19, 20, 21, 22, 23, 24, 25, 27, 28, 31, 32, 33, 34, 35, 36,
    37, 38, 39, 40, 41, 42, 43, 44, 46, 47, 48, 49, 50, 51, 52, 53,
    54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 67, 70, 72, 73,
    74, 75, 76, 77, 78, 79, 80, 81, 82, 84, 85, 86, 87, 88, 89, 90};
static_assert(kCocoCategories.back() == 90);

} // namespace

int phCocoIndexOfCategory(int categoryId) {
  const auto it = std::ranges::lower_bound(kCocoCategories, categoryId);
  return it != kCocoCategories.end() && *it == categoryId
             ? static_cast<int>(it - kCocoCategories.begin())
             : -1;
}

std::string_view phCocoLabel(int label) {
  return label >= 0 && label < static_cast<int>(kCoco.size()) ? kCoco[label]
                                                              : "";
}

std::shared_ptr<PhTensor> phDetectorInput(const PhImage &rgb, int size,
                                          float &scale) {
  int r = 0, g = 1, b = 2;
  switch (rgb.format()) {
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    break;
  case PhPixelFormat::BGR8:
  case PhPixelFormat::BGRA8:
    r = 2;
    b = 0;
    break;
  default:
    return nullptr;
  }
  const uint8_t *data = rgb.data();
  const int width = rgb.width();
  const int height = rgb.height();
  const int step = rgb.bytesPerPixel();
  if (!data || width <= 0 || height <= 0 || size <= 0)
    return nullptr;

  scale = std::min(static_cast<float>(size) / height,
                   static_cast<float>(size) / width);
  const int w = std::max(1, static_cast<int>(width * scale));
  const int h = std::max(1, static_cast<int>(height * scale));
  // Each axis is scaled by its own whole-pixel size, as a resize to (w, h)
  // does.
  const float sx = static_cast<float>(width) / w;
  const float sy = static_cast<float>(height) / h;
  auto tensor = PhTensor::zeros({1, 3, size, size});
  float *out = tensor->floatData();
  const size_t plane = static_cast<size_t>(size) * size;
  std::fill(out, out + 3 * plane, 114.0f);
  for (int y = 0; y < h; ++y) {
    // Bilinear, clamped at the edge as a resize samples it.
    const float fy = std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, height - 1.0f);
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(y0 + 1, height - 1);
    const float ay = fy - y0;
    for (int x = 0; x < w; ++x) {
      const float fx = std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, width - 1.0f);
      const int x0 = static_cast<int>(fx);
      const int x1 = std::min(x0 + 1, width - 1);
      const float ax = fx - x0;
      const auto at = [&](int px, int py) {
        return data + (static_cast<size_t>(py) * width + px) * step;
      };
      const uint8_t *p00 = at(x0, y0), *p10 = at(x1, y0), *p01 = at(x0, y1),
                    *p11 = at(x1, y1);
      const auto mix = [&](int c) {
        return (1 - ax) * (1 - ay) * p00[c] + ax * (1 - ay) * p10[c] +
               (1 - ax) * ay * p01[c] + ax * ay * p11[c];
      };
      const size_t i = static_cast<size_t>(y) * size + x;
      // BGR, as the detector was trained.
      out[i] = mix(b);
      out[plane + i] = mix(g);
      out[2 * plane + i] = mix(r);
    }
  }
  tensor->setLayout(PhTensorLayout::NCHW);
  return tensor;
}

float phDetectionOverlap(const PhDetection &a, const PhDetection &b) {
  const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
  const float x1 = std::min(a.x + a.width, b.x + b.width);
  const float y1 = std::min(a.y + a.height, b.y + b.height);
  const float inter = std::max(0.0f, x1 - x0) * std::max(0.0f, y1 - y0);
  const float uni = a.width * a.height + b.width * b.height - inter;
  return uni > 0.0f ? inter / uni : 0.0f;
}

std::vector<PhDetection> phKeepSurest(std::vector<PhDetection> found,
                                      float overlap) {
  std::ranges::stable_sort(found, std::ranges::greater{}, &PhDetection::score);
  std::vector<PhDetection> kept;
  for (const PhDetection &d : found)
    if (std::ranges::none_of(kept, [&](const PhDetection &k) {
          return phDetectionOverlap(k, d) > overlap;
        }))
      kept.push_back(d);
  return kept;
}

std::vector<PhDetection> phDecodeYolox(const PhTensor &output, int inputWidth,
                                       int inputHeight, float scale,
                                       float minScore, float overlap) {
  std::vector<PhDetection> found;
  const float *rows = output.floatData();
  if (!rows || output.rank() != 3 || output.dim(2) < 6 || scale <= 0.0f)
    return found;
  const int64_t count = output.dim(1);
  const int64_t width = output.dim(2);
  if (count != anchorCount(inputWidth, inputHeight))
    return found;
  const int classes = static_cast<int>(width - 5);

  int64_t row = 0;
  for (const int stride : kStrides) {
    const int cellsX = inputWidth / stride;
    const int cellsY = inputHeight / stride;
    for (int gy = 0; gy < cellsY; ++gy)
      for (int gx = 0; gx < cellsX; ++gx, ++row) {
        const float *r = rows + row * width;
        const float objectness = r[4];
        if (objectness < minScore)
          continue;
        const float *best = std::max_element(r + 5, r + 5 + classes);
        const float score = objectness * *best;
        if (score < minScore)
          continue;
        const float cx = (r[0] + gx) * stride;
        const float cy = (r[1] + gy) * stride;
        const float w = std::exp(r[2]) * stride;
        const float h = std::exp(r[3]) * stride;
        found.push_back({(cx - w * 0.5f) / scale, (cy - h * 0.5f) / scale,
                         w / scale, h / scale, static_cast<int>(best - (r + 5)),
                         score});
      }
  }

  // The most certain of what overlaps, whatever the class (the demo's
  // class-agnostic NMS): one thing is not both a cup and a bowl.
  std::ranges::stable_sort(found, std::greater{}, &PhDetection::score);
  std::vector<PhDetection> kept;
  for (const auto &candidate : found)
    if (std::ranges::none_of(kept, [&](const PhDetection &k) {
          return phDetectionOverlap(k, candidate) > overlap;
        }))
      kept.push_back(candidate);
  return kept;
}

std::vector<PhDetection> phDecodeDetr(const PhTensor &labels,
                                      const PhTensor &boxes,
                                      const PhTensor &scores, float minScore) {
  std::vector<PhDetection> found;
  const float *b = boxes.floatData();
  const float *s = scores.floatData();
  if (!b || !s || boxes.rank() != 3 || boxes.dim(2) != 4 ||
      scores.rank() != 2 || labels.rank() != 2)
    return found;
  // The first picture of the batch: the only one given.
  const int64_t count = boxes.dim(1);
  if (scores.dim(1) != count || labels.dim(1) != count)
    return found;
  for (int64_t q = 0; q < count; ++q) {
    if (s[q] < minScore)
      continue;
    const float *box = b + q * 4;
    found.push_back({box[0], box[1], box[2] - box[0], box[3] - box[1],
                     static_cast<int>(integerAt(labels, q)), s[q]});
  }
  // Sorted already by the export's top-k; said here rather than trusted.
  std::ranges::stable_sort(found, std::greater{}, &PhDetection::score);
  return found;
}

std::vector<PhDetection> phDecodeDetrHead(const PhTensor &logits,
                                          const PhTensor &boxes, int width,
                                          int height, float minScore) {
  std::vector<PhDetection> found;
  const float *l = logits.floatData();
  const float *b = boxes.floatData();
  if (!l || !b || logits.rank() != 3 || boxes.rank() != 3 ||
      boxes.dim(2) != 4 || logits.dim(1) != boxes.dim(1) || width <= 0 ||
      height <= 0)
    return found;
  const int64_t queries = boxes.dim(1);
  const int64_t classes = logits.dim(2);
  const bool categories = classes > static_cast<int64_t>(kCoco.size());
  // A score at least minScore is a logit at least this.
  const float least =
      minScore <= 0.0f   ? -std::numeric_limits<float>::infinity()
      : minScore >= 1.0f ? std::numeric_limits<float>::infinity()
                         : std::log(minScore / (1.0f - minScore));
  // The first picture of the batch: the only one given.
  for (int64_t q = 0; q < queries; ++q) {
    const float *row = l + q * classes;
    int best = -1;
    float bestLogit = least;
    for (int64_t c = 0; c < classes; ++c) {
      const int label = categories ? phCocoIndexOfCategory(static_cast<int>(c))
                                   : static_cast<int>(c);
      if (label >= 0 && row[c] >= bestLogit) {
        best = label;
        bestLogit = row[c];
      }
    }
    if (best < 0)
      continue;
    const float *box = b + q * 4;
    const float w = std::max(box[2], 0.0f) * width;
    const float h = std::max(box[3], 0.0f) * height;
    found.push_back({box[0] * width - 0.5f * w, box[1] * height - 0.5f * h, w,
                     h, best, 1.0f / (1.0f + std::exp(-bestLogit))});
  }
  std::ranges::stable_sort(found, std::greater{}, &PhDetection::score);
  return found;
}

struct PhObjectDetector::Impl {
  std::unique_ptr<PhMlSession> session;
  PhDetectorKind kind = PhDetectorKind::Unknown;
  std::string inputName;
  std::string outputName;
  int size = 0;
  int classes = 0;
  std::string problem;
  // A DETR's.
  int width = 0, height = 0;
  std::string sizesName;
  PhTensorDType sizesType = PhTensorDType::Int64;
  std::string labelsName, boxesName, scoresName;
  // A bare head's.
  std::string logitsName;
  bool imageNet = false;
  // Whether the export leaves the picture's size free.
  bool freeWidth = false, freeHeight = false;

  bool readYolox(const std::vector<PhTensorSpec> &inputs,
                 const std::vector<PhTensorSpec> &outputs);
  bool readDetr(const std::vector<PhTensorSpec> &inputs,
                const std::vector<PhTensorSpec> &outputs);
  bool readDetrHead(const std::vector<PhTensorSpec> &inputs,
                    const std::vector<PhTensorSpec> &outputs);
};

// One square picture in, the raw head out.
bool PhObjectDetector::Impl::readYolox(
    const std::vector<PhTensorSpec> &inputs,
    const std::vector<PhTensorSpec> &outputs) {
  if (inputs.size() != 1 || outputs.size() != 1)
    return false;
  const auto &in = inputs.front().shape;
  const auto &out = outputs.front().shape;
  if (in.size() != 4 || in[1] != 3 || in[2] <= 0 || in[2] != in[3]) {
    problem = "Not a YOLOX detector: the picture should be [1, 3, S, S] (a "
              "fixed square).";
    return false;
  }
  const int square = static_cast<int>(in[2]);
  if (out.size() != 3 || out[2] < 6 || out[1] != anchorCount(square, square)) {
    problem = "Not Megvii's raw YOLOX output: it should be [1, " +
              std::to_string(anchorCount(square, square)) +
              ", 5 + classes]. A model exported with the boxes decoded or with "
              "NMS in it (mmdeploy's dets / labels) is read by Detect People.";
    return false;
  }
  kind = PhDetectorKind::Yolox;
  inputName = inputs.front().name;
  outputName = outputs.front().name;
  size = width = height = square;
  classes = static_cast<int>(out[2] - 5);
  return true;
}

// A picture and the sizes to scale to in; labels, boxes and scores out. Told
// by shape and type, so a renamed export reads the same.
bool PhObjectDetector::Impl::readDetr(
    const std::vector<PhTensorSpec> &inputs,
    const std::vector<PhTensorSpec> &outputs) {
  if (inputs.size() != 2 || outputs.size() != 3)
    return false;
  const PhTensorSpec *picture = nullptr, *sizes = nullptr;
  for (const auto &spec : inputs)
    if (spec.shape.size() == 4 && spec.shape[1] == 3 &&
        spec.dtype == PhTensorDType::Float32)
      picture = &spec;
    else if (spec.shape.size() == 2 && spec.shape[1] == 2)
      sizes = &spec;
  const PhTensorSpec *labels = nullptr, *boxes = nullptr, *scores = nullptr;
  for (const auto &spec : outputs)
    if (spec.shape.size() == 3 && spec.shape[2] == 4)
      boxes = &spec;
    else if (spec.shape.size() == 2 && isInteger(spec.dtype))
      labels = &spec;
    else if (spec.shape.size() == 2 && spec.dtype == PhTensorDType::Float32)
      scores = &spec;
  if (!picture || !sizes || !labels || !boxes || !scores) {
    problem = "Not an RT-DETR export: it should take \"images\" [N, 3, H, "
              "W] and \"orig_target_sizes\" [N, 2], and give \"labels\", "
              "\"boxes\" [N, Q, 4] and \"scores\".";
    return false;
  }
  kind = PhDetectorKind::Detr;
  inputName = picture->name;
  sizesName = sizes->name;
  sizesType = sizes->dtype;
  labelsName = labels->name;
  boxesName = boxes->name;
  scoresName = scores->name;
  // An export with a free size is given what they all are trained at.
  freeHeight = picture->shape[2] <= 0;
  freeWidth = picture->shape[3] <= 0;
  height = freeHeight ? 640 : static_cast<int>(picture->shape[2]);
  width = freeWidth ? 640 : static_cast<int>(picture->shape[3]);
  size = width;
  return true;
}

// One picture in; per query, logits for each class and a box out (and
// whatever else an export adds, such as masks). Told by shape, so the names
// each exporter chooses (logits / pred_boxes, labels / dets) read the same.
bool PhObjectDetector::Impl::readDetrHead(
    const std::vector<PhTensorSpec> &inputs,
    const std::vector<PhTensorSpec> &outputs) {
  if (inputs.size() != 1 || outputs.size() < 2)
    return false;
  const auto &in = inputs.front();
  if (in.shape.size() != 4 || in.shape[1] != 3 ||
      in.dtype != PhTensorDType::Float32)
    return false;
  const PhTensorSpec *boxes = nullptr, *logits = nullptr;
  for (const auto &spec : outputs) {
    if (spec.shape.size() != 3 || spec.dtype != PhTensorDType::Float32)
      continue;
    if (spec.shape[2] == 4 && !boxes)
      boxes = &spec;
    else if (!logits)
      logits = &spec;
  }
  if (!boxes || !logits ||
      (boxes->shape[1] > 0 && logits->shape[1] > 0 &&
       boxes->shape[1] != logits->shape[1]))
    return false;
  kind = PhDetectorKind::DetrHead;
  inputName = in.name;
  boxesName = boxes->name;
  logitsName = logits->name;
  classes = logits->shape[2] > 0 ? static_cast<int>(logits->shape[2]) : 0;
  freeHeight = in.shape[2] <= 0;
  freeWidth = in.shape[3] <= 0;
  height = freeHeight ? 640 : static_cast<int>(in.shape[2]);
  width = freeWidth ? 640 : static_cast<int>(in.shape[3]);
  size = width;
  return true;
}

PhObjectDetector::PhObjectDetector(std::unique_ptr<PhMlSession> session)
    : _impl(std::make_unique<Impl>()) {
  _impl->session = std::move(session);
  if (!_impl->session || !_impl->session->isValid()) {
    _impl->problem = "The model could not be loaded.";
    return;
  }
  const auto inputs = _impl->session->inputSpecs();
  const auto outputs = _impl->session->outputSpecs();
  if (_impl->readYolox(inputs, outputs) || _impl->readDetr(inputs, outputs))
    return;
  // A one-picture model with one output was taken for a YOLOX and said why it
  // is not one; a bare head has two.
  if (outputs.size() >= 2 && _impl->readDetrHead(inputs, outputs)) {
    _impl->problem.clear();
    return;
  }
  if (_impl->problem.empty())
    _impl->problem =
        "Not a detector it reads: a YOLOX one takes one picture and gives one "
        "tensor, an RT-DETR export takes the picture and its size and gives "
        "labels, boxes and scores, a bare DETR head takes one picture and "
        "gives logits and boxes.";
}

PhObjectDetector::~PhObjectDetector() = default;

bool PhObjectDetector::isValid() const {
  return _impl->kind != PhDetectorKind::Unknown;
}
PhDetectorKind PhObjectDetector::kind() const { return _impl->kind; }
const std::string &PhObjectDetector::problem() const { return _impl->problem; }
int PhObjectDetector::inputSize() const { return _impl->size; }
int PhObjectDetector::classCount() const { return _impl->classes; }
void PhObjectDetector::setImageNetValues(bool imageNet) {
  _impl->imageNet = imageNet;
}
bool PhObjectDetector::imageNetValues() const { return _impl->imageNet; }
void PhObjectDetector::setFreeInputSize(int size) {
  if (_impl->kind != PhDetectorKind::Detr &&
      _impl->kind != PhDetectorKind::DetrHead)
    return;
  size = size > 0 ? size : 640;
  if (_impl->freeWidth)
    _impl->width = size;
  if (_impl->freeHeight)
    _impl->height = size;
  _impl->size = _impl->width;
}

std::vector<PhDetection> PhObjectDetector::detect(const PhImage &picture,
                                                  float minScore,
                                                  float overlap) {
  if (!isValid())
    return {};
  // Any other picture (grey, YUV, float) as the RGB it shows.
  std::shared_ptr<PhImage> converted;
  const PhImage *rgb = &picture;
  switch (picture.format()) {
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGR8:
  case PhPixelFormat::BGRA8:
    break;
  default:
    converted = PhImageOps::convert(picture, PhPixelFormat::RGB8);
    if (!converted)
      return {};
    rgb = converted.get();
  }
  if (_impl->kind == PhDetectorKind::Detr) {
    // Stretched to the model's size as their dataloader resizes it, averaged
    // when shrinking; the boxes come back in the picture's own pixels.
    auto input = phMattingInput(*rgb, _impl->width, _impl->height, false,
                                PhMattingValues::Unit);
    auto sizes = PhTensor::zeros({1, 2}, _impl->sizesType);
    if (!input || !sizes)
      return {};
    if (_impl->sizesType == PhTensorDType::Int32) {
      auto *v = reinterpret_cast<int32_t *>(sizes->data());
      v[0] = rgb->width();
      v[1] = rgb->height();
    } else if (_impl->sizesType == PhTensorDType::Float32) {
      sizes->floatData()[0] = static_cast<float>(rgb->width());
      sizes->floatData()[1] = static_cast<float>(rgb->height());
    } else {
      auto *v = reinterpret_cast<int64_t *>(sizes->data());
      v[0] = rgb->width();
      v[1] = rgb->height();
    }
    const PhTensorMap out = _impl->session->run(
        {{_impl->inputName, input}, {_impl->sizesName, sizes}});
    const auto get = [&](const std::string &name) -> const PhTensor * {
      const auto it = out.find(name);
      return it != out.end() && it->second ? it->second.get() : nullptr;
    };
    const PhTensor *labels = get(_impl->labelsName);
    const PhTensor *boxes = get(_impl->boxesName);
    const PhTensor *scores = get(_impl->scoresName);
    if (!labels || !boxes || !scores)
      return {};
    return phDecodeDetr(*labels, *boxes, *scores, minScore);
  }
  if (_impl->kind == PhDetectorKind::DetrHead) {
    // Stretched, RGB 0..1, as Hugging Face's RT-DETR image processor makes
    // it; the boxes are fractions of it, so of the picture.
    auto input = phMattingInput(*rgb, _impl->width, _impl->height, false,
                                _impl->imageNet ? PhMattingValues::ImageNet
                                                : PhMattingValues::Unit);
    if (!input)
      return {};
    const PhTensorMap out = _impl->session->run({{_impl->inputName, input}});
    const auto logits = out.find(_impl->logitsName);
    const auto boxes = out.find(_impl->boxesName);
    if (logits == out.end() || boxes == out.end() || !logits->second ||
        !boxes->second)
      return {};
    return phDecodeDetrHead(*logits->second, *boxes->second, rgb->width(),
                            rgb->height(), minScore);
  }

  float scale = 1.0f;
  auto input = phDetectorInput(*rgb, _impl->size, scale);
  if (!input)
    return {};
  const PhTensorMap found = _impl->session->run({{_impl->inputName, input}});
  const auto it = found.find(_impl->outputName);
  if (it == found.end() || !it->second)
    return {};
  return phDecodeYolox(*it->second, _impl->size, _impl->size, scale, minScore,
                       overlap);
}

PH_REGISTRATION {
  PhType<PhDetection>("Detection")
      .module("CV")
      .constructor<>()
      .property("x", &PhDetection::x)
      .meta(PhMeta::Description, "Left edge, in the picture's pixels")
      .property("y", &PhDetection::y)
      .meta(PhMeta::Description, "Top edge, in the picture's pixels")
      .property("width", &PhDetection::width)
      .property("height", &PhDetection::height)
      .property("label", &PhDetection::label)
      .meta(PhMeta::Description, "The class's index (COCO's 80, for COCO)")
      .property("score", &PhDetection::score)
      .readonly_property("name", [](const PhDetection &d) {
        return std::string(phCocoLabel(d.label));
      });
}
