#include "PhObjectDetection.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhLog.hpp"
#include "PhMlBackend.hpp"
#include "PhReflection.hpp"
#include "PhTensor.hpp"
#include <algorithm>
#include <array>
#include <cmath>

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

} // namespace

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

struct PhObjectDetector::Impl {
  std::unique_ptr<PhMlSession> session;
  std::string inputName;
  std::string outputName;
  int size = 0;
  int classes = 0;
  std::string problem;
};

PhObjectDetector::PhObjectDetector(std::unique_ptr<PhMlSession> session)
    : _impl(std::make_unique<Impl>()) {
  _impl->session = std::move(session);
  if (!_impl->session || !_impl->session->isValid()) {
    _impl->problem = "The model could not be loaded.";
    return;
  }
  const auto inputs = _impl->session->inputSpecs();
  const auto outputs = _impl->session->outputSpecs();
  if (inputs.size() != 1 || outputs.size() != 1) {
    _impl->problem = "Not a YOLOX detector: it should take one picture and "
                     "give one tensor.";
    return;
  }
  const auto &in = inputs.front().shape;
  const auto &out = outputs.front().shape;
  if (in.size() != 4 || in[1] != 3 || in[2] <= 0 || in[2] != in[3]) {
    _impl->problem = "Not a YOLOX detector: the picture should be [1, 3, S, "
                     "S] (a fixed square).";
    return;
  }
  const int size = static_cast<int>(in[2]);
  if (out.size() != 3 || out[2] < 6 || out[1] != anchorCount(size, size)) {
    _impl->problem =
        "Not Megvii's raw YOLOX output: it should be [1, " +
        std::to_string(anchorCount(size, size)) +
        ", 5 + classes]. A model exported with the boxes decoded or with "
        "NMS in it (mmdeploy's dets / labels) is read by Detect People.";
    return;
  }
  _impl->inputName = inputs.front().name;
  _impl->outputName = outputs.front().name;
  _impl->size = size;
  _impl->classes = static_cast<int>(out[2] - 5);
}

PhObjectDetector::~PhObjectDetector() = default;

bool PhObjectDetector::isValid() const { return _impl->size > 0; }
const std::string &PhObjectDetector::problem() const { return _impl->problem; }
int PhObjectDetector::inputSize() const { return _impl->size; }
int PhObjectDetector::classCount() const { return _impl->classes; }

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
