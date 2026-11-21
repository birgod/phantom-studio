#include "cv/PhMonoDepth.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhMatting.hpp"
#include "ml/PhMlBackend.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr int kPatch = 14;
constexpr int kTrainedAt = 518;

int toPatches(float side) {
  return std::max(kPatch,
                  static_cast<int>(std::lround(side / kPatch)) * kPatch);
}

// `from` (w x h floats) to a width x height R32F, bilinear, pixel centres
// lined up.
std::shared_ptr<PhImage> resized(const float *from, int w, int h, int width,
                                 int height) {
  auto out = std::make_shared<PhImage>(width, height, PhPixelFormat::R32F);
  auto *to = reinterpret_cast<float *>(out->data());
  const float sx = static_cast<float>(w) / width;
  const float sy = static_cast<float>(h) / height;
  for (int y = 0; y < height; ++y) {
    const float fy = std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, h - 1.0f);
    const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, h - 1);
    const float ty = fy - y0;
    for (int x = 0; x < width; ++x) {
      const float fx = std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, w - 1.0f);
      const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, w - 1);
      const float tx = fx - x0;
      const float top = from[y0 * w + x0] * (1 - tx) + from[y0 * w + x1] * tx;
      const float bottom =
          from[y1 * w + x0] * (1 - tx) + from[y1 * w + x1] * tx;
      to[static_cast<size_t>(y) * width + x] = top * (1 - ty) + bottom * ty;
    }
  }
  return out;
}

} // namespace

struct PhMonoDepth::Impl {
  std::unique_ptr<PhMlSession> session;
  std::string problem;
  std::string inputName, outputName;
  int fixedWidth = 0, fixedHeight = 0;
  int inputSize = kTrainedAt;
};

PhMonoDepth::PhMonoDepth(std::unique_ptr<PhMlSession> session)
    : _impl(std::make_unique<Impl>()) {
  _impl->session = std::move(session);
  if (!_impl->session || !_impl->session->isValid()) {
    _impl->problem = "The model could not be loaded.";
    return;
  }
  const auto inputs = _impl->session->inputSpecs();
  const auto outputs = _impl->session->outputSpecs();
  const bool pictureIn = inputs.size() == 1 && inputs[0].shape.size() == 4 &&
                         inputs[0].shape[1] == 3 &&
                         inputs[0].dtype == PhTensorDType::Float32;
  const bool depthOut =
      !outputs.empty() && outputs[0].dtype == PhTensorDType::Float32 &&
      (outputs[0].shape.size() == 3 ||
       (outputs[0].shape.size() == 4 && outputs[0].shape[1] == 1));
  if (!pictureIn || !depthOut) {
    _impl->problem = "Not a depth model it reads: it should take one picture "
                     "[1, 3, H, W] and give [1, H, W] (Depth Anything V2 as "
                     "Hugging Face exports it).";
    return;
  }
  _impl->inputName = inputs[0].name;
  _impl->outputName = outputs[0].name;
  if (inputs[0].shape[2] > 0 && inputs[0].shape[3] > 0) {
    _impl->fixedHeight = static_cast<int>(inputs[0].shape[2]);
    _impl->fixedWidth = static_cast<int>(inputs[0].shape[3]);
  }
}

PhMonoDepth::~PhMonoDepth() = default;

bool PhMonoDepth::isValid() const { return !_impl->inputName.empty(); }
const std::string &PhMonoDepth::problem() const { return _impl->problem; }

void PhMonoDepth::setInputSize(int size) {
  _impl->inputSize = size > 0 ? size : kTrainedAt;
}

void PhMonoDepth::inputSizeFor(int width, int height, int &modelWidth,
                               int &modelHeight) const {
  if (_impl->fixedWidth) {
    modelWidth = _impl->fixedWidth;
    modelHeight = _impl->fixedHeight;
    return;
  }
  // As DPT's processor with keep_aspect_ratio: the scale nearer one for both
  // sides, so the picture is changed as little as it can be.
  const float size = static_cast<float>(_impl->inputSize);
  const float byHeight = size / static_cast<float>(std::max(height, 1));
  const float byWidth = size / static_cast<float>(std::max(width, 1));
  const float scale =
      std::abs(1.0f - byWidth) < std::abs(1.0f - byHeight) ? byWidth : byHeight;
  modelWidth = toPatches(width * scale);
  modelHeight = toPatches(height * scale);
}

std::shared_ptr<PhImage> PhMonoDepth::estimate(const PhImage &picture) {
  if (!isValid() || picture.width() <= 0 || picture.height() <= 0)
    return nullptr;
  std::shared_ptr<const PhImage> rgb;
  if (picture.format() == PhPixelFormat::RGB8 ||
      picture.format() == PhPixelFormat::RGBA8)
    rgb = std::shared_ptr<const PhImage>(std::shared_ptr<const PhImage>(),
                                         &picture);
  else
    rgb = PhImageOps::convert(picture, PhPixelFormat::RGB8);
  if (!rgb)
    return nullptr;
  int w = 0, h = 0;
  inputSizeFor(rgb->width(), rgb->height(), w, h);
  auto input = phMattingInput(*rgb, w, h, false, PhMattingValues::ImageNet);
  if (!input)
    return nullptr;
  const PhTensorMap out = _impl->session->run({{_impl->inputName, input}});
  const auto it = out.find(_impl->outputName);
  if (it == out.end() || !it->second || !it->second->floatData())
    return nullptr;
  const PhTensor &depth = *it->second;
  const auto ow = static_cast<int>(depth.dim(depth.rank() - 1));
  const auto oh = static_cast<int>(depth.dim(depth.rank() - 2));
  if (ow <= 0 || oh <= 0)
    return nullptr;
  return resized(depth.floatData(), ow, oh, rgb->width(), rgb->height());
}

std::shared_ptr<PhImage> phDepthFromRelative(const PhImage &relative,
                                             float near, float far) {
  if (relative.format() != PhPixelFormat::R32F || near <= 0.0f || far <= near)
    return nullptr;
  const auto *values = reinterpret_cast<const float *>(relative.data());
  const size_t area = static_cast<size_t>(relative.width()) * relative.height();
  // Percentiles of a sample: every fourth pixel is plenty.
  std::vector<float> sample;
  for (size_t i = 0; i < area; i += 4)
    if (values[i] > 0.0f)
      sample.push_back(values[i]);
  auto out = std::make_shared<PhImage>(relative.width(), relative.height(),
                                       PhPixelFormat::R32F);
  auto *to = reinterpret_cast<float *>(out->data());
  std::fill(to, to + area, 0.0f);
  if (sample.size() < 2)
    return out;
  const auto at = [&](float fraction) {
    auto nth = sample.begin() +
               static_cast<std::ptrdiff_t>(fraction * (sample.size() - 1));
    std::nth_element(sample.begin(), nth, sample.end());
    return *nth;
  };
  const float farthest = at(0.02f), nearest = at(0.98f);
  const float span = std::max(nearest - farthest, 1e-6f);
  const float inverseNear = 1.0f / near, inverseFar = 1.0f / far;
  for (size_t i = 0; i < area; ++i) {
    if (!(values[i] > 0.0f))
      continue;
    const float t = std::clamp((values[i] - farthest) / span, 0.0f, 1.0f);
    to[i] = 1.0f / (inverseFar + t * (inverseNear - inverseFar));
  }
  return out;
}

std::shared_ptr<PhImage> phDepthFittedTo(const PhImage &relative,
                                         const PhImage &measured, float &scale,
                                         float &shift) {
  if (relative.format() != PhPixelFormat::R32F ||
      measured.format() != PhPixelFormat::R32F ||
      relative.width() != measured.width() ||
      relative.height() != measured.height())
    return nullptr;
  const auto *r = reinterpret_cast<const float *>(relative.data());
  const auto *z = reinterpret_cast<const float *>(measured.data());
  const size_t area = static_cast<size_t>(relative.width()) * relative.height();
  // Least squares of s * r + t against 1 / z.
  double n = 0, sr = 0, st = 0, srr = 0, srt = 0;
  for (size_t i = 0; i < area; ++i) {
    if (!(z[i] > 0.0f))
      continue;
    const double target = 1.0 / z[i];
    ++n;
    sr += r[i];
    st += target;
    srr += static_cast<double>(r[i]) * r[i];
    srt += r[i] * target;
  }
  if (n < 100)
    return nullptr;
  const double determinant = n * srr - sr * sr;
  if (std::abs(determinant) < 1e-12)
    return nullptr;
  scale = static_cast<float>((n * srt - sr * st) / determinant);
  shift = static_cast<float>((st - scale * sr) / n);
  auto out = std::make_shared<PhImage>(relative.width(), relative.height(),
                                       PhPixelFormat::R32F);
  auto *to = reinterpret_cast<float *>(out->data());
  for (size_t i = 0; i < area; ++i) {
    const float inverse = scale * r[i] + shift;
    to[i] = inverse > 1e-3f ? 1.0f / inverse : 0.0f;
  }
  return out;
}

void phDepthForLens(PhImage &depth, const PhCameraIntrinsics &lens,
                    float trainedFieldOfView) {
  if (depth.format() != PhPixelFormat::R32F || !lens.isValid() ||
      !(trainedFieldOfView > 0.0f) || trainedFieldOfView >= 180.0f)
    return;
  const float trained =
      0.5f * static_cast<float>(lens.width) /
      std::tan(0.5f * trainedFieldOfView * std::numbers::pi_v<float> / 180.0f);
  const float scale = lens.fx / trained;
  auto *values = reinterpret_cast<float *>(depth.data());
  const size_t area = static_cast<size_t>(depth.width()) * depth.height();
  for (size_t i = 0; i < area; ++i)
    values[i] *= scale;
}
