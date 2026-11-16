#pragma once

#include "core/PhImage.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <memory>
#include <vector>

// Reusable CPU tensor operations shared by graph nodes, ml sessions, plugins
// and tooling. All functions return a new tensor/image (or null on unsupported
// input) and never mutate their arguments. This is the pre/post-processing
// substrate ML backends and nodes build on; keep ops here, not duplicated per
// node or per plugin.
namespace PhTensorOps {

// Image <-> tensor conversion. Pixels are read as normalized [0,1] channels,
// then transformed to (channel - mean) / std. Output tensor is Float32.
struct ImageToTensorParams {
  PhTensorLayout layout = PhTensorLayout::NCHW;
  int channels = 3;  // 1 (grayscale via luminance) or 3
  float mean = 0.0f; // broadcast over channels
  float std = 1.0f;  // broadcast over channels
};

// Produce a [1, C, H, W] (NCHW) or [1, H, W, C] (NHWC) Float32 tensor.
PH_API std::shared_ptr<PhTensor>
imageToTensor(const PhImage &src, const ImageToTensorParams &params = {});

struct TensorToImageParams {
  PhTensorLayout layout = PhTensorLayout::NCHW;
  float mean = 0.0f;
  float std = 1.0f;
};

// Inverse of imageToTensor. Accepts Float32 [N,C,H,W]/[C,H,W] (NCHW) or the
// NHWC equivalents; N is ignored beyond the first sample. C==1 -> R8, else
// RGBA8.
PH_API std::shared_ptr<PhImage>
tensorToImage(const PhTensor &src, const TensorToImageParams &params = {});

// Reshape; the new shape must have the same element count. Null on mismatch.
PH_API std::shared_ptr<PhTensor> reshape(const PhTensor &src,
                                         std::vector<int64_t> shape);

// Flat argmax over all Float32 elements; -1 when empty/non-float.
PH_API int64_t argmax(const PhTensor &src);

// Softmax over the last dimension (Float32). Null on non-float input.
PH_API std::shared_ptr<PhTensor> softmax(const PhTensor &src);

struct TopKItem {
  int64_t index = 0;
  float score = 0.0f;
};

// Top-k over flattened Float32 values, highest first.
PH_API std::vector<TopKItem> topK(const PhTensor &src, int k);

} // namespace PhTensorOps
