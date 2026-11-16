#include "core/PhTensorOps.hpp"

#include "core/PhColor.hpp"

#include <algorithm>
#include <cmath>

namespace PhTensorOps {

namespace {

float channelAt(const PhColor &c, int channel) {
  switch (channel) {
  case 0:
    return c.r;
  case 1:
    return c.g;
  case 2:
    return c.b;
  default:
    return c.a;
  }
}

// Resolve C/H/W from a tensor shape given a layout. Leading batch dims of size
// 1 are tolerated. Returns false when the shape is not image-like.
bool resolveCHW(const PhTensor &t, PhTensorLayout layout, int &C, int &H,
                int &W) {
  const auto &s = t.shape();
  std::vector<int64_t> dims(s.begin(), s.end());
  while (dims.size() > 3 && dims.front() == 1)
    dims.erase(dims.begin());
  if (dims.size() != 3)
    return false;
  if (layout == PhTensorLayout::NHWC) {
    H = static_cast<int>(dims[0]);
    W = static_cast<int>(dims[1]);
    C = static_cast<int>(dims[2]);
  } else { // NCHW default
    C = static_cast<int>(dims[0]);
    H = static_cast<int>(dims[1]);
    W = static_cast<int>(dims[2]);
  }
  return C > 0 && H > 0 && W > 0;
}

} // namespace

std::shared_ptr<PhTensor> imageToTensor(const PhImage &src,
                                        const ImageToTensorParams &params) {
  if (!src.isValid())
    return nullptr;
  const int C = (params.channels == 1) ? 1 : 3;
  const int H = src.height();
  const int W = src.width();
  const float inv = params.std != 0.0f ? 1.0f / params.std : 1.0f;

  std::vector<int64_t> shape = params.layout == PhTensorLayout::NHWC
                                   ? std::vector<int64_t>{1, H, W, C}
                                   : std::vector<int64_t>{1, C, H, W};
  auto out = std::make_shared<PhTensor>(shape, PhTensorDType::Float32);
  out->setLayout(params.layout);
  float *dst = out->floatData();
  if (!dst)
    return nullptr;

  const size_t plane = static_cast<size_t>(H) * W;
  // A single float channel (depth in metres, a mask) is a measurement, not a
  // colour: its values go through as they are, on every channel asked for.
  if (src.format() == PhPixelFormat::R32F) {
    const auto *values = reinterpret_cast<const float *>(src.data());
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
        const float v =
            (values[static_cast<size_t>(y) * W + x] - params.mean) * inv;
        for (int c = 0; c < C; ++c) {
          const size_t idx = (params.layout == PhTensorLayout::NHWC)
                                 ? (static_cast<size_t>(y) * W + x) * C + c
                                 : c * plane + static_cast<size_t>(y) * W + x;
          dst[idx] = v;
        }
      }
    return out;
  }
  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) {
      const PhColor px = src.getPixel(x, y);
      for (int c = 0; c < C; ++c) {
        float v = (C == 1) ? (0.299f * px.r + 0.587f * px.g + 0.114f * px.b)
                           : channelAt(px, c);
        v = (v - params.mean) * inv;
        const size_t idx = (params.layout == PhTensorLayout::NHWC)
                               ? (static_cast<size_t>(y) * W + x) * C + c
                               : c * plane + static_cast<size_t>(y) * W + x;
        dst[idx] = v;
      }
    }
  }
  return out;
}

std::shared_ptr<PhImage> tensorToImage(const PhTensor &src,
                                       const TensorToImageParams &params) {
  const float *data = src.floatData();
  if (!data)
    return nullptr;
  int C = 0, H = 0, W = 0;
  if (!resolveCHW(src, params.layout, C, H, W))
    return nullptr;

  const PhPixelFormat fmt = (C == 1) ? PhPixelFormat::R8 : PhPixelFormat::RGBA8;
  auto out = std::make_shared<PhImage>(W, H, fmt);
  const size_t plane = static_cast<size_t>(H) * W;

  auto sample = [&](int c, int y, int x) -> float {
    const size_t idx = (params.layout == PhTensorLayout::NHWC)
                           ? (static_cast<size_t>(y) * W + x) * C + c
                           : c * plane + static_cast<size_t>(y) * W + x;
    float v = data[idx] * params.std + params.mean;
    return std::clamp(v, 0.0f, 1.0f);
  };

  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) {
      if (C == 1) {
        const float g = sample(0, y, x);
        out->setPixel(x, y, PhColor(g, g, g, 1.0f));
      } else {
        out->setPixel(
            x, y,
            PhColor(sample(0, y, x), sample(1, y, x), sample(2, y, x), 1.0f));
      }
    }
  }
  return out;
}

std::shared_ptr<PhTensor> reshape(const PhTensor &src,
                                  std::vector<int64_t> shape) {
  auto out = std::make_shared<PhTensor>(shape, src.dtype());
  if (out->elementCount() != src.elementCount() ||
      out->totalBytes() != src.totalBytes())
    return nullptr;
  if (src.data())
    std::copy(src.data(), src.data() + src.totalBytes(), out->data());
  out->setLayout(src.layout());
  return out;
}

int64_t argmax(const PhTensor &src) {
  const float *data = src.floatData();
  const int64_t count = src.elementCount();
  if (!data || count <= 0)
    return -1;
  int64_t best = 0;
  for (int64_t i = 1; i < count; ++i)
    if (data[i] > data[best])
      best = i;
  return best;
}

std::shared_ptr<PhTensor> softmax(const PhTensor &src) {
  const float *data = src.floatData();
  if (!data || !src.isValid())
    return nullptr;
  const int64_t lastDim = src.rank() > 0 ? src.dim(src.rank() - 1) : 0;
  if (lastDim <= 0)
    return nullptr;
  const int64_t rows = src.elementCount() / lastDim;

  auto out = src.clone();
  float *dst = out->floatData();
  for (int64_t r = 0; r < rows; ++r) {
    float *row = dst + r * lastDim;
    float maxV = row[0];
    for (int64_t i = 1; i < lastDim; ++i)
      maxV = std::max(maxV, row[i]);
    float sum = 0.0f;
    for (int64_t i = 0; i < lastDim; ++i) {
      row[i] = std::exp(row[i] - maxV);
      sum += row[i];
    }
    const float inv = sum != 0.0f ? 1.0f / sum : 0.0f;
    for (int64_t i = 0; i < lastDim; ++i)
      row[i] *= inv;
  }
  return out;
}

std::vector<TopKItem> topK(const PhTensor &src, int k) {
  std::vector<TopKItem> items;
  const float *data = src.floatData();
  const int64_t count = src.elementCount();
  if (!data || count <= 0 || k <= 0)
    return items;
  items.reserve(static_cast<size_t>(count));
  for (int64_t i = 0; i < count; ++i)
    items.push_back({i, data[i]});
  const size_t kn = std::min<size_t>(static_cast<size_t>(k), items.size());
  std::partial_sort(
      items.begin(), items.begin() + kn, items.end(),
      [](const TopKItem &a, const TopKItem &b) { return a.score > b.score; });
  items.resize(kn);
  return items;
}

} // namespace PhTensorOps
