#include "cv/PhObjectDetection.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhMatting.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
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

namespace {

// As phDetectorInput, but the picture fills the square, each axis scaled by
// its own factor (the square's side over the picture's).
std::shared_ptr<PhTensor> yoloxStretched(const PhImage &rgb, int size,
                                         float &sx, float &sy) {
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
  const int width = rgb.width(), height = rgb.height();
  const int step = rgb.bytesPerPixel();
  if (!data || width <= 0 || height <= 0 || size <= 0)
    return nullptr;
  sx = static_cast<float>(size) / width;
  sy = static_cast<float>(size) / height;
  auto tensor = PhTensor::zeros({1, 3, size, size});
  float *out = tensor->floatData();
  const size_t plane = static_cast<size_t>(size) * size;
  for (int y = 0; y < size; ++y) {
    const float fy = std::clamp((y + 0.5f) / sy - 0.5f, 0.0f, height - 1.0f);
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(y0 + 1, height - 1);
    const float ay = fy - y0;
    for (int x = 0; x < size; ++x) {
      const float fx = std::clamp((x + 0.5f) / sx - 0.5f, 0.0f, width - 1.0f);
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
      out[i] = mix(b);
      out[plane + i] = mix(g);
      out[2 * plane + i] = mix(r);
    }
  }
  tensor->setLayout(PhTensorLayout::NCHW);
  return tensor;
}

} // namespace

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

std::vector<PhDetection> phSoftNms(std::vector<PhDetection> found, float sigma,
                                   float minScore) {
  sigma = std::max(sigma, 1e-6f);
  std::vector<PhDetection> kept;
  while (!found.empty()) {
    const auto best = std::ranges::max_element(found, {}, &PhDetection::score);
    const PhDetection top = *best;
    found.erase(best);
    // The rest are no surer, and only get less sure.
    if (top.score < minScore)
      break;
    kept.push_back(top);
    for (PhDetection &d : found) {
      const float iou = phDetectionOverlap(top, d);
      d.score *= std::exp(-iou * iou / sigma);
    }
  }
  return kept;
}

std::vector<PhDetection> phFuseBoxes(const std::vector<PhDetectionLook> &looks,
                                     float overlap, float minScore) {
  struct Entry {
    PhDetection d;
    size_t look = 0;
    float weight = 1.0f;
  };
  std::vector<Entry> all;
  for (size_t l = 0; l < looks.size(); ++l)
    for (const PhDetection &d : looks[l].found)
      all.push_back({d, l, std::max(looks[l].weight, 0.0f)});
  std::ranges::stable_sort(all, std::ranges::greater{},
                           [](const Entry &e) { return e.d.score * e.weight; });

  struct Cluster {
    std::vector<const Entry *> members;
    PhDetection fused;
  };
  std::vector<Cluster> clusters;
  for (const Entry &e : all) {
    int best = -1;
    float bestOverlap = overlap;
    for (size_t c = 0; c < clusters.size(); ++c)
      if (const float iou = phDetectionOverlap(clusters[c].fused, e.d);
          iou > bestOverlap) {
        best = static_cast<int>(c);
        bestOverlap = iou;
      }
    if (best < 0) {
      clusters.push_back({{&e}, e.d});
      continue;
    }
    Cluster &c = clusters[static_cast<size_t>(best)];
    c.members.push_back(&e);
    // The corners, weighted by how sure each is.
    double sum = 0.0, x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    for (const Entry *m : c.members) {
      const double w = static_cast<double>(m->d.score) * m->weight;
      sum += w;
      x0 += w * m->d.x;
      y0 += w * m->d.y;
      x1 += w * (m->d.x + m->d.width);
      y1 += w * (m->d.y + m->d.height);
    }
    if (sum > 0.0) {
      c.fused.x = static_cast<float>(x0 / sum);
      c.fused.y = static_cast<float>(y0 / sum);
      c.fused.width = static_cast<float>(x1 / sum) - c.fused.x;
      c.fused.height = static_cast<float>(y1 / sum) - c.fused.y;
    }
  }

  std::vector<PhDetection> fused;
  for (const Cluster &c : clusters) {
    double scoreSum = 0.0, weightSum = 0.0, sawWeight = 0.0;
    std::vector<std::pair<int, double>> byLabel;
    std::vector<size_t> saw;
    for (const Entry *m : c.members) {
      scoreSum += static_cast<double>(m->d.score) * m->weight;
      weightSum += m->weight;
      auto it = std::ranges::find(byLabel, m->d.label,
                                  &std::pair<int, double>::first);
      if (it == byLabel.end())
        it = byLabel.emplace(byLabel.end(), m->d.label, 0.0);
      it->second += static_cast<double>(m->d.score) * m->weight;
      if (std::ranges::find(saw, m->look) == saw.end()) {
        saw.push_back(m->look);
        sawWeight += m->weight;
      }
    }
    // The looks that could have seen it: those whose region holds its centre
    // (a look with no region saw everything).
    const float cx = c.fused.x + 0.5f * c.fused.width;
    const float cy = c.fused.y + 0.5f * c.fused.height;
    double could = 0.0;
    for (const PhDetectionLook &look : looks) {
      const bool anywhere = look.width <= 0.0f || look.height <= 0.0f;
      if (anywhere || (cx >= look.x && cx < look.x + look.width &&
                       cy >= look.y && cy < look.y + look.height))
        could += std::max(look.weight, 0.0f);
    }
    PhDetection out = c.fused;
    const double mean = weightSum > 0.0 ? scoreSum / weightSum : 0.0;
    const double share = could > 0.0 ? std::min(sawWeight, could) / could : 1.0;
    out.score = static_cast<float>(mean * share);
    out.label =
        std::ranges::max_element(byLabel, {}, &std::pair<int, double>::second)
            ->first;
    if (out.score >= minScore)
      fused.push_back(out);
  }
  std::ranges::stable_sort(fused, std::ranges::greater{}, &PhDetection::score);
  return fused;
}

namespace {

// The picture mirrored left to right.
std::shared_ptr<PhImage> mirrored(const PhImage &src) {
  const int w = src.width(), h = src.height(), step = src.bytesPerPixel();
  auto out = std::make_shared<PhImage>(w, h, src.format());
  if (!out->isValid() || !src.data())
    return nullptr;
  const size_t row = static_cast<size_t>(w) * step;
  for (int y = 0; y < h; ++y) {
    const uint8_t *in = src.data() + y * row;
    uint8_t *o = out->data() + y * row;
    for (int x = 0; x < w; ++x)
      std::memcpy(o + static_cast<size_t>(x) * step,
                  in + static_cast<size_t>(w - 1 - x) * step,
                  static_cast<size_t>(step));
  }
  return out;
}

} // namespace

std::vector<PhDetection>
phDetect(const std::vector<PhObjectDetector *> &detectors,
         const PhImage &picture, const PhDetectionPlan &plan) {
  std::shared_ptr<const PhImage> rgb;
  switch (picture.format()) {
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGR8:
  case PhPixelFormat::BGRA8:
    rgb = std::shared_ptr<const PhImage>(std::shared_ptr<const PhImage>(),
                                         &picture);
    break;
  default:
    rgb = PhImageOps::convert(picture, PhPixelFormat::RGB8);
  }
  if (!rgb || !rgb->isValid())
    return {};
  const int W = rgb->width(), H = rgb->height();

  // The looks: the whole picture, the part, each mirrored too when asked.
  struct View {
    std::shared_ptr<const PhImage> image;
    int x = 0, y = 0, width = 0, height = 0; // where in the picture
    bool mirror = false;
    bool part = false;
  };
  std::vector<View> views;
  const float fx0 =
      std::clamp(std::min(plan.focusMin.x(), plan.focusMax.x()), 0.0f, 1.0f);
  const float fy0 =
      std::clamp(std::min(plan.focusMin.y(), plan.focusMax.y()), 0.0f, 1.0f);
  const float fx1 =
      std::clamp(std::max(plan.focusMin.x(), plan.focusMax.x()), 0.0f, 1.0f);
  const float fy1 =
      std::clamp(std::max(plan.focusMin.y(), plan.focusMax.y()), 0.0f, 1.0f);
  const int px = static_cast<int>(std::floor(fx0 * W));
  const int py = static_cast<int>(std::floor(fy0 * H));
  const int pw = static_cast<int>(std::ceil(fx1 * W)) - px;
  const int ph = static_cast<int>(std::ceil(fy1 * H)) - py;
  const bool focus = pw >= 8 && ph >= 8 && (pw < W || ph < H);
  if (!focus || !plan.focusOnly)
    views.push_back({rgb, 0, 0, W, H, false, false});
  if (focus)
    if (auto part = PhImageOps::crop(*rgb, px, py, pw, ph))
      views.push_back({std::move(part), px, py, pw, ph, false, true});
  if (plan.flip) {
    const size_t unmirrored = views.size();
    for (size_t v = 0; v < unmirrored; ++v)
      if (auto m = mirrored(*views[v].image)) {
        View flipped = views[v];
        flipped.image = std::move(m);
        flipped.mirror = true;
        views.push_back(std::move(flipped));
      }
  }

  // YOLOX's own NMS only when the merge is NMS: a soft or a fused merge wants
  // every box.
  const float ownOverlap =
      plan.merge == PhDetectionMerge::Nms ? plan.overlap : 1.01f;
  std::vector<PhDetectionLook> looks;
  for (PhObjectDetector *detector : detectors) {
    if (!detector || !detector->isValid())
      continue;
    for (const View &view : views) {
      PhDetectionLook look;
      look.x = static_cast<float>(view.x);
      look.y = static_cast<float>(view.y);
      look.width = static_cast<float>(view.width);
      look.height = static_cast<float>(view.height);
      for (PhDetection d :
           detector->detect(*view.image, plan.minScore, ownOverlap)) {
        if (!plan.classes.empty() &&
            std::ranges::find(plan.classes,
                              PhString::toLower(phClassName(
                                  detector->classNames(), d.label))) ==
                plan.classes.end())
          continue;
        if (view.mirror)
          d.x = view.width - d.x - d.width;
        if (view.part) {
          // Cut by an edge of the part that is not the picture's: the whole
          // picture's look has all of it.
          constexpr float kEdge = 2.0f;
          if ((view.x > 0 && d.x <= kEdge) || (view.y > 0 && d.y <= kEdge) ||
              (view.x + view.width < W &&
               d.x + d.width >= view.width - kEdge) ||
              (view.y + view.height < H &&
               d.y + d.height >= view.height - kEdge))
            continue;
        }
        d.x += static_cast<float>(view.x);
        d.y += static_cast<float>(view.y);
        look.found.push_back(d);
      }
      looks.push_back(std::move(look));
    }
  }

  switch (plan.merge) {
  case PhDetectionMerge::Wbf:
    for (PhDetectionLook &look : looks)
      look.found = phKeepSurest(std::move(look.found), plan.overlap);
    return phFuseBoxes(looks, plan.overlap, plan.minScore);
  case PhDetectionMerge::SoftNms:
  case PhDetectionMerge::Nms: {
    std::vector<PhDetection> all;
    for (PhDetectionLook &look : looks)
      all.insert(all.end(), look.found.begin(), look.found.end());
    return plan.merge == PhDetectionMerge::Nms
               ? phKeepSurest(std::move(all), plan.overlap)
               : phSoftNms(std::move(all), plan.softSigma, plan.minScore);
  }
  }
  return {};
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
                                          int height, float minScore,
                                          bool cocoCategories) {
  std::vector<PhDetection> found;
  const float *l = logits.floatData();
  const float *b = boxes.floatData();
  if (!l || !b || logits.rank() != 3 || boxes.rank() != 3 ||
      boxes.dim(2) != 4 || logits.dim(1) != boxes.dim(1) || width <= 0 ||
      height <= 0)
    return found;
  const int64_t queries = boxes.dim(1);
  const int64_t classes = logits.dim(2);
  const bool categories =
      cocoCategories && classes > static_cast<int64_t>(kCoco.size());
  // A score at least minScore is a logit at least this.
  const float least = minScore <= 0.0f ? -std::numeric_limits<float>::infinity()
                      : minScore >= 1.0f
                          ? std::numeric_limits<float>::infinity()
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
  PhDetectorResize resize = PhDetectorResize::Native;
  // Whether the export leaves the picture's size free.
  bool freeWidth = false, freeHeight = false;
  // The classes' names: given, or the model's own; empty for COCO's.
  std::vector<std::string> names, ownNames;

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
  _impl->ownNames = phClassNamesOfMetadata(_impl->session->metadata());
  _impl->names = _impl->ownNames;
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
void PhObjectDetector::setClassNames(std::vector<std::string> names) {
  _impl->names = names.empty() ? _impl->ownNames : std::move(names);
}
const std::vector<std::string> &PhObjectDetector::classNames() const {
  return _impl->names;
}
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
  // A DETR's picture: stretched to the input as their dataloaders resize it
  // (averaged when shrinking), or letterboxed into its top-left corner. The
  // canvas the input stands for, in the picture's pixels: the picture itself
  // when stretched, a larger one when letterboxed -- the boxes come back in
  // its units, which from the top-left are the picture's.
  int canvasWidth = rgb->width(), canvasHeight = rgb->height();
  const auto detrInput = [&]() -> std::shared_ptr<PhTensor> {
    const PhMattingValues values =
        _impl->imageNet ? PhMattingValues::ImageNet : PhMattingValues::Unit;
    const int w = _impl->width, h = _impl->height;
    if (_impl->resize != PhDetectorResize::Letterbox)
      return phMattingInput(*rgb, w, h, false, values);
    const float scale = std::min(static_cast<float>(w) / rgb->width(),
                                 static_cast<float>(h) / rgb->height());
    const int rw =
        std::clamp(static_cast<int>(std::lround(rgb->width() * scale)), 1, w);
    const int rh =
        std::clamp(static_cast<int>(std::lround(rgb->height() * scale)), 1, h);
    auto inner = phMattingInput(*rgb, rw, rh, false, values);
    auto canvas = PhTensor::zeros({1, 3, h, w});
    if (!inner || !canvas)
      return nullptr;
    constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
    constexpr float kDeviation[3] = {0.229f, 0.224f, 0.225f};
    const size_t plane = static_cast<size_t>(w) * h;
    const size_t innerPlane = static_cast<size_t>(rw) * rh;
    for (int c = 0; c < 3; ++c) {
      const float grey = 114.0f / 255.0f;
      const float pad =
          _impl->imageNet ? (grey - kMean[c]) / kDeviation[c] : grey;
      float *out = canvas->floatData() + c * plane;
      std::fill(out, out + plane, pad);
      const float *in = inner->floatData() + c * innerPlane;
      for (int y = 0; y < rh; ++y)
        std::copy(in + static_cast<size_t>(y) * rw,
                  in + static_cast<size_t>(y + 1) * rw,
                  out + static_cast<size_t>(y) * w);
    }
    canvas->setLayout(PhTensorLayout::NCHW);
    canvasWidth = static_cast<int>(std::lround(w / scale));
    canvasHeight = static_cast<int>(std::lround(h / scale));
    return canvas;
  };

  if (_impl->kind == PhDetectorKind::Detr) {
    auto input = detrInput();
    auto sizes = PhTensor::zeros({1, 2}, _impl->sizesType);
    if (!input || !sizes)
      return {};
    if (_impl->sizesType == PhTensorDType::Int32) {
      auto *v = reinterpret_cast<int32_t *>(sizes->data());
      v[0] = canvasWidth;
      v[1] = canvasHeight;
    } else if (_impl->sizesType == PhTensorDType::Float32) {
      sizes->floatData()[0] = static_cast<float>(canvasWidth);
      sizes->floatData()[1] = static_cast<float>(canvasHeight);
    } else {
      auto *v = reinterpret_cast<int64_t *>(sizes->data());
      v[0] = canvasWidth;
      v[1] = canvasHeight;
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
    // RGB 0..1, as Hugging Face's RT-DETR image processor makes it; the boxes
    // are fractions of the input, so of the canvas.
    auto input = detrInput();
    if (!input)
      return {};
    const PhTensorMap out = _impl->session->run({{_impl->inputName, input}});
    const auto logits = out.find(_impl->logitsName);
    const auto boxes = out.find(_impl->boxesName);
    if (logits == out.end() || boxes == out.end() || !logits->second ||
        !boxes->second)
      return {};
    return phDecodeDetrHead(*logits->second, *boxes->second, canvasWidth,
                            canvasHeight, minScore,
                            /*cocoCategories=*/_impl->names.empty());
  }

  if (_impl->resize == PhDetectorResize::Stretch) {
    // The square filled, each axis scaled on its own; decoded in the square's
    // pixels, then each axis back.
    float sx = 1.0f, sy = 1.0f;
    auto input = yoloxStretched(*rgb, _impl->size, sx, sy);
    if (!input)
      return {};
    const PhTensorMap found = _impl->session->run({{_impl->inputName, input}});
    const auto it = found.find(_impl->outputName);
    if (it == found.end() || !it->second)
      return {};
    auto boxes = phDecodeYolox(*it->second, _impl->size, _impl->size, 1.0f,
                               minScore, overlap);
    for (PhDetection &d : boxes) {
      d.x /= sx;
      d.width /= sx;
      d.y /= sy;
      d.height /= sy;
    }
    return boxes;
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

void PhObjectDetector::setResize(PhDetectorResize resize) {
  _impl->resize = resize;
}
PhDetectorResize PhObjectDetector::resize() const { return _impl->resize; }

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
