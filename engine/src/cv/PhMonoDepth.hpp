#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhImage;
class PhMlSession;

// Depth from one picture: an ordinary camera as a depth camera. The model is
// one of the Depth Anything V2 kind (a DPT head on DINOv2), told by shape, as
// Hugging Face's exports have it:
//
//   in   [1, 3, H, W] RGB, less ImageNet's mean over its deviation; H and W
//        multiples of 14 (the backbone's patch), free or fixed
//   out  [1, H, W] or [1, 1, H, W]
//
// What the output is cannot be told from its shape, so it is said:
// Depth Anything V2's own models give a relative inverse depth -- larger is
// nearer, up to a scale and a shift no picture can give -- and its Metric
// models depth in metres. A free size is fitted as their processor fits it:
// the side scaled least to `inputSize` (518), the other kept in proportion,
// both rounded to multiples of 14.

enum class PhMonoDepthValues : uint8_t {
  Relative, // inverse depth up to scale and shift: Depth Anything V2
  Metres,   // depth along the optical axis: Depth Anything V2 Metric
};

/**
 * @brief A monocular depth model on its own session
 *
 * One session, so one thread at a time.
 */
class PH_API PhMonoDepth {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhMonoDepth(std::unique_ptr<PhMlSession> session);
  ~PhMonoDepth();

  PhMonoDepth(const PhMonoDepth &) = delete;
  PhMonoDepth &operator=(const PhMonoDepth &) = delete;

  bool isValid() const;
  // Why not, when it is not.
  const std::string &problem() const;
  // For a model whose size is free: the side the picture is fitted to
  // (0: 518, what they were trained at). Larger is finer and slower.
  void setInputSize(int size);
  // The size the model is given for a picture of width x height.
  void inputSizeFor(int width, int height, int &modelWidth,
                    int &modelHeight) const;

  // The model's answer at the picture's size (R32F, scaled smoothly), as it
  // gives it; empty on failure. Any picture format.
  std::shared_ptr<PhImage> estimate(const PhImage &picture);
};

// A relative inverse depth as metres: its nearest (98th percentile) at
// `near`, its farthest (2nd) at `far`, linear in inverse depth between --
// what a picture alone allows. Outside them is clamped; a zero stays none.
PH_API std::shared_ptr<PhImage> phDepthFromRelative(const PhImage &relative,
                                                    float near, float far);

// `relative` fitted to a measured depth (R32F metres, 0 none, the same size)
// by the scale and shift of inverse depth that best agree (least squares),
// then turned to metres: how a monocular model is held up to a depth
// camera's truth. `scale` and `shift` say what was found. Empty when fewer
// than 100 pixels have both.
PH_API std::shared_ptr<PhImage> phDepthFittedTo(const PhImage &relative,
                                                const PhImage &measured,
                                                float &scale, float &shift);

// A metric model's depth for the lens it is seen through: a model learns how
// big things look at a distance through the lenses it was trained on, so a
// wider lens (things look smaller) reads as farther. Scaled by this lens's
// focal length over the training's, for a picture of the same width, which
// saw `trainedFieldOfView` degrees across (Hypersim, the indoor models',
// about 60). In place; nothing for an invalid lens or a field of view of 0.
PH_API void phDepthForLens(PhImage &depth, const PhCameraIntrinsics &lens,
                           float trainedFieldOfView);
